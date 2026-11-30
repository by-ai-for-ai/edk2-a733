#!/usr/bin/env python3
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
"""Targeted read-only capture of named A733 display register blocks (Fable plan
s.3). HDMI DW controller registers are byte-wide; read them byte by byte."""
import mmap, os, struct
fd = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
def words(name, base, size):
    pg = base & ~0xFFF; off = base - pg
    m = mmap.mmap(fd, (off + size + 0xFFF) & ~0xFFF, mmap.MAP_SHARED, mmap.PROT_READ, offset=pg)
    print(f"# {name} @ {base:#010x} +{size:#x} (32-bit)")
    for i in range(0, size, 4):
        print(f"{base+i:#010x} {struct.unpack_from('<I', m, off+i)[0]:#010x}")
def bytes_(name, base, size):
    pg = base & ~0xFFF; off = base - pg
    m = mmap.mmap(fd, (off + size + 0xFFF) & ~0xFFF, mmap.MAP_SHARED, mmap.PROT_READ, offset=pg)
    print(f"# {name} @ {base:#010x} +{size:#x} (8-bit)")
    for i in range(size):
        print(f"{base+i:#010x} {m[off+i]:#04x}")
words("TCON_TOP1", 0x05510000, 0x30); words("SYSCFG_RESCAL", 0x03000160, 0x8)
words("DE_TOP", 0x05008000, 0x120); words("DE_VCH0_OVL", 0x05101000, 0x100)
words("DE_UCH0_OVL", 0x051C1000, 0x100); words("DE_BLD", 0x05281000, 0x100)
words("DE_FMT", 0x05285000, 0x30); words("HDMI_TOPPHY", 0x05600000, 0x50)
H = 0x05520000
for n, o, s in [("DW_IH", 0x0100, 0x100), ("DW_TX", 0x0200, 0x8), ("DW_VP", 0x0800, 0x8),
                ("DW_FC", 0x1000, 0x21c), ("DW_PHY", 0x3000, 0x8), ("DW_PHYI2C", 0x3020, 0x19),
                ("DW_MC", 0x4001, 0x5), ("DW_CSC", 0x4100, 0x1e)]:
    bytes_(n, H + o, s)
