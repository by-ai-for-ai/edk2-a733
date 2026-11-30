#!/usr/bin/env python3
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only dump of A733 PIO registers via /dev/mem (run as root on the board).

A733 "NCAT3" layout (upstream pinctrl-sunxi.c, A733_BANK_OFFSET/MEM_SIZE):
bank n at 0x80 + n*0x80 -> PA 0x080, PB 0x100, PC 0x180. Within a bank: MUX
+0x00..0x0C, DATA +0x10, SET +0x14, CLR +0x18, DRV +0x20, PULL +0x30.
0x040 = PIO_NCAT3_POW_MOD_SEL (bit n = 1 -> bank n in 1.8 V mode), +0x04 CTL.
SPI0 = function 5 on PC2-PC4, PC7, PC12 (U-Boot a733 pinctrl patch).
"""
import mmap, os, struct, sys

PIO = 0x02000000
REGIONS = [
    ("PIO 0x000-0x07F (global: POW_MOD_SEL @0x40)", PIO + 0x000, 0x80),
    ("PB bank", PIO + 0x100, 0x40),
    ("PC bank", PIO + 0x180, 0x40),
    ("SPI0", 0x02540000, 0x40),
    ("CCU SPI0 clk/bgr", 0x02002F00, 0x08),
]


def dump(fd, name, base, size):
    page = base & ~0xFFF
    off = base - page
    m = mmap.mmap(fd, off + size, mmap.MAP_SHARED, mmap.PROT_READ, offset=page)
    print(f"== {name} @ {base:#010x}")
    for i in range(0, size, 4):
        v = struct.unpack_from("<I", m, off + i)[0]
        print(f"  {base + i:#010x} +{i:#05x} = {v:#010x}")
    m.close()


def main():
    fd = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
    for r in REGIONS:
        try:
            dump(fd, *r)
        except OSError as e:
            print(f"== {r[0]}: {e}", file=sys.stderr)
    os.close(fd)


if __name__ == "__main__":
    main()
