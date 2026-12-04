#!/usr/bin/env python3
"""
Rebase the VE table for Alpha-N charge temperature, so fueling is unchanged at the conditions the VE was tuned in.

Alpha-N fuel is proportional to VE / (273 + T). Switching T from raw IAT to the charge temperature estimate
(CLT + k * (IAT - CLT), k from the four RPM/TPS coefficients) needs VE * (273 + Tcharge) / (273 + IAT) per cell.

- Cells the log covers (>= 0.5 s of bilinear lookup weight, warm, running, not DFCO): the weighted mean of that
  per-sample factor, using the logged IAT/CLT. From --high-load-tps up, the highest factor seen in the cell
  instead, so high load is never leaner than before at any logged moment.
- Cells it doesn't: the cell's own coefficient with the widest CLT-IAT gap in the log, the most fuel any logged
  condition would need there.
- Rounded up to the table's 0.1 resolution; no higher-TPS cell left below a lower-TPS one (raised, never lowered).

Usage: rebase_ve_for_tcharge.py --msq CurrentTune.msq --log datalog.csv --out ve_rebased.txt
Writes the 256 VE values in MSQ order (row 0 = 0% TPS) for regen_preset.sh.
"""

import argparse
import re

import numpy as np
import pandas as pd

ap = argparse.ArgumentParser()
ap.add_argument("--msq", required=True)
ap.add_argument("--log", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--high-load-tps", type=float, default=52,
	help="VE rows at or above this TPS use the cell's highest logged factor instead of the mean")
ap.add_argument("--coef", nargs=4, type=float, default=None,
	help="minRpmMinTps minRpmMaxTps maxRpmMinTps maxRpmMaxTps (default: from the MSQ)")
args = ap.parse_args()

txt = open(args.msq, encoding="latin-1").read()


def const(name):
	m = re.search(r'name="%s"[^>]*>(.*?)</constant>' % name, txt, re.S)
	return np.array([float(x) for x in m.group(1).split()])


ve = const("veTable").reshape(16, 16)
loadBins = const("veLoadBins")
rpmBins = const("veRpmBins")
names = ["tChargeMinRpmMinTps", "tChargeMinRpmMaxTps", "tChargeMaxRpmMinTps", "tChargeMaxRpmMaxTps"]
K = dict(zip(names, args.coef)) if args.coef else {n: float(const(n)[0]) for n in names}

cols = ["RPM", "TPS", "IAT", "CLT", "veTableYAxis", "DFCO: Active", "running_timeSinceCrankingInSecs"]
df = pd.read_csv(args.log, sep=";", skiprows=[1], low_memory=False, usecols=cols)
for c in df.columns:
	df[c] = pd.to_numeric(df[c], errors="coerce")
df = df.dropna()
d = df[(df.RPM > 400) & (df["DFCO: Active"] == 0) & (df.CLT >= 60) & (df.running_timeSinceCrankingInSecs > 25)]


def kcoef(rpm, tps):
	# FOME getTChargeCoefficient, RPM+TPS mode: linear in TPS (0..100), then in RPM (500..8000)
	lo = K[names[0]] + (K[names[1]] - K[names[0]]) * tps / 100
	hi = K[names[2]] + (K[names[3]] - K[names[2]]) * tps / 100
	return np.clip(lo + (hi - lo) * (rpm - 500) / 7500, 0, 1)


k = kcoef(d.RPM.values, d.TPS.values)
tch = d.CLT.values + k * (d.IAT.values - d.CLT.values)
f = (273 + tch) / (273 + d.IAT.values)


def idxw(v, bins):
	v = np.clip(v, bins[0], bins[-1])
	i = np.clip(np.searchsorted(bins, v, side="right") - 1, 0, len(bins) - 2)
	return i, (v - bins[i]) / (bins[i + 1] - bins[i])


li, lw = idxw(d.veTableYAxis.values, loadBins)
ri, rw = idxw(d.RPM.values, rpmBins)
W = np.zeros((16, 16))
FW = np.zeros((16, 16))
FMAX = np.zeros((16, 16))
for a, wa in ((0, 1 - lw), (1, lw)):
	for b, wb in ((0, 1 - rw), (1, rw)):
		w = wa * wb
		np.add.at(W, (li + a, ri + b), w)
		np.add.at(FW, (li + a, ri + b), w * f)
		# Samples that actually read this cell (any lookup weight) count towards its maximum
		m = w > 0.01
		np.maximum.at(FMAX, (li[m] + a, ri[m] + b), f[m])

cov = W >= 50
fac = np.where(cov, FW / np.maximum(W, 1e-9), np.nan)
highRows = loadBins >= args.high_load_tps
fac[highRows] = np.where(cov[highRows], FMAX[highRows], np.nan)
cltMax, iatMin = d.CLT.max(), d.IAT.min()
for i in range(16):
	for j in range(16):
		if not cov[i, j]:
			t = cltMax + kcoef(rpmBins[j], loadBins[i]) * (iatMin - cltMax)
			fac[i, j] = (273 + t) / (273 + iatMin)

new = np.ceil(ve * fac * 10 - 1e-6) / 10
for c in range(16):
	for r in range(1, 16):
		if new[r, c] < new[r - 1, c] and not ve[r, c] < ve[r - 1, c]:
			new[r, c] = new[r - 1, c]

open(args.out, "w").write(" ".join(f"{v:.1f}" for v in new.flatten()) + "\n")
print(f"{len(d)} samples ({len(d) / 6000:.1f} min) used; {int(cov.sum())}/256 cells covered by the log")
print(f"widest CLT-IAT gap in log: CLT {cltMax:.1f} C, IAT {iatMin:.1f} C (used for uncovered cells)")
print(f"VE change: +{(new / ve).min() * 100 - 100:.1f}% .. +{(new / ve).max() * 100 - 100:.1f}%")
