#!/usr/bin/env python3
# patch-entry.py FD [FD ...]
#
# The FDF puts a "b ." placeholder (0x14000000) at FD offset 4: the instruction that jumps from the FD's entry
# trampoline to PrePi's _ModuleEntryPoint inside FVMAIN_COMPACT. Its target moves whenever FVMAIN_COMPACT changes,
# so it is patched after every build. An unpatched FD spins forever right after the boot stub's "A".
#
# _ModuleEntryPoint (ArmVirtPkg PrePi, this tree) starts with  movz x10, #0x0250 ; lsl x10, x10, #16  (raw UART
# 'E'); the entry code repeats that pair for each raw debug character, so the entry is its FIRST occurrence after
# the 256 KB header (checked against v0.7.0-beta.1 a7a-inst3.fd, whose working branch targets FD+0x4a294).
# Idempotent: an FD that already branches there is left alone.
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
import struct, sys

FD_BASE = 0x41000000
NEEDLE = struct.pack('<II', 0xd2804a0a, 0xd370bd4a)
PLACEHOLDER = 0x14000000


def entry_branch(fd):
    idx = fd.find(NEEDLE, 0x40000)
    if idx < 0:
        raise SystemExit('ERROR: _ModuleEntryPoint signature not found')
    off = idx - 4                                   # from the branch at FD offset 4
    assert off % 4 == 0 and 0 < off < (1 << 27)
    return 0x14000000 | ((off >> 2) & 0x3FFFFFF), idx


def main(paths):
    for p in paths:
        fd = bytearray(open(p, 'rb').read())
        want, idx = entry_branch(fd)
        cur = struct.unpack_from('<I', fd, 4)[0]
        if cur == want:
            print(f'{p}: already patched (b +{idx - 4:#x} -> _ModuleEntryPoint at FD+{idx:#x})')
            continue
        if cur != PLACEHOLDER:
            raise SystemExit(f'{p}: offset 4 holds {cur:#010x}, neither the placeholder nor the expected branch')
        struct.pack_into('<I', fd, 4, want)
        open(p, 'wb').write(fd)
        print(f'{p}: patched {cur:#010x} -> {want:#010x} (_ModuleEntryPoint at FD+{idx:#x})')


if __name__ == '__main__':
    if len(sys.argv) < 2:
        raise SystemExit('usage: patch-entry.py FD [FD ...]')
    main(sys.argv[1:])
