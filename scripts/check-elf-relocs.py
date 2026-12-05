#!/usr/bin/env python3
"""Fail if a Pebble app ELF has absolute pointers in its code.

Statically linked non-PIC library code (newlib's libm, for example
__ieee754_sqrt and __ieee754_rem_pio2) embeds absolute addresses in .text
literal pools (R_ARM_ABS32 / R_ARM_TARGET1 entries in .rel.text). Pebble SDKs
before 4.44 copy only .rel.data into the app's relocation table, so on a
Pebble Time 2 or Round 2 those pointers keep their link-time values and the
app faults (coredevices/PebbleOS#1828, fixed by #2178). The C port avoids
such code entirely; this check keeps it that way whatever SDK builds it.

Usage: check-elf-relocs.py <pebble-app.elf> [...]
"""

import struct
import sys

R_ARM_ABS32 = 2
R_ARM_TARGET1 = 38
SHT_REL = 9


def text_relocations(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise ValueError(f"{path}: not a 32-bit little-endian ELF")
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x2E)
    sections = [struct.unpack_from("<IIIIIIIIII", data, shoff + i * shentsize) for i in range(shnum)]
    names_off = sections[shstrndx][4]

    def name(sec):
        start = names_off + sec[0]
        return data[start:data.index(b"\0", start)].decode()

    found = []
    for sec in sections:
        if sec[1] != SHT_REL or name(sec) != ".rel.text":
            continue
        offset, size, entsize = sec[4], sec[5], sec[9] or 8
        for i in range(size // entsize):
            r_offset, r_info = struct.unpack_from("<II", data, offset + i * entsize)
            if r_info & 0xFF in (R_ARM_ABS32, R_ARM_TARGET1):
                found.append(r_offset)
    return found


def main(paths):
    failed = False
    for path in paths:
        found = text_relocations(path)
        if found:
            failed = True
            where = ", ".join(f"0x{o:x}" for o in found)
            print(
                f"{path}: {len(found)} absolute pointer(s) in .text at {where}.\n"
                "  Statically linked non-PIC code (libm's sqrt, sin, cos, strtol, ...) faults on\n"
                "  Pebble Time 2 when built with SDKs before 4.44 (coredevices/PebbleOS#1828).\n"
                "  Find it with arm-none-eabi-readelf -rW and replace it (see js_sqrt in jsnum.c).",
                file=sys.stderr,
            )
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
