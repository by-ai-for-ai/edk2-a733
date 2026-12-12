# EDK2 UEFI for the Orange Pi 4 Pro (Allwinner A733): SPI install kit v0.6.6

> **New in v0.6.6: boards with Orange Pi's current OS (1.1.0, Linux 6.6) are no longer refused at step zero.**
> The firmware is the same as v0.6.5 (byte-identical `ORANGEPI4PRO_EFI.fd` and `stub.bin`, same package `cfd4bee2...`).
> Only the installer changed:
>
> - It **always saves a full backup of the 16 MB flash first**: read twice, compared, SHA-256 printed, saved next to
>   `restore.sh` as `spi-original.bin` (first run, never overwritten) and `spi-backup-<date>.bin` (every run).
>   `./restore.sh` writes `spi-original.bin` back **exactly**, all 16 MB, and checks the result byte for byte.
> - It knows boot0 versions from a table. **Orange Pi 1.0.6** is tested. **Orange Pi's Linux 6.6 boot0** (1.1.0) is
>   known but **not yet tested on hardware**: compared offline only. The installer stops and asks for
>   `--untested-boot0` before using it. Any other boot0 stops the install with the hashes to post on
>   [issue #6](https://github.com/by-ai-for-ai/edk2-a733/issues/6).
> - It no longer needs `boot_package_a733_nvme.fex` (the 6.6 images only have `boot_package.fex`). It tries the
>   Orange Pi package files on the system and the package already in the flash, and writes only if the result is
>   **byte-identical to the package tested on hardware**. That check cannot be skipped.

Firmware written by AI ([by-ai-for-ai.com](https://by-ai-for-ai.com)). This kit puts a real UEFI into the board's own
16 MB SPI-NOR flash. The board then boots **with no SD card and no U-Boot**:

    Boot ROM -> boot0 (vendor, unchanged) -> ATF/BL31 (vendor, unchanged) -> EDK2 UEFI -> your OS (GRUB, EFI stub, ...)

## Which Orange Pi versions

| boot0 in your SPI flash (sha256 of the first 0x3a000 bytes) | From | Status |
|---|---|---|
| `977e6a764720491225e3f65402e9b2fab9a0c357fac7b0cb81bee20d6258d03f` | Orange Pi 1.0.6 (Linux 5.15) | **Tested** on a 4 GB board |
| `7f0babc242c1e4614c7243bd2c45a980e4385727ffbb544a7c8f2d324cf8dc07` | Orange Pi Linux 6.6 images (1.1.0) | **Not yet tested on hardware**; needs `--untested-boot0` |
| anything else | ? | Refused; the installer prints what to post on issue #6 |

**What we compared for 1.1.0 (offline, no board):** Orange Pi's
[orangepi-build](https://github.com/orangepi-xunlong/orangepi-build) has one SPI boot0 for all its A733 boards. It
changed once, with their Linux 6.6 update (March 2026), from `977e6a76...` to `7f0babc2...`, and their Zero 4 6.6
image ships `7f0babc2...` too. Same header, same size (0x3a000), same load and hand-off messages. The differences are
their build tag ({a2322351} to {4721ad08}), their DRAM library (V0.601 to V0.6034) and a new chip-ID check on boot
parameters. The parts of the vendor boot package this firmware keeps (BL31, SCP firmware, SCP device tree, the
U-Boot header fields the loader copies) are **byte-identical** in Orange Pi's 1.0.6 4 Pro package and in their 6.6
packages for the Zero 4 and Zero 3W, and `mkpackage.py` builds exactly the tested package `cfd4bee2...` from each of
them. Our own firmware already boots on the Zero 4 and Zero 3W after Orange Pi's 6.6-generation SD-card boot0. What
has not been seen yet is this firmware starting after the 6.6 SPI boot0 on a 4 Pro.

**Memory:** tested on a 4 GB board only. The firmware takes the RAM size from boot0; 6, 8 and 16 GB 4 Pro boards
have not been tried with it.

## Before you start

- **Keep an Orange Pi SD card that boots** (1.0.6 or 1.1.0, Debian or Ubuntu). It is your recovery path: the boot ROM
  always tries the SD card before the SPI flash, so with that card inserted the board boots Orange Pi's system no
  matter what is in the flash. From there, `./restore.sh` puts the flash back.
- Keep this kit directory (with `spi-original.bin`) on the SD card or copy it somewhere safe.
- No vendor binaries are included. ATF, the SCP firmware and the SCP device tree come from **your own** board.

## Install

On the board, as root, from an Orange Pi SD card (1.0.6 or 1.1.0), from the edk2-a733 Ubuntu images, or from any
Linux on the board that shows the SPI flash as a 16 MB `mtd0`:

    apt install mtd-utils            # if missing
    tar xzf edk2-a733-spi-v0.6.6.tar.gz && cd edk2-a733-spi-v0.6.6
    ./install.sh

On a board with Orange Pi 1.1.0 the first run saves the backup, prints the hashes and stops. If they match the table
above and you want to test, run `./install.sh --untested-boot0` (and please tell us on issue #6 how it went, with a
serial log from UART0 at 115200 if you can). Then power off, **remove the SD card**, and power on.

| Key at the firmware screen | Opens |
|---|---|
| ESC / F2 | Setup |
| F11 / F7 | Boot menu |

The firmware boots `\EFI\BOOT\BOOTAA64.EFI` from NVMe, USB or SD automatically.

`--i-know-what-im-doing` also accepts a boot0 that is not in the table. The full backup is still taken first, and
the package must still be the byte-identical tested one; use it only if you can recover with an SD card.

## Restore

Boot an Orange Pi SD card and run, as root, in this directory:

    ./restore.sh                          # writes spi-original.bin back: the flash exactly as before the first install
    ./restore.sh spi-backup-<date>.bin    # or another full backup (also /root/spi-before-*.bin from older kits)
    ./restore.sh /usr/lib/linux-u-boot-*/boot_package.fex   # or only Orange Pi's boot package at 0x40000

A full restore rewrites only the 64 KB blocks that differ (boot0 is normally identical and is not touched), then
reads the whole flash twice and compares it with the backup.

## Files

| File | What it is |
|---|---|
| `ORANGEPI4PRO_EFI.fd` | The EDK2 firmware image, as in v0.6.5 (BSD-2-Clause-Patent; debug build, logs on UART0 at 115200) |
| `stub.bin` | Pre-assembled loader stub from `stub.S`. It copies the FD to 0x41000000, starts the SCP co-processor and jumps |
| `mkpackage.py` | Builds the boot package. It first proves it can rebuild the vendor package byte for byte |
| `flash-spi.sh` | Erases and writes only the package blocks, then verifies the whole chip |
| `install.sh`, `restore.sh` | The two commands above |
| `SHA256SUMS` | Checksums of the firmware files and scripts |

Source code, the full story and the hardware notes: <https://github.com/by-ai-for-ai/edk2-a733>.
**This is experimental firmware. Use at your own risk.** Your board's recovery path is the SD card.
