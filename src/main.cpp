// ============================================================================
//  SystemC / TLM-2.0 Memory-Subsystem PPA Explorer
//
//  Traffic Generator --> Cache --> Bus --> Memory
//
//  * Loosely-timed (LT) coding style: each access is ONE blocking b_transport()
//    call. Timing is added to the 'delay' argument instead of calling wait().
//  * Temporal decoupling: the initiator keeps a local time offset (quantum
//    keeper) and only syncs with the SystemC kernel once per global quantum.
//  * PPA is ANNOTATED on top of the functional model: every module counts
//    events and converts them to time / energy with assumed coefficients.
//
//  !! All timing / energy / area coefficients are ASSUMED, ballpark values, not
//  !! calibrated to any silicon. The point is early, relative design-space
//  !! exploration, not absolute signoff numbers.
//
//  Usage:  ./ppa_sim key=value ...   (see parse_args) ; prints ONE CSV row.
//          ./ppa_sim header ...      also prints the CSV header line first.
// ============================================================================
#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>
#include <tlm_utils/simple_target_socket.h>
#include <tlm_utils/tlm_quantumkeeper.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

using namespace sc_core;
using namespace tlm;

// ---------------------------------------------------------------------------
//  Configuration (all knobs the sweep script can vary)
// ---------------------------------------------------------------------------
struct Config {
    // cache
    unsigned cache_kb = 16;
    unsigned assoc = 4;
    unsigned line_bytes = 64;
    // memory / bus
    double mem_lat_ns = 60.0;
    double bus_lat_ns = 5.0;
    // traffic
    std::string pattern = "random";  // seq | stride | random | hotspot
    unsigned n_access = 20000;
    unsigned working_set_kb = 256;
    unsigned stride_bytes = 64;      // used by 'stride'
    double locality = 0.8;           // used by 'hotspot': P(access falls in hot 10% region)
    double wr_ratio = 0.3;           // fraction of writes
    unsigned seed = 1;
    bool header = false;
};

// ---- Assumed PPA coefficients (documented in README) ----------------------
namespace coeff {
const double issue_interval_ns = 2.0;      // CPU time between memory requests
const double bus_bytes_per_ns = 16.0;      // bus transfer rate
// Energy (pJ)
const double e_bus_per_byte = 2.0;
const double e_mem_activate = 500.0;       // per memory access
const double e_mem_per_byte = 20.0;
// Static power (mW)
const double p_cache_leak_per_kb = 0.02;
const double p_mem_standby = 2.0;
// Area (mm^2)
const double area_per_kb = 0.0025;         // data array
// Thermal toy model (lumped, single resistance)
const double t_ambient_c = 45.0;
const double r_theta_c_per_w = 50.0;
}  // namespace coeff

// ---------------------------------------------------------------------------
//  Memory: timing-only target (no data storage, we only model time & energy)
// ---------------------------------------------------------------------------
struct Memory : sc_module {
    tlm_utils::simple_target_socket<Memory> socket;
    double lat_ns;
    uint64_t reads = 0, writes = 0;
    double energy_pj = 0.0;

    Memory(sc_module_name n, double lat) : sc_module(n), socket("socket"), lat_ns(lat) {
        socket.register_b_transport(this, &Memory::b_transport);
    }
    void b_transport(tlm_generic_payload& t, sc_time& delay) {
        if (t.is_write()) ++writes; else ++reads;
        energy_pj += coeff::e_mem_activate + coeff::e_mem_per_byte * t.get_data_length();
        delay += sc_time(lat_ns, SC_NS);
        t.set_response_status(TLM_OK_RESPONSE);
    }
};

// ---------------------------------------------------------------------------
//  Bus: fixed latency + size-dependent transfer time, passes transactions on
// ---------------------------------------------------------------------------
struct Bus : sc_module {
    tlm_utils::simple_target_socket<Bus> tsock;
    tlm_utils::simple_initiator_socket<Bus> isock;
    double lat_ns;
    uint64_t transfers = 0;
    double energy_pj = 0.0;

    Bus(sc_module_name n, double lat) : sc_module(n), tsock("tsock"), isock("isock"), lat_ns(lat) {
        tsock.register_b_transport(this, &Bus::b_transport);
    }
    void b_transport(tlm_generic_payload& t, sc_time& delay) {
        ++transfers;
        unsigned len = t.get_data_length();
        energy_pj += coeff::e_bus_per_byte * len;
        delay += sc_time(lat_ns + len / coeff::bus_bytes_per_ns, SC_NS);
        isock->b_transport(t, delay);  // forward downstream
    }
};

// ---------------------------------------------------------------------------
//  Cache: set-associative, write-back, write-allocate, LRU replacement
// ---------------------------------------------------------------------------
struct Cache : sc_module {
    tlm_utils::simple_target_socket<Cache> tsock;     // from CPU
    tlm_utils::simple_initiator_socket<Cache> isock;  // to bus

    unsigned size_kb, assoc, line;
    unsigned n_sets;
    double hit_ns;
    double e_hit_pj;

