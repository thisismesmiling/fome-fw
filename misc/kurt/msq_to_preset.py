#!/usr/bin/env python3
"""
Turn a TunerStudio .msq into a FOME engine preset (C++), the way TunerStudio writes a tune to the ECU.

Every constant in the MSQ is encoded with the field definitions (type, offset, scale, enum) of the
*target* build's generated ini, so the preset lands at the right offsets even when a new FOME release
moves fields around. Fields the MSQ doesn't have (new settings) are left at the firmware defaults;
the script lists them. MSQ values that can't be placed are listed too, and fail the run unless --allow-missing.

Usage:
  msq_to_preset.py --msq CurrentTune.msq --ini firmware/tunerstudio/generated/fome_proteus_f4.ini \
      --out firmware/config/engines/bmw_m20_kurt.cpp [--override name=value ...]
"""

import argparse
import re
import shlex
import struct
import sys
import xml.etree.ElementTree as ET

# Constants that must not come from the MSQ: the preset sets engineType itself, and the firmware
# fills in its own version.
SKIP = {"engineType", "byFirmwareVersion"}

TYPES = {
	"U08": ("<B", 1), "S08": ("<b", 1),
	"U16": ("<H", 2), "S16": ("<h", 2),
	"U32": ("<I", 4), "S32": ("<i", 4),
	"F32": ("<f", 4),
}

INT_RANGE = {
	"U08": (0, 0xFF), "S08": (-0x80, 0x7F),
	"U16": (0, 0xFFFF), "S16": (-0x8000, 0x7FFF),
	"U32": (0, 0xFFFFFFFF), "S32": (-0x80000000, 0x7FFFFFFF),
}


def strip_comment(line):
	# ';' starts a comment unless it's inside quotes
	q = False
	for i, ch in enumerate(line):
		if ch == '"':
			q = not q
		elif ch == ";" and not q:
			return line[:i]
	return line


def split_fields(rhs):
	# Comma-separated, honoring quotes and [..] shapes
	out, cur, q, br = [], "", False, 0
	for ch in rhs:
		if ch == '"':
			q = not q
		elif not q and ch == "[":
			br += 1
		elif not q and ch == "]":
			br -= 1
		if ch == "," and not q and br == 0:
			out.append(cur.strip())
			cur = ""
		else:
			cur += ch
	if cur.strip():
		out.append(cur.strip())
	return out


def parse_ini(path, settings):
	"""Parse the [Constants] section, evaluating #if/#else/#endif against the given setting names."""
	fields = {}
	page_size = None
	in_constants = False
	stack = []  # list of booleans: is the current branch active

	for raw in open(path, encoding="latin-1"):
		s = strip_comment(raw).strip()

		if s.startswith("#if "):
			stack.append(s.split()[1] in settings)
			continue
		if s.startswith("#else"):
			stack[-1] = not stack[-1]
			continue
		if s.startswith("#endif"):
			stack.pop()
			continue
		if not all(stack):
			continue

		if s.startswith("["):
			in_constants = s == "[Constants]"
			continue
		if not in_constants or "=" not in s:
			continue

		name, rhs = [x.strip() for x in s.split("=", 1)]
		if name == "pageSize":
			page_size = int(rhs.split(",")[0])
			continue

		parts = split_fields(rhs)
		kind = parts[0]
		if kind not in ("scalar", "array", "bits", "string"):
			continue

		f = {"kind": kind, "type": parts[1], "offset": int(parts[2])}
		if kind == "scalar":
			f["scale"] = float(parts[4])
			f["translate"] = float(parts[5])
		elif kind == "array":
			dims = [int(x) for x in parts[3].strip("[]").split("x")]
			f["count"] = dims[0] * (dims[1] if len(dims) > 1 else 1)
			f["scale"] = float(parts[5])
			f["translate"] = float(parts[6])
		elif kind == "bits":
			lo, hi = [int(x) for x in parts[3].strip("[]").split(":")]
			f["lo"], f["hi"] = lo, hi
			opts = {}
			for i, o in enumerate(parts[4:]):
				m = re.match(r'^(-?\d+)\s*=\s*"(.*)"$', o)
				if m:
					opts[m.group(2)] = int(m.group(1))
				else:
					opts.setdefault(o.strip('"'), i)
			f["options"] = opts
		elif kind == "string":
			f["length"] = int(parts[3])

		fields[name] = f

	return fields, page_size


def msq_constants(path):
	tree = ET.parse(path)
	ns = {"m": "http://www.msefi.com/:msq"}
	settings = {s.get("name") for s in tree.getroot().iter("{http://www.msefi.com/:msq}setting")}
	consts = {}
	for page in tree.getroot().findall("m:page", ns):
		if page.get("number") is None:
			continue  # pcVariables: TunerStudio-only, not on the ECU
		for c in page.findall("m:constant", ns):
			consts[c.get("name")] = c.text if c.text is not None else ""
	return consts, settings


class Image:
	def __init__(self, size):
		self.data = bytearray(size)
		self.mask = bytearray(size)

	def put_bytes(self, off, b):
		self.data[off:off + len(b)] = b
		for i in range(off, off + len(b)):
			self.mask[i] = 0xFF

	def put_bits(self, off, width, lo, hi, value):
		for bit in range(lo, hi + 1):
			byte = off + bit // 8
			b = bit % 8
			assert bit < width * 8
			v = (value >> (bit - lo)) & 1
			self.data[byte] = (self.data[byte] & ~(1 << b)) | (v << b)
			self.mask[byte] |= 1 << b


