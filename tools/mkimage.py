#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Construct an RRC firmware image wrapper; this does not certify bootability."""
import argparse
import pathlib
import struct
import sys
import zlib


def build(payload: bytes, timestamp: int, kind: int = 0x23) -> bytes:
    if not payload:
        raise ValueError("payload must not be empty")
    if len(payload) > 0xffffffff - 16:
        raise ValueError("payload too large")
    if not 0 <= timestamp <= 0xffffffff:
        raise ValueError("timestamp must fit in uint32")
    if kind not in (0x23, 0x24):
        raise ValueError("unsupported image type")
    # zlib uses initial and final XOR; convert its API to init=0, xorout=0.
    crc = zlib.crc32(payload, 0xffffffff) ^ 0xffffffff
    return struct.pack(">IIIBBBB", len(payload) + 16, crc, timestamp, kind, 0, 0, 0) + payload


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("payload", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--timestamp", required=True, type=lambda s: int(s, 0))
    parser.add_argument("--bootloader", action="store_true")
    parser.add_argument("--verify", type=pathlib.Path, help="compare with an existing complete image file")
    args = parser.parse_args()
    try:
        image = build(args.payload.read_bytes(), args.timestamp, 0x24 if args.bootloader else 0x23)
        if args.verify is not None and image != args.verify.read_bytes():
            print("verification failed: bytes differ", file=sys.stderr)
            return 1
        args.output.write_bytes(image)
    except (OSError, ValueError) as exc:
        print(exc, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
