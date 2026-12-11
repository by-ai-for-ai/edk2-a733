#!/usr/bin/env python3
"""
mkpackage.py - build the A733 boot package (toc1 "sunxi-package") with EDK2
in the 'u-boot' slot, using only facts about the format (no vendor code).

Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent

Format (verified against the vendor package byte for byte, see `selftest`):
  package header, 0x40 bytes at package offset 0:
    name[16]="sunxi-package", magic 0x89119800, add_sum, serial, status,
    items_nr, valid_len, ... (rest copied from the reference header)
  item table at 0x40, 0x170 bytes per item:
    name[64], data_offset, data_len, encrypt, type, run_addr, index, ...
  item data: first at 0x800, next ones 0x400-aligned; valid_len is a multiple
  of 0x4000; padding is zeros.
  add_sum = sum of little-endian u32 over valid_len bytes with the add_sum
  field preset to 0x5F0A6C39 (the same rule checks boot0 and the u-boot item).

EDK2 item (loaded by boot0 to 0x4A000000, entered by BL31 in AArch64 EL1):
  +0x0000  `b +0x1000`  (BL31 only treats word 0 = 0x14xxxxxx as 64-bit)
  +0x0004  "uboot" header fields: checksum, align 0x4000, length x2,
           version strings, base 0x4a000000, two config words (+0xb0/+0xb4)
  +0x1000  stub (stub.S): copy FD to 0x41000000, start the SCP, enter the FD at EL2
           through BL31 (SMC 0x8000ff40; EL1 jump if BL31 refuses)
  +0x10000 the EDK2 FD, unmodified
"""
import hashlib, struct, subprocess, sys, os

SUM_SEED = 0x5F0A6C39
PKG_MAGIC = 0x89119800
HERE = os.path.dirname(os.path.abspath(__file__))