    struct Line { bool valid = false, dirty = false; uint64_t tag = 0, lru = 0; };
    std::vector<Line> lines;  // n_sets * assoc
    uint64_t tick = 0;

    uint64_t hits = 0, misses = 0, writebacks = 0;
    double energy_pj = 0.0;

    Cache(sc_module_name n, unsigned kb, unsigned a, unsigned l)
        : sc_module(n), tsock("tsock"), isock("isock"), size_kb(kb), assoc(a), line(l) {
        n_sets = (size_kb * 1024) / (line * assoc);
        if (n_sets == 0 || line > 256) { std::fprintf(stderr, "invalid cache geometry\n"); std::exit(2); }
        lines.resize(static_cast<size_t>(n_sets) * assoc);
        // Assumed scaling: bigger / more associative => slower & hungrier per access
        hit_ns   = 1.0 + 0.25 * std::log2((double)size_kb) + 0.2 * std::log2((double)assoc);
        e_hit_pj = 10.0 * std::sqrt(size_kb / 4.0) * (1.0 + 0.1 * (assoc - 1));
        tsock.register_b_transport(this, &Cache::b_transport);
    }

    // Send one line-sized transaction downstream (fill or writeback)
    void downstream(tlm_command cmd, uint64_t addr, sc_time& delay) {
        unsigned char buf[256];
        tlm_generic_payload t;
        t.set_command(cmd);
        t.set_address(addr);
        t.set_data_ptr(buf);
        t.set_data_length(line);
        t.set_streaming_width(line);
        t.set_byte_enable_ptr(nullptr);
        t.set_dmi_allowed(false);
        t.set_response_status(TLM_INCOMPLETE_RESPONSE);
        isock->b_transport(t, delay);
    }

    void b_transport(tlm_generic_payload& t, sc_time& delay) {
        const uint64_t addr = t.get_address();
        const bool is_wr = t.is_write();
        const uint64_t blk = addr / line;
        const uint64_t set = blk % n_sets;
        const uint64_t tag = blk / n_sets;
        Line* base = &lines[set * assoc];
        ++tick;

        delay += sc_time(hit_ns, SC_NS);  // tag lookup always costs this
        energy_pj += e_hit_pj;

        for (unsigned w = 0; w < assoc; ++w) {
            if (base[w].valid && base[w].tag == tag) {  // ---- HIT
                ++hits;
                base[w].lru = tick;
                if (is_wr) base[w].dirty = true;
                t.set_response_status(TLM_OK_RESPONSE);
                return;
            }
        }
        // ---- MISS: pick victim (invalid first, else LRU)
        ++misses;
        unsigned v = 0;
        for (unsigned w = 0; w < assoc; ++w) {
            if (!base[w].valid) { v = w; break; }
            if (base[w].lru < base[v].lru) v = w;
        }
        if (base[v].valid && base[v].dirty) {  // write back dirty victim
            ++writebacks;
            uint64_t vaddr = (base[v].tag * n_sets + set) * line;
            downstream(TLM_WRITE_COMMAND, vaddr, delay);
        }
        downstream(TLM_READ_COMMAND, blk * line, delay);  // fill (write-allocate)
        energy_pj += e_hit_pj;                            // line-fill array write
        base[v].valid = true;
        base[v].dirty = is_wr;
        base[v].tag = tag;
        base[v].lru = tick;
        t.set_response_status(TLM_OK_RESPONSE);
    }
};

// ---------------------------------------------------------------------------
//  Traffic generator (initiator) with temporal decoupling via quantum keeper
// ---------------------------------------------------------------------------
struct TrafficGen : sc_module {
    tlm_utils::simple_initiator_socket<TrafficGen> socket;
    const Config& cfg;
    double total_latency_ns = 0.0;
    double runtime_ns = 0.0;

    SC_HAS_PROCESS(TrafficGen);
    TrafficGen(sc_module_name n, const Config& c) : sc_module(n), socket("socket"), cfg(c) {
        SC_THREAD(run);
    }

    uint64_t next_addr(std::mt19937_64& rng, uint64_t i, uint64_t ws) {
        std::uniform_real_distribution<double> u(0.0, 1.0);
        uint64_t a = 0;
        if (cfg.pattern == "seq")          a = (i * 4) % ws;
        else if (cfg.pattern == "stride")  a = (i * cfg.stride_bytes) % ws;
        else if (cfg.pattern == "hotspot") {
            uint64_t hot = std::max<uint64_t>(ws / 10, 64);
            a = (u(rng) < cfg.locality) ? rng() % hot : rng() % ws;
        } else                             a = rng() % ws;  // random
        return a & ~3ULL;  // word aligned
    }

