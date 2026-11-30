#!/usr/bin/env python3
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only /dev/mem dump of every register block A733 PCIe depends on.

Run as root on the board while Linux has PCIe/NVMe up; the same ranges are
dumped from EDK2 for diffing. Output: one "0xADDR 0xVALUE" line per word.

Sources (live DT, 2026-11-28): pcie@6000000 power-domains=<pck 7>,
clocks/resets on ccu@2002000, phy = combo-phy1@6c02000 (+6ca0000),
serdes top 6c00000/6c06000 + rtc_ccu 709016c, PERST#=PD22, WAKE#=PD21,
slot power=PL3, 1.8V = AXP bldo1.
"""
import mmap, os, struct, sys

REGIONS = [
    ("PCK600 PPUs (pd 0..10, 0x1000 each; pcie=7 @+0x7000)", 0x07060000, 0xB000),
    ("CCU", 0x02002000, 0x2000),
    ("RTC_CCU", 0x07090000, 0x400),
    ("PIO global + PD bank (bank3 @+0x200)", 0x02000000, 0x280),
    ("R_PIO (PL)", 0x07025000, 0x100),
    ("SERDES top", 0x06C00000, 0x400),
    ("COMBO-PHY1", 0x06C02000, 0xA00),
    ("SERDES 6c06000", 0x06C06000, 0x2000),
    ("PCIe DBI cfg space", 0x06000000, 0x1000),
]


def dump(fd, out, name, base, size):
    page = base & ~0xFFF
    off = base - page
    length = (off + size + 0xFFF) & ~0xFFF
    m = mmap.mmap(fd, length, mmap.MAP_SHARED, mmap.PROT_READ, offset=page)
    out.write(f"# {name} @ {base:#010x} +{size:#x}\n")
    for i in range(0, size, 4):
        v = struct.unpack_from("<I", m, off + i)[0]
        out.write(f"{base + i:#010x} {v:#010x}\n")
    m.close()


def main():
    only = set(sys.argv[1:])
    fd = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
    for r in REGIONS:
        if only and not any(o in r[0] for o in only):
            continue
        try:
            dump(fd, sys.stdout, *r)
        except OSError as e:
            sys.stdout.write(f"# {r[0]}: ERROR {e}\n")
    os.close(fd)


if __name__ == "__main__":
    main()