def add_sum(buf, field_off, length):
    b = bytearray(buf[:length])
    struct.pack_into('<I', b, field_off, SUM_SEED)
    return sum(struct.unpack('<%dI' % (length // 4), bytes(b))) & 0xFFFFFFFF


def align(x, a):
    return (x + a - 1) // a * a


def parse_package(pkg):
    assert pkg[:13] == b'sunxi-package', 'not a sunxi-package'
    magic, stored, _serial, _status, n, valid = struct.unpack_from('<IIIIII', pkg, 16)
    assert magic == PKG_MAGIC
    items = []
    for k in range(n):
        o = 0x40 + k * 0x170
        name = pkg[o:o + 64].split(b'\0')[0].decode()
        off, ln = struct.unpack_from('<II', pkg, o + 64)
        items.append((name, pkg[o:o + 0x170], pkg[off:off + ln]))
    return pkg[:0x40], items, valid, stored


def build_package(header, items):
    """items: list of (name, 0x170-byte table entry template, data)."""
    n = len(items)
    out = bytearray(0x800)
    out[:0x40] = header
    off = 0x800
    for k, (name, entry, data) in enumerate(items):
        if k:
            off = align(off, 0x400)
        e = bytearray(entry)
        struct.pack_into('<II', e, 64, off, len(data))
        out[0x40 + k * 0x170:0x40 + (k + 1) * 0x170] = e
        if len(out) < off:
            out += bytes(off - len(out))
        out[off:off + len(data)] = data
        off += len(data)
    valid = align(len(out), 0x4000)
    out += bytes(valid - len(out))
    struct.pack_into('<I', out, 0x20, n)
    struct.pack_into('<I', out, 0x24, valid)
    struct.pack_into('<I', out, 0x14, add_sum(out, 0x14, valid))
    return bytes(out)


UBOOT_ITEM_OFFSET = 0x800   # first item's data offset in build_package()


# Vendor BL31 (the package's "monitor" item) builds whose SiP service has the "run OS at EL2" call (0x8000ff40), each
# disassembled and tested on hardware (El2Probe, then Linux at EL2 with KVM). Only these get the EL2 stub; any other
# BL31 (e.g. the Orange Pi 4 Pro's, not checked yet) gets the EL1 stub, as before v1.1.0.
EL2_BL31 = {
    # Also the Orange Pi 4 Pro's (byte-identical in its boot package); EL2 tested on the Zero 3W and Zero 4.
    '8af16b86ae8e2eff634a3ebca76a8cdf3c10b3540387573d46c3d785545b2632': 'TF-A v2.5 7dddb263a (Orange Pi)',
    '6bce6f30c11ef47e89518989df64b8cf3b960fc50d67187b5bc765e8202f5fd1': 'TF-A v2.5 5fc237a6a (Radxa Cubie A7A)',
}


def assemble_stub(el1=False):
    obj = os.path.join(HERE, 'stub.o')
    binf = os.path.join(HERE, 'stub.bin')
    defs = ['--defsym', 'STAY_EL1=1'] if el1 else []
    for d in filter(None, os.environ.get('STUB_DEFSYM', '').split(',')):   # e.g. STUB_DEFSYM=DUMP_HEADER=1
        defs += ['--defsym', d]
    subprocess.run(['aarch64-linux-gnu-as'] + defs + ['-o', obj, os.path.join(HERE, 'stub.S')], check=True)
    subprocess.run(['aarch64-linux-gnu-objcopy', '-O', 'binary', obj, binf], check=True)
    stub = open(binf, 'rb').read()
    os.remove(obj); os.remove(binf)
    return stub


def build_edk2_item(fd, ref_uboot_item, stub_bin=None):
    stub = bytearray(stub_bin if stub_bin is not None else assemble_stub())
    i = stub.find(b'\r\nEDK2-STUB')
    assert i > 8
    fd_len = align(len(fd), 16)
    struct.pack_into('<Q', stub, i - 8, fd_len)          # fd_size literal
    j = stub.find(b'FDSUM\0\0\0')                      # FD checksum + staged item offset for the stub
    if j > 0:
        padded = fd + bytes(fd_len - len(fd))
        fd_sum = sum(struct.unpack('<%dI' % (fd_len // 4), padded)) & 0xFFFFFFFF
        struct.pack_into('<Q', stub, j + 8, fd_sum)
        struct.pack_into('<Q', stub, j + 16, UBOOT_ITEM_OFFSET)   # asserted against the built package in main()
        print('  stub: FD sum32 %08x, staged u-boot item expected at package +%#x' % (fd_sum, UBOOT_ITEM_OFFSET))
    else:
        print('  stub: older stub without FDSUM (copies the FD from the item; FD data must stay below FD +0x1EF000)')
    assert len(stub) <= 0xF000, 'stub too large'
    # Self-check: every `adr` in the stub must resolve inside the stub (an
    # unresolved relocation assembles as `adr xN, .`, i.e. imm 0).
    for off in range(0, len(stub) - 4, 4):
        w = struct.unpack_from('<I', stub, off)[0]
        if (w & 0x9F000000) == 0x10000000:            # ADR
            imm = ((w >> 3) & 0x1FFFFC) | ((w >> 29) & 3)
            if imm & 0x100000:
                imm -= 0x200000
            assert imm != 0 or off == 0, 'stub: adr at +%#x has offset 0 (unresolved symbol?)' % off
    item = bytearray(0x10000) + fd + bytes(fd_len - len(fd))
    item += bytes(align(len(item), 0x4000) - len(item))
    item = bytearray(item)
    struct.pack_into('<I', item, 0, 0x14000000 | (0x1000 >> 2))   # b +0x1000
    # header fields, values as in the reference item (data, not code)
    for off in (0x04, 0x08, 0x10, 0x1c, 0x20, 0x24, 0x28, 0x2c, 0xb0, 0xb4):
        item[off:off + 4] = ref_uboot_item[off:off + 4]
    struct.pack_into('<II', item, 0x14, len(item), len(item))
    item[0x1000:0x1000 + len(stub)] = stub
    # Carry the DTB from the user's own vendor u-boot item (header +0x4f0 =
    # its offset): boot0 hands it to the SCP ("dtb for scp") and the stub
    # passes it to the arisc-startup SMC, as vendor U-Boot does.
    dtb_off = struct.unpack_from('<I', ref_uboot_item, 0x4f0)[0]
    if dtb_off and ref_uboot_item[dtb_off:dtb_off + 4] == b'\xd0\x0d\xfe\xed':
        dtb_len = struct.unpack('>I', ref_uboot_item[dtb_off + 4:dtb_off + 8])[0]
        dtb = ref_uboot_item[dtb_off:dtb_off + dtb_len]
        new_off = len(item)
        item += dtb
        item += bytes(align(len(item), 0x4000) - len(item))
        struct.pack_into('<II', item, 0x14, len(item), len(item))
        item[0x4ec:0x4f0] = ref_uboot_item[0x4ec:0x4f0]
        struct.pack_into('<I', item, 0x4f0, new_off)
        print('  DTB for scp: %#x bytes from vendor item +%#x -> our item +%#x' % (dtb_len, dtb_off, new_off))
    struct.pack_into('<I', item, 0x0C, add_sum(item, 0x0C, len(item)))
    return bytes(item)


def selftest(ref_pkg):
    header, items, valid, stored = parse_package(ref_pkg)
    rebuilt = build_package(header, items)
    ok = rebuilt == ref_pkg[:valid]
    print('Gate A: vendor package rebuilt byte-for-byte: %s (valid_len %#x, add_sum %#x)'
          % ('PASS' if ok else 'FAIL', valid, stored))
    return ok


def main():
    stub_bin = stub_el1_bin = None
    if '--stub' in sys.argv:                 # prebuilt stub.bin (EL2 entry): no cross assembler needed
        i = sys.argv.index('--stub'); stub_bin = open(sys.argv[i + 1], 'rb').read(); del sys.argv[i:i + 2]
    if '--stub-el1' in sys.argv:             # prebuilt stub-el1.bin, for a BL31 not on the EL2 list
        i = sys.argv.index('--stub-el1'); stub_el1_bin = open(sys.argv[i + 1], 'rb').read(); del sys.argv[i:i + 2]
    if '--dump-stub' in sys.argv:             # release builds: write the assembled stubs
        i = sys.argv.index('--dump-stub'); open(sys.argv[i + 1], 'wb').write(assemble_stub()); print('stub written'); return
    if '--dump-stub-el1' in sys.argv:
        i = sys.argv.index('--dump-stub-el1'); open(sys.argv[i + 1], 'wb').write(assemble_stub(el1=True)); print('stub written'); return
    if len(sys.argv) < 3:
        print('usage: mkpackage.py [--stub stub.bin] <vendor boot_package_a733_nvme.fex> <EDK2 .fd> [out.pkg]')
        sys.exit(2)
    ref = open(sys.argv[1], 'rb').read()
    if not selftest(ref):
        sys.exit(1)
    header, items, _, _ = parse_package(ref)
    names = [n for n, _, _ in items]
    assert names == ['u-boot', 'monitor', 'scp'], names
    fd = open(sys.argv[2], 'rb').read()
    # An FD whose entry branch (offset 4) is still the FDF's "b ." placeholder spins forever after the stub's "A":
    # run patch-entry.py on it first.
    if struct.unpack_from('<I', fd, 4)[0] == 0x14000000:
        sys.exit('REFUSED: %s still has the entry placeholder "b ." at offset 4 - run tools/spi-release/patch-entry.py' % sys.argv[2])
    bl31 = hashlib.sha256(items[1][2]).hexdigest()
    if bl31 in EL2_BL31:
        print('  stub: EDK2 entered at EL2 (KVM), vendor BL31 %s' % EL2_BL31[bl31])
    else:
        print('  stub: EDK2 entered at EL1, vendor BL31 %s... is not on the EL2 list' % bl31[:16])
        if stub_bin is not None and stub_el1_bin is None:
            sys.exit('REFUSED: this BL31 needs the EL1 stub: pass --stub-el1 stub-el1.bin (or no --stub, to assemble it)')
        stub_bin = stub_el1_bin if stub_el1_bin is not None else assemble_stub(el1=True)
    edk2_item = build_edk2_item(fd, items[0][2], stub_bin)
    pkg = build_package(header, [(items[0][0], items[0][1], edk2_item), items[1], items[2]])
    # Gate B: parse back and re-verify every checksum
    h2, it2, valid2, stored2 = parse_package(pkg)
    assert add_sum(pkg, 0x14, valid2) == stored2
    it = it2[0][2]
    assert struct.unpack_from('<I', it, 0)[0] >> 24 == 0x14
    assert add_sum(it, 0x0C, struct.unpack_from('<I', it, 0x14)[0]) == struct.unpack_from('<I', it, 0x0C)[0]
    assert it[0x10000:0x10000 + len(fd)] == fd and it2[1][2] == items[1][2] and it2[2][2] == items[2][2]
    assert pkg[UBOOT_ITEM_OFFSET:UBOOT_ITEM_OFFSET + len(edk2_item)] == edk2_item, 'u-boot item not at UBOOT_ITEM_OFFSET (stub item_off)'
    out = sys.argv[3] if len(sys.argv) > 3 else 'edk2-a733-boot_package.fex'
    open(out, 'wb').write(pkg)
    print('Gate B: EDK2 package parses back, checksums OK, FD/monitor/scp intact: PASS')
    print('%s: %#x bytes (flash 0x40000-%#x), add_sum %#x' % (out, len(pkg), 0x40000 + len(pkg), stored2))
    print('  FD sha256  %s' % hashlib.sha256(fd).hexdigest())
    print('  pkg sha256 %s' % hashlib.sha256(pkg).hexdigest())
    open(out + '.item', 'wb').write(edk2_item)


if __name__ == '__main__':
    main()
