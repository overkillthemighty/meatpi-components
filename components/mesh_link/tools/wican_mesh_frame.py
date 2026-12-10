#!/usr/bin/env python3
#
# This file is part of the MeatPi components project.
#
# Copyright (C) 2022-2026 MeatPi Electronics.
# Written by Ali Slim <ali@meatpi.com>
#
# SPDX-License-Identifier: AGPL-3.0-or-later
#
"""wican_mesh_frame.py: the WiCAN mesh telemetry frame, v1 (reference codec).

The WiCAN (mesh_link, `report`) packs selected values into ONE Meshtastic
packet on the private port (256) when its Wi-Fi pipe is down; Home
Assistant decodes it here and feeds the same webhook the Wi-Fi path uses.
This file is the reference: the firmware's host tests check their bytes
against encode().

Frame (little-endian):
  0  'W' (0x57)
  1  version (1)
  2  dictionary hash, CRC-16/CCITT-FALSE of the dictionary spec (2 B)
  4  sequence (2 B, wraps)
  6  epoch of the snapshot (4 B, unsigned)
  10 flags (1 B; bit0 = the WiCAN's clock was valid)
  11 entries: id (1) + age (1: minutes, 254 = 254+ min, 255 = unknown)
              + value (int16, or int32 for a /4 field), value = round(x / res)

Dictionary spec: comma-separated `NAME/resolution[/4]`, ids = positions.
Example: "SW_SOC/0.1,FUEL/0.5,ODOMETER/1/4".

Usage:
  wican_mesh_frame.py decode <base64>             -> JSON {name: value, ...}
  wican_mesh_frame.py decode <base64> --spec FILE
"""
import base64
import json
import math
import struct
import sys

MAGIC, VERSION = 0x57, 1
DEFAULT_SPEC = (
    "SW_SOC/0.1,FUEL/0.5,SW_RANGE_KM/0.1,RANGE/0.1,HV_V/0.1,HV_A/0.1,"
    "HV_HEALTH/1,battery.voltage/0.01,SW_CORD/1,SW_CHGRSTAT/1,SW_PORTDOOR/1,"
    "AC_C_V/1,AC_C_C/0.1,CHG_WALL_KWH/0.01,BATT_TEMP/1,AmbientAirTemp/1,"
    "EngineCoolantTemp/1,HV_HEATER_PCT/1,TIRE_LF/0.1,TIRE_RF/0.1,"
    "TIRE_LR/0.1,TIRE_RR/0.1,LOCK_B1/1,SW_PWRMODE/1,SW_HVPROP/1,"
    "SW_REMSTART/1,SW_CLNTHTR_ST/1,SPEED/1,ODOMETER/1/4"
)


def crc16(data: bytes) -> int:
    """CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF)."""
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


def quantize(x: float, res: float) -> int:
    """round(x / res), halves away from zero: the same as C's llround()."""
    q = x / res
    return int(math.copysign(math.floor(abs(q) + 0.5), q))


def parse_spec(spec: str):
    """-> (fields [(name, res, size)], hash). Spaces are ignored."""
    spec = spec.replace(" ", "")
    fields = []
    for item in spec.split(","):
        parts = item.split("/")
        if len(parts) not in (2, 3) or not parts[0]:
            raise ValueError("bad field %r" % item)
        size = 4 if len(parts) == 3 and parts[2] == "4" else 2
        fields.append((parts[0], float(parts[1]), size))
    return fields, crc16(spec.encode())


def encode(values: dict, spec=DEFAULT_SPEC, seq=0, epoch=0, flags=1, ages=None):
    """values: {name: number}; ages: {name: age_s} (missing = 0)."""
    fields, h = parse_spec(spec)
    out = bytearray(struct.pack("<BBHHIB", MAGIC, VERSION, h, seq, epoch, flags))
    for i, (name, res, size) in enumerate(fields):
        if name not in values or values[name] is None:
            continue
        age_s = (ages or {}).get(name, 0)
        age = 255 if age_s is None else min(254, int(age_s) // 60)
        q = quantize(values[name], res)
        if size == 2:
            q = max(-32767, min(32767, q))
            out += struct.pack("<BBh", i, age, q)
        else:
            q = max(-2147483647, min(2147483647, q))
            out += struct.pack("<BBi", i, age, q)
    return bytes(out)


def decode(frame: bytes, spec=DEFAULT_SPEC):
    """-> {"seq", "epoch", "clock_valid", "values": {name: x}, "ages_min": {...}}"""
    fields, h = parse_spec(spec)
    if len(frame) < 11:
        raise ValueError("short frame")
    magic, ver, fh, seq, epoch, flags = struct.unpack_from("<BBHHIB", frame, 0)
    if magic != MAGIC or ver != VERSION:
        raise ValueError("not a v1 WiCAN frame")
    if fh != h:
        raise ValueError("dictionary mismatch (frame %04x, ours %04x)" % (fh, h))
    vals, ages, at = {}, {}, 11
    while at < len(frame):
        i, age = frame[at], frame[at + 1]
        if i >= len(fields):
            raise ValueError("unknown id %d" % i)
        name, res, size = fields[i]
        if size == 2:
            (q,) = struct.unpack_from("<h", frame, at + 2)
        else:
            (q,) = struct.unpack_from("<i", frame, at + 2)
        at += 2 + size
        vals[name] = round(q * res, 6)
        ages[name] = None if age == 255 else age
    return {"seq": seq, "epoch": epoch, "clock_valid": bool(flags & 1),
            "values": vals, "ages_min": ages}


if __name__ == "__main__":
    if len(sys.argv) >= 3 and sys.argv[1] == "decode":
        spec = DEFAULT_SPEC
        if "--spec" in sys.argv:
            spec = open(sys.argv[sys.argv.index("--spec") + 1]).read().strip()
        print(json.dumps(decode(base64.b64decode(sys.argv[2]), spec)))
    else:
        print(__doc__)
