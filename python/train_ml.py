"""Train surrogate models on the SystemC sweep data and plot results.

Predicts avg latency, energy and power from the *configuration only*
(no simulation needed), mimicking early design-space exploration.

Usage:  python python/train_ml.py        (reads data/sweep.csv, writes results/)
"""
import os
import numpy as np, pandas as pd
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from sklearn.model_selection import train_test_split
from sklearn.ensemble import RandomForestRegressor
from sklearn.linear_model import LinearRegression
from sklearn.pipeline import make_pipeline
from sklearn.preprocessing import StandardScaler
from sklearn.metrics import r2_score, mean_absolute_error

df = pd.read_csv("data/sweep.csv")
os.makedirs("results", exist_ok=True)

NUM = ["cache_kb", "assoc", "line_bytes", "mem_lat_ns",
       "working_set_kb", "stride_bytes", "locality", "wr_ratio"]
X = pd.concat([df[NUM], pd.get_dummies(df["pattern"], prefix="pat").astype(float)], axis=1)
# Size-like knobs act multiplicatively -> give the linear model log-scale versions
for c in ["cache_kb", "assoc", "line_bytes", "working_set_kb", "stride_bytes"]:
    X[c] = np.log2(X[c])

TARGETS = ["avg_latency_ns", "energy_nj", "power_mw"]
rows, preds = [], {}
for tgt in TARGETS:
    y = np.log(df[tgt])  # positive, spans a wide range -> model in log space
    Xtr, Xte, ytr, yte = train_test_split(X, y, test_size=0.2, random_state=0)
    models = {
        "Linear": make_pipeline(StandardScaler(), LinearRegression()),
        "RandomForest": RandomForestRegressor(n_estimators=300, random_state=0, n_jobs=-1),
    }
    for name, m in models.items():
        m.fit(Xtr, ytr)
        p = m.predict(Xte)
        rows.append({"target": tgt, "model": name,
                     "R2": r2_score(yte, p),
                     "MAPE_%": 100 * np.mean(np.abs(np.exp(p) - np.exp(yte)) / np.exp(yte))})
        preds[(tgt, name)] = (np.exp(yte.values), np.exp(p))
    if tgt == "avg_latency_ns":
        rf = models["RandomForest"]
        imp = pd.Series(rf.feature_importances_, index=X.columns).sort_values()

res = pd.DataFrame(rows)
res.to_csv("results/metrics.csv", index=False)
print(res.round(3).to_string(index=False))

# --- plots -----------------------------------------------------------------
fig, ax = plt.subplots(1, 3, figsize=(14, 4))
for a, tgt in zip(ax, TARGETS):
    yt, yp = preds[(tgt, "RandomForest")]
    a.scatter(yt, yp, s=12, alpha=0.6)
    lim = [min(yt.min(), yp.min()), max(yt.max(), yp.max())]
    a.plot(lim, lim, "k--", lw=1)
    a.set_xscale("log"); a.set_yscale("log")
    r2 = res[(res.target == tgt) & (res.model == "RandomForest")].R2.iloc[0]
    a.set_title(f"{tgt}  (RF, test R2={r2:.3f})")
    a.set_xlabel("simulated (SystemC)"); a.set_ylabel("predicted (ML)")
plt.tight_layout(); plt.savefig("results/pred_vs_actual.png", dpi=150); plt.close()

plt.figure(figsize=(6, 4))
imp.plot.barh()
plt.title("Feature importance: avg latency (Random Forest)")
plt.tight_layout(); plt.savefig("results/feature_importance.png", dpi=150); plt.close()
print("saved results/")
