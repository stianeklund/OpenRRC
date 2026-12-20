#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Finish the replacement bootloader image: patch the ROM vector checksum at 0x14 and refuse any
image whose layout breaks the contract. Exit 1 on a refusal; the output file is written only when every check passes."""
import argparse
import pathlib
import struct
import sys

BOOT_SIZE = 0x3000
APP_BASE = 0x3000
IRQ_SLOT_WORD = 0xE51FF120         # ldr pc,[pc,#-0x120] -> VICAddress
MARKER = 0xAABBCCDD
CRP_OFFSET = 0x1FC
CRP_PATTERNS = {0x12345678: "CRP1", 0x87654321: "CRP2", 0x43218765: "CRP3", 0x4E697370: "NO_ISP"}
FORWARD_SLOTS = (0x04, 0x08, 0x0C, 0x10, 0x1C)


def branch_target(addr: int, insn: int):
    if insn >> 24 != 0xEA:
        return None
    imm = insn & 0xFFFFFF
    if imm & 0x800000:
        imm -= 1 << 24
    return (addr + 8 + imm * 4) & 0xFFFFFFFF


def vector_checksum(words) -> int:
    return (-sum(w for i, w in enumerate(words) if i != 5)) & 0xFFFFFFFF


def finish(raw: bytes) -> bytes:
    errors = []
    if len(raw) != BOOT_SIZE:
        raise ValueError("image is %#x bytes, expected exactly %#x" % (len(raw), BOOT_SIZE))
    img = bytearray(raw)
    words = list(struct.unpack_from("<8I", img, 0))
    reset = branch_target(0, words[0])
    if reset is None or not 0x200 <= reset < BOOT_SIZE:
        errors.append("slot 0x00 is not a branch into bootloader code: %#010x" % words[0])
    for off in FORWARD_SLOTS:
        t = branch_target(off, words[off // 4])
        if t != APP_BASE + off:
            errors.append("slot %#04x does not branch to %#x: %#010x" % (off, APP_BASE + off, words[off // 4]))
    if words[6] != IRQ_SLOT_WORD:
        errors.append("slot 0x18 is %#010x, expected %#010x" % (words[6], IRQ_SLOT_WORD))
    marker, version = struct.unpack_from("<2I", img, 0x20)
    if marker != MARKER:
        errors.append("marker at 0x20 is %#010x" % marker)
    if version >> 16:
        errors.append("version word at 0x24 has a non-zero upper half: %#010x" % version)
    crp = struct.unpack_from("<I", img, CRP_OFFSET)[0]
    if crp in CRP_PATTERNS:
        errors.append("word 0x1fc is the %s pattern %#010x" % (CRP_PATTERNS[crp], crp))
    if errors:
        raise ValueError("; ".join(errors))
    words[5] = vector_checksum(words)
    struct.pack_into("<I", img, 0x14, words[5])
    assert sum(words) & 0xFFFFFFFF == 0
    return bytes(img)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=pathlib.Path, help="objcopy output, padded to 0x3000 bytes")
    parser.add_argument("output", type=pathlib.Path)
    args = parser.parse_args()
    try:
        image = finish(args.raw.read_bytes())
        args.output.write_bytes(image)
    except (OSError, ValueError) as exc:
        print("mkboot: %s" % exc, file=sys.stderr)
        return 1
    version = struct.unpack_from("<I", image, 0x24)[0]
    print("mkboot: %s ok, checksum %#010x, version %d.%d, crp %#010x" % (
        args.output.name, struct.unpack_from("<I", image, 0x14)[0], (version >> 8) & 0xFF, version & 0xFF,
        struct.unpack_from("<I", image, CRP_OFFSET)[0]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
