"""Run the SystemC simulator over many random configurations -> data/sweep.csv

Usage:  python python/sweep.py [N_CONFIGS] [--bin ./ppa_sim]
"""
import csv, random, subprocess, sys, os
from concurrent.futures import ThreadPoolExecutor

N = int(sys.argv[1]) if len(sys.argv) > 1 and sys.argv[1].isdigit() else 600
BIN = "./ppa_sim"
if "--bin" in sys.argv:
    BIN = sys.argv[sys.argv.index("--bin") + 1]

SPACE = {
    "cache_kb":       [1, 2, 4, 8, 16, 32, 64],
    "assoc":          [1, 2, 4, 8],
    "line_bytes":     [16, 32, 64, 128],
    "mem_lat_ns":     [40, 60, 100, 150],
    "pattern":        ["seq", "stride", "random", "hotspot"],
    "working_set_kb": [16, 64, 256, 1024],
    "stride_bytes":   [8, 16, 64, 256],
    "locality":       [0.5, 0.7, 0.8, 0.9, 0.95],
    "wr_ratio":       [0.1, 0.2, 0.3, 0.5],
}

def sample_cfg(rng):
    return {k: rng.choice(v) for k, v in SPACE.items()}

def run(cfg, seed):
    args = [BIN] + [f"{k}={v}" for k, v in cfg.items()] + [f"seed={seed}", "n_access=20000"]
    out = subprocess.run(args, capture_output=True, text=True, timeout=60)
    if out.returncode != 0:
        return None
    return out.stdout.strip().splitlines()[-1].split(",")

def main():
    rng = random.Random(42)
    cfgs = [sample_cfg(rng) for _ in range(N)]
    header = subprocess.run([BIN, "header"], capture_output=True, text=True).stdout.splitlines()[0].split(",")
    os.makedirs("data", exist_ok=True)
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        rows = list(ex.map(lambda ic: run(ic[1], ic[0] + 1), enumerate(cfgs)))
    rows = [r for r in rows if r]
    with open("data/sweep.csv", "w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(header)
        w.writerows(rows)
    print(f"wrote data/sweep.csv with {len(rows)} runs")

if __name__ == "__main__":
    main()
