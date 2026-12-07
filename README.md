<<<<<<< HEAD
# SystemC / TLM-2.0 Memory-Subsystem PPA Explorer

Early-stage **performance / power / area (PPA)** exploration of a small memory subsystem using a
**SystemC TLM-2.0** virtual prototype, plus **machine-learning surrogate models** that predict PPA
directly from the configuration (no simulation needed).

```
 Traffic Generator ──► Cache ──► Bus ──► Memory
   (initiator)      (target+     (pass-    (target,
  quantum keeper    initiator)   through)  timing-only)
```

## What it does
* **Traffic generator**: sequential / strided / random / hotspot (locality knob) access patterns, configurable
  read/write ratio and working set. Uses a **quantum keeper** (temporal decoupling).
* **Cache**: set-associative, write-back, write-allocate, LRU. Configurable size, associativity, line size.
* **Bus + memory**: fixed latency + size-dependent transfer time; timing/energy only (no data storage).
* **PPA annotation**: average access latency and runtime (performance), energy and power (dynamic + static),
  cache area, and a toy lumped thermal estimate (`T = T_amb + R_th * P`).
* **Data pipeline**: `sweep.py` runs hundreds of random configurations in parallel -> CSV;
  `train_ml.py` trains Linear Regression and Random Forest (scikit-learn) and plots results.

## Build and run
```bash
sudo apt install g++ libsystemc-dev python3-pip      # Ubuntu / Debian / WSL
pip install numpy pandas scikit-learn matplotlib
make                                                 # builds ./ppa_sim
./ppa_sim header cache_kb=16 assoc=4 pattern=hotspot locality=0.9 working_set_kb=1024
python3 python/sweep.py 600                          # -> data/sweep.csv
python3 python/train_ml.py                           # -> results/metrics.csv + plots
```

## Coding style (what to say in an interview)
* **Loosely-timed (LT)**: one blocking `b_transport()` per access; time is added to the `delay` argument rather
  than calling `wait()`. Fast, suited to architectural exploration; not cycle-accurate.
* **Temporal decoupling**: the initiator advances a local time offset and syncs with the kernel once per
  global quantum (1 us here) using `tlm_quantumkeeper`.
* **Approximately-timed (AT)** (not used) would split a transaction into request/response phases
  (`nb_transport_fw/bw`) to model pipelining and contention. Needed once multiple masters compete.

## Assumed coefficients (NOT calibrated to silicon)
| Item | Model |
|---|---|
| Cache hit latency | `1 + 0.25*log2(KB) + 0.2*log2(assoc)` ns |
| Cache access energy | `10 * sqrt(KB/4) * (1 + 0.1*(assoc-1))` pJ |
| Bus | 5 ns + `bytes / 16` ns; 2 pJ/byte |
| Memory | configurable latency; `500 + 20*bytes` pJ per access |
| Static power | cache 0.02 mW/KB, memory standby 2 mW |
| Area | `0.0025 mm^2/KB * (1 + 0.05*log2(assoc))` |
| Thermal | `45 C + 50 C/W * P` (single lumped resistance) |

These are ballpark assumptions chosen to produce realistic *trends* (bigger cache => fewer misses but slower,
hungrier hits and more leakage). Use the outputs for **relative** comparison only.

## Results (600 random configurations, 80/20 train/test split)
Run `python3 python/train_ml.py` to regenerate. With the seeds in the repo, the Random Forest reached:

| Target | R^2 (RF) | MAPE (RF) | R^2 (Linear) |
|---|---|---|---|
| Avg latency | 0.914 | 26.2 % | 0.665 |
| Energy | 0.917 | 22.3 % | 0.582 |
| Power | 0.958 | 5.6 % | 0.848 |

Random Forest beats the linear model because cache behaviour is strongly non-linear (capacity vs working-set
cliffs, locality, line-size interactions). See `results/pred_vs_actual.png` and `results/feature_importance.png`.

## Limitations / possible extensions
* Timing-only memory (no data values); single initiator, so no contention (-> would need AT style).
* Coefficients are assumptions; thermal model is a toy single-node model.
* Surrogate is trained on a synthetic design space; error of 20-25 % on latency/energy shows room for better
  features (e.g. working-set / cache-size ratio) or more data.
* Extensions: multi-level cache, prefetcher, DVFS power states, per-block thermal RC network, a neural network
  surrogate (PyTorch) vs Random Forest.
=======
# SystemC_Projects
>>>>>>> 890394b4e3ba5abcf388e8800d4ba0359f0d3af6
