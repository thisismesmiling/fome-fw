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
	ap.add_argument("--image", required=True)
	ap.add_argument("--override", action="append", default=[])
	args = ap.parse_args()

	consts, settings = msq_constants(args.msq)
	for o in args.override:
		k, v = o.split("=", 1)
		consts[k] = v
	fields, page_size = parse_ini(args.ini, settings)
	img = open(args.image, "rb").read()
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