    void run() {
        std::mt19937_64 rng(cfg.seed);
        std::uniform_real_distribution<double> u(0.0, 1.0);
        const uint64_t ws = (uint64_t)cfg.working_set_kb * 1024;
        tlm_utils::tlm_quantumkeeper qk;
        qk.reset();
        unsigned char data[4] = {0};

        for (uint64_t i = 0; i < cfg.n_access; ++i) {
            tlm_generic_payload t;
            t.set_command(u(rng) < cfg.wr_ratio ? TLM_WRITE_COMMAND : TLM_READ_COMMAND);
            t.set_address(next_addr(rng, i, ws));
            t.set_data_ptr(data);
            t.set_data_length(4);
            t.set_streaming_width(4);
            t.set_byte_enable_ptr(nullptr);
            t.set_dmi_allowed(false);
            t.set_response_status(TLM_INCOMPLETE_RESPONSE);

            sc_time d = SC_ZERO_TIME;
            socket->b_transport(t, d);
            if (t.is_response_error()) SC_REPORT_ERROR("TrafficGen", "bad response");

            total_latency_ns += d.to_seconds() * 1e9;
            qk.inc(d + sc_time(coeff::issue_interval_ns, SC_NS));  // local time only
            if (qk.need_sync()) qk.sync();                         // sync once per quantum
        }
        qk.sync();
        runtime_ns = sc_time_stamp().to_seconds() * 1e9;
        sc_stop();
    }
};

// ---------------------------------------------------------------------------
static Config parse_args(int argc, char** argv) {
    Config c;
    for (int i = 1; i < argc; ++i) {
        std::string s = argv[i];
        if (s == "header") { c.header = true; continue; }
        auto p = s.find('=');
        if (p == std::string::npos) continue;
        std::string k = s.substr(0, p), v = s.substr(p + 1);
        if      (k == "cache_kb")        c.cache_kb = std::stoul(v);
        else if (k == "assoc")           c.assoc = std::stoul(v);
        else if (k == "line_bytes")      c.line_bytes = std::stoul(v);
        else if (k == "mem_lat_ns")      c.mem_lat_ns = std::stod(v);
        else if (k == "bus_lat_ns")      c.bus_lat_ns = std::stod(v);
        else if (k == "pattern")         c.pattern = v;
        else if (k == "n_access")        c.n_access = std::stoul(v);
        else if (k == "working_set_kb")  c.working_set_kb = std::stoul(v);
        else if (k == "stride_bytes")    c.stride_bytes = std::stoul(v);
        else if (k == "locality")        c.locality = std::stod(v);
        else if (k == "wr_ratio")        c.wr_ratio = std::stod(v);
        else if (k == "seed")            c.seed = std::stoul(v);
    }
    return c;
}

int sc_main(int argc, char** argv) {
    Config cfg = parse_args(argc, argv);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);  // keep stdout = clean CSV only
    tlm_utils::tlm_quantumkeeper::set_global_quantum(sc_time(1, SC_US));

    TrafficGen gen("gen", cfg);
    Cache cache("cache", cfg.cache_kb, cfg.assoc, cfg.line_bytes);
    Bus bus("bus", cfg.bus_lat_ns);
    Memory mem("mem", cfg.mem_lat_ns);

    gen.socket.bind(cache.tsock);
    cache.isock.bind(bus.tsock);
    bus.isock.bind(mem.socket);

    sc_start();

    // ---- Collect PPA ------------------------------------------------------
    const double runtime_ns = gen.runtime_ns;
    const double avg_lat_ns = gen.total_latency_ns / cfg.n_access;
    const double miss_rate  = (double)cache.misses / (double)(cache.hits + cache.misses);

    // static energy: mW * ns = pJ
    const double static_pj = (coeff::p_cache_leak_per_kb * cfg.cache_kb + coeff::p_mem_standby) * runtime_ns;
    const double dyn_pj    = cache.energy_pj + bus.energy_pj + mem.energy_pj;
    const double energy_nj = (dyn_pj + static_pj) / 1000.0;
    const double power_mw  = (dyn_pj + static_pj) / runtime_ns;  // pJ/ns = mW
    const double area_mm2  = coeff::area_per_kb * cfg.cache_kb * (1.0 + 0.05 * std::log2((double)cfg.assoc));
    const double temp_c    = coeff::t_ambient_c + coeff::r_theta_c_per_w * (power_mw / 1000.0);

    if (cfg.header)
        std::printf("cache_kb,assoc,line_bytes,mem_lat_ns,pattern,working_set_kb,stride_bytes,locality,wr_ratio,"
                    "miss_rate,avg_latency_ns,runtime_us,energy_nj,power_mw,area_mm2,temp_c\n");
    std::printf("%u,%u,%u,%.1f,%s,%u,%u,%.2f,%.2f,%.5f,%.4f,%.3f,%.3f,%.4f,%.5f,%.4f\n",
                cfg.cache_kb, cfg.assoc, cfg.line_bytes, cfg.mem_lat_ns, cfg.pattern.c_str(),
                cfg.working_set_kb, cfg.stride_bytes, cfg.locality, cfg.wr_ratio,
                miss_rate, avg_lat_ns, runtime_ns / 1000.0, energy_nj, power_mw, area_mm2, temp_c);
    return 0;
}
