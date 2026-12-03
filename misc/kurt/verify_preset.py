#!/usr/bin/env python3
"""
Decode a raw config image (as the ECU holds it) with the ini and compare every MSQ constant against it.
Used to check that the generated preset reproduces the MSQ exactly.

Usage: verify_preset.py --msq CurrentTune.msq --ini fome_proteus_f4.ini --image kurt_preset_image.bin
       [--override name=value ...]
"""

import argparse
import math
import struct
import sys
import os

sys.path.insert(0, os.path.dirname(__file__))
from msq_to_preset import parse_ini, msq_constants, TYPES, SKIP  # noqa: E402


def image_from_inc(path, page_size):
	import re
	src = open(path).read()
	data_txt = src[src.index("presetData[] = {"):]
	data_txt = data_txt[: data_txt.index("};")]
	data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", data_txt))
	img = bytearray(page_size)
	runs_txt = src[src.index("presetRuns[] = {"):]
	runs_txt = runs_txt[: runs_txt.index("};")]
	for o, l, d in re.findall(r"\{(\d+), (\d+), (\d+)\}", runs_txt):
		o, l, d = int(o), int(l), int(d)
		img[o:o + l] = data[d:d + l]
	parts_txt = src[src.index("presetPartials[] = {"):]
	parts_txt = parts_txt[: parts_txt.index("};")]
	for o, m, v in re.findall(r"\{(\d+), 0x([0-9a-f]{2}), 0x([0-9a-f]{2})\}", parts_txt):
		o, m, v = int(o), int(m, 16), int(v, 16)
		img[o] = (img[o] & ~m) | v
	return bytes(img)


def decode_number(f, raw):
	fmt, _ = TYPES[f["type"]]
	v = struct.unpack(fmt, raw)[0]
	return (v + f["translate"]) * f["scale"]


def close(a, b, f):
	# One raw step of tolerance: the encoder rounds to the field's resolution
	step = abs(f.get("scale", 1)) if f["type"] != "F32" else 1e-4 * max(1, abs(b))
	return abs(a - b) <= step * 0.5 + 1e-6


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("--msq", required=True)
	ap.add_argument("--ini", required=True)
	ap.add_argument("--image", help="raw config image dumped from the firmware")
	ap.add_argument("--inc", help="generated preset .inc: apply its runs/partials to a blank image")
	ap.add_argument("--override", action="append", default=[])
	args = ap.parse_args()

	consts, settings = msq_constants(args.msq)
	for o in args.override:
		k, v = o.split("=", 1)
		consts[k] = v
	fields, page_size = parse_ini(args.ini, settings)
	img = open(args.image, "rb").read() if args.image else image_from_inc(args.inc, page_size)
	assert len(img) == page_size, f"image is {len(img)} bytes, ini page is {page_size}"

	checked, bad = 0, []
	for name, text in consts.items():
		if name in SKIP or name.startswith("UNALLOCATED_SPACE") or name.startswith("unused"):
			continue
		f = fields.get(name)
		if f is None:
			continue
		width = TYPES.get(f["type"], (None, 1))[1]
		off = f["offset"]

		if f["kind"] == "scalar":
			got = decode_number(f, img[off:off + width])
			want = float(text)
			ok = close(got, want, f)
		elif f["kind"] == "array":
			vals = [float(x) for x in text.split()]
			got = [decode_number(f, img[off + i * width: off + (i + 1) * width]) for i in range(f["count"])]
			ok = all(close(g, w, f) for g, w in zip(got, vals))
			want = vals
		elif f["kind"] == "bits":
			raw = int.from_bytes(img[off:off + width], "little")
			idx = (raw >> f["lo"]) & ((1 << (f["hi"] - f["lo"] + 1)) - 1)
			names = {v: k for k, v in f["options"].items()}
			got = names.get(idx, f"#{idx}")
			want = text.strip().strip('"')
			ok = got == want
		elif f["kind"] == "string":
			got = img[off:off + f["length"]].split(b"\0", 1)[0].decode("latin-1")
			want = text
			ok = got == want[: f["length"] - 1]
		else:
			continue

		checked += 1
		if not ok:
			bad.append((name, want, got))

	print(f"checked {checked} constants against the image")
	for name, want, got in bad:
		w = str(want)[:80]
		g = str(got)[:80]
		print(f"MISMATCH {name}: msq={w} image={g}")
	sys.exit(1 if bad else 0)


if __name__ == "__main__":
	main()