def encode_number(f, text, name, warnings):
	fmt, _ = TYPES[f["type"]]
	v = float(text)
	r = v / f["scale"] - f["translate"]
	if f["type"] == "F32":
		return struct.pack(fmt, r)
	iv = int(round(r))
	lo, hi = INT_RANGE[f["type"]]
	if iv < lo or iv > hi:
		warnings.append(f"{name}: {v} out of range for {f['type']}, clamped")
		iv = max(lo, min(hi, iv))
	return struct.pack(fmt, iv)


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("--msq", required=True)
	ap.add_argument("--ini", required=True)
	ap.add_argument("--out", required=True)
	ap.add_argument("--func", default="setBmwM20Kurt")
	ap.add_argument("--allow-missing", action="store_true")
	ap.add_argument("--override", action="append", default=[], help="name=value applied on top of the MSQ")
	args = ap.parse_args()

	consts, settings = msq_constants(args.msq)
	for o in args.override:
		k, v = o.split("=", 1)
		consts[k] = v

	fields, page_size = parse_ini(args.ini, settings)
	img = Image(page_size)

	missing, warnings, applied = [], [], 0

	for name, text in consts.items():
		if name in SKIP or name.startswith("UNALLOCATED_SPACE") or name.startswith("unused"):
			continue
		f = fields.get(name)
		if f is None:
			missing.append(name)
			continue

		width = TYPES.get(f["type"], (None, 1))[1]

		if f["kind"] == "scalar":
			img.put_bytes(f["offset"], encode_number(f, text.strip(), name, warnings))
		elif f["kind"] == "array":
			vals = text.split()
			if len(vals) != f["count"]:
				missing.append(f"{name} (MSQ has {len(vals)} values, ini expects {f['count']})")
				continue
			out = b"".join(encode_number(f, v, name, warnings) for v in vals)
			img.put_bytes(f["offset"], out)
		elif f["kind"] == "bits":
			key = text.strip().strip('"')
			if key not in f["options"]:
				missing.append(f"{name} (value {key!r} not an option in the new ini)")
				continue
			img.put_bits(f["offset"], width, f["lo"], f["hi"], f["options"][key])
		elif f["kind"] == "string":
			b = text.encode("latin-1")
			if len(b) >= f["length"]:
				warnings.append(f"{name}: truncated to {f['length'] - 1} bytes")
				b = b[: f["length"] - 1]
			img.put_bytes(f["offset"], b + bytes(f["length"] - len(b)))
		applied += 1

	not_in_msq = sorted(n for n in fields if n not in consts and n not in SKIP)

	# Encode as runs of fully-written bytes plus individual partially-written (bit field) bytes
	runs, partials, blob = [], [], bytearray()
	i = 0
	while i < page_size:
		if img.mask[i] == 0xFF:
			j = i
			while j < page_size and img.mask[j] == 0xFF and j - i < 0xFFFF:
				j += 1
			runs.append((i, j - i, len(blob)))
			blob += img.data[i:j]
			i = j
		else:
			if img.mask[i]:
				partials.append((i, img.mask[i], img.data[i] & img.mask[i]))
			i += 1

	def hexrows(b, per=24):
		return "\n".join("\t" + ", ".join(f"0x{x:02x}" for x in b[k:k + per]) + "," for k in range(0, len(b), per))

	src = f"""/**
 * GENERATED by misc/kurt/msq_to_preset.py - do not edit by hand, regenerate from the MSQ instead.
 *
 * Source tune: {args.msq.split('/')[-1]}
 * Encoded against: {args.ini.split('/')[-1]}
 * Constants applied: {applied}; fields left at firmware defaults: {len(not_in_msq)}
 */

#include "pch.h"

#include "bmw_m20_kurt.h"

// Byte layout of persistent_config_s that this preset was encoded against
static_assert(sizeof(persistent_config_s) == {page_size}, "config layout changed: regenerate the preset from the MSQ");

static const uint8_t presetData[] = {{
{hexrows(blob)}
}};

struct PresetRun {{
	uint16_t offset;
	uint16_t length;
	uint16_t dataIndex;
}};

static const PresetRun presetRuns[] = {{
{chr(10).join(f"	{{{o}, {l}, {d}}}," for o, l, d in runs)}
}};

struct PresetPartial {{
	uint16_t offset;
	uint8_t mask;
	uint8_t value;
}};

static const PresetPartial presetPartials[] = {{
{chr(10).join(f"	{{{o}, 0x{m:02x}, 0x{v:02x}}}," for o, m, v in partials)}
}};

void {args.func}() {{
	auto base = reinterpret_cast<uint8_t*>(config);

	for (const auto& r : presetRuns) {{
		memcpy(base + r.offset, presetData + r.dataIndex, r.length);
	}}

	// Bit fields share bytes with neighbours: only touch the bits the tune sets
	for (const auto& p : presetPartials) {{
		base[p.offset] = (base[p.offset] & ~p.mask) | p.value;
	}}
}}
"""
	open(args.out, "w").write(src)

	print(f"applied {applied} constants, {len(runs)} runs, {len(partials)} partial bytes, {len(blob)} data bytes")
	for w in warnings:
		print("WARNING:", w)
	if not_in_msq:
		print("Left at firmware defaults (not in MSQ):", ", ".join(not_in_msq))
	if missing:
		print("NOT APPLIED:", "; ".join(missing))
		if not args.allow_missing:
			sys.exit(1)


if __name__ == "__main__":
	main()
