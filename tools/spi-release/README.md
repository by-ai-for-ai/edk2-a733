# A733 SPI release tools (work in progress)

Goal: boot ROM -> boot0 -> ATF (BL31) -> **EDK2** from the board's SPI-NOR, with no SD card and no U-Boot.

* `mkpackage.py <vendor boot_package_a733_nvme.fex> <EDK2 .fd> [out]` builds the toc1 boot package with EDK2 in the
  `u-boot` slot. It keeps the vendor `monitor` (ATF) and `scp` items, so vendor binaries are taken from the user's own
  vendor image and never redistributed here.
  * **Gate A:** the tool must first rebuild the vendor package byte for byte.
  * **Gate B:** our package is parsed back and every checksum is re-verified.
* `stub.S` is the first code of the item. Word 0 is an AArch64 `b`, because BL31 only enters the item in 64-bit
  mode when word 0 is `0x14xxxxxx`. The stub:
  1. does cache maintenance;
  2. copies the unchanged FD to 0x41000000. Since 2026-12-08 it first checks the FD against a checksum mkpackage
     embeds (`FDSUM` block) and, on the A7A, copies it from boot0's staged copy of the whole package at 0x42E00000
     when that copy verifies: boot0 stamps its 2 KB boot-parameter block ("bootpara...") at 0x4A1FF000, i.e. at
     FD +0x1EF000 inside this item, after loading it. Otherwise it copies from the item as before. It prints
     which source it used. Older stubs without `FDSUM` keep working but need FD data below FD +0x1EF000.
     Diagnostic build: `STUB_DEFSYM=VERIFY_FD=1` prints V0..V6 (item/staged/copy checksums and diffs).
     Verified on the Cubie A7A from SD and from SPI; not yet booted on the Zero 3W or the 4 Pro (their boot0 may
     stage elsewhere: then the stub falls back to the item).
  3. jumps there, passing x0-x3 through unchanged.

Format facts used (all verified against vendor images):

| What | Value |
|---|---|
| Checksums (package and u-boot item) | sum of LE u32, with the checksum field seeded to `0x5F0A6C39` |
| Item placement | first item at 0x800, later items 0x400-aligned |
| `valid_len` | 0x4000-aligned |
| boot0 load address of the `u-boot` item | 0x4A000000 |

Status:
- Gate 0 (full SPI backup): done.
- Gate 1 (the item run from RAM through vendor U-Boot): done.
- Gate 2 (second SD card: boot0 -> ATF -> stub -> EDK2, no U-Boot): done. Ubuntu desktop, USB, Ethernet, WiFi, Bluetooth, 8 CPUs, HDMI, reboot and power-off all work.
- **Gate 4: NATIVE SPI BOOT (2026-11-29).** With no SD card in the board: boot ROM -> SPI boot0 -> ATF -> stub -> EDK2 -> GRUB -> Ubuntu desktop. Written with `flash-spi.sh`; boot0 and the UEFI variable store were untouched (verified).
- Recovery: insert a vendor SD card (the boot ROM tries SD first), then rewrite the vendor package with `flash-spi.sh` or `orangepi-config`.

Vendor bug found on the way: `orangepi-config`'s `write_uboot_platform_mtd` takes the size from
`boot_package.fex` but writes `boot_package_a733_nvme.fex`, cutting the last 32 KB (the scp tail) off the SPI copy.

Without U-Boot the stub also starts the SCP (arisc) power-management co-processor, as vendor U-Boot does:
`SMC 0x8000ff10` with x1 = a DTB pointer. The DTB is the one carried in the user's vendor u-boot item (header
`+0x4f0` = its offset). The builder copies it into our item and points `+0x4f0` at it. Without this call, PSCI power-off
hangs; reboot works either way.
