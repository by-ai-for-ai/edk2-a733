#!/usr/bin/env python3
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only snapshot of the A733 display blocks that are safe to read in full
while Linux drives HDMI (all powered + clocked). Not DE/HDMI windows (holes)."""
import mmap, os, struct, sys
R = [("CCU", 0x02002000, 0x2000), ("RTC_CCU", 0x07090000, 0x400),
     ("PCK600", 0x07060000, 0xB000), ("TCON_TOP0", 0x05500000, 0x1000),
     ("TCON_TV3", 0x05730000, 0x1000)]
fd = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
for n, b, s in R:
    m = mmap.mmap(fd, s, mmap.MAP_SHARED, mmap.PROT_READ, offset=b)
    print(f"# {n} @ {b:#010x} +{s:#x}")
    for i in range(0, s, 4):
        print(f"{b+i:#010x} {struct.unpack_from('<I', m, i)[0]:#010x}")
    m.close()
