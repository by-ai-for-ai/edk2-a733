# EDK2 UEFI for the Orange Pi 4 Pro (Allwinner A733): SPI install kit v0.6.7

> **New in v0.6.7: boards whose SPI flash is empty can be installed.** Some Orange Pi 4 Pro boards leave the factory
> with nothing in the SPI flash and boot from the SD card only. The v0.6.6 installer assumed Orange Pi's boot0 was
> already there and stopped with "no boot0 at the start of the SPI flash"
> ([issue #6](https://github.com/by-ai-for-ai/edk2-a733/issues/6)). The firmware is still the same as v0.6.5
> (byte-identical `ORANGEPI4PRO_EFI.fd` and `stub.bin`, same package `cfd4bee2...`). Only the installer changed:
>
> - **Empty flash:** it takes Orange Pi's SPI boot0 from your own system
>   (`/usr/lib/linux-u-boot-*/boot0_spinor_a733.fex`, or `--boot0 FILE`), accepts it only if its SHA-256 is in the
>   table below, and writes it at the start of the flash, after the package. An existing boot0 is never replaced.
>   **This path has not run on hardware yet**, so it asks for `--untested`.
> - **One run tells you everything:** the first run without a flag saves the backup, says what is in the flash and
>   also tries to build the package from your vendor files, before it stops on an untested path.
> - **Clearer stops:** when the start of the flash is neither a boot0 nor erased, it prints the first bytes, which
>   64 KB blocks hold data and which known signatures it found, instead of "blank or foreign flash".
> - **`restore.sh`** also restores a backup of an empty flash, which puts the flash back to empty.
> - `--untested` is the new name of `--untested-boot0` (the old name still works).
>
> As before: it **always saves a full backup of the 16 MB flash first** (`spi-original.bin`, never overwritten, plus
> `spi-backup-<date>.bin`), and writes only if the package it builds from your vendor files is **byte-identical to
> the package tested on hardware**. That check cannot be skipped.

Firmware written by AI ([by-ai-for-ai.com](https://by-ai-for-ai.com)). This kit puts a real UEFI into the board's own
16 MB SPI-NOR flash. The board then boots **with no SD card and no U-Boot**:

    Boot ROM -> boot0 (vendor, unchanged) -> ATF/BL31 (vendor, unchanged) -> EDK2 UEFI -> your OS (GRUB, EFI stub, ...)

## Which Orange Pi versions

| What the installer finds at the start of your SPI flash | Status |
|---|---|
| boot0 `977e6a764720491225e3f65402e9b2fab9a0c357fac7b0cb81bee20d6258d03f` (Orange Pi 1.0.6, Linux 5.15) | **Tested** on a 4 GB board |
| boot0 `7f0babc242c1e4614c7243bd2c45a980e4385727ffbb544a7c8f2d324cf8dc07` (Orange Pi Linux 6.6 images, 1.1.0) | **Not yet tested on hardware**; needs `--untested` |
| Nothing: the boot0 area (the first 0x3a000 bytes) is erased | **Not yet tested on hardware**; needs `--untested`. boot0 comes from the file on your system and must be one of the two above |
| another boot0 | Refused; the installer prints what to post on issue #6 |
| anything else | Refused, with a description of what is there |

The boot0 hash is the SHA-256 of the first 0x3a000 bytes of the flash, or of `boot0_spinor_a733.fex` on an empty
flash. Orange Pi's file and the boot0 in a factory-programmed flash are the same bytes: our own board's flash
started with exactly the 1.0.6 file.

**An empty flash, what we know (no board yet):** the flash our firmware was tested with is laid out as boot0 at
0x0, the boot package at 0x40000 and UEFI variables from 0xF00000. (Our board's factory flash also had 4 KB of
filler just below 0x40000; the board ran for weeks after that block was erased, so boot does not need it.) The
installer produces that layout on an empty flash, and leaves alone anything it finds between the end of boot0 and
0x40000. The script was run against a simulated 16 MB flash (Linux `mtdram`, 64 KB and 4 KB erase blocks) for
every row of the table, including backup and exact restore. What has not been seen is a real board starting from
a flash written this way.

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
    tar xzf edk2-a733-spi-v0.6.7.tar.gz && cd edk2-a733-spi-v0.6.7
    ./install.sh

On a board with Orange Pi 1.1.0, or with an empty SPI flash, the first run saves the backup, prints what it found
and stops. If that matches the table above and you want to test, run `./install.sh --untested` (and please tell us
on issue #6 how it went, with a serial log from UART0 at 115200 if you can). Then power off, **remove the SD card**,
and power on.

On an empty flash the installer looks for `/usr/lib/linux-u-boot-*/boot0_spinor_a733.fex`, which Orange Pi's images
carry. If yours is somewhere else, give it with `--boot0 /path/to/boot0_spinor_a733.fex`.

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
reads the whole flash twice and compares it with the backup. If the flash was empty before the install, the restore
makes it empty again and the board boots from the SD card only, as it did before.

## Files

| File | What it is |
|---|---|
| `ORANGEPI4PRO_EFI.fd` | The EDK2 firmware image, as in v0.6.5 (BSD-2-Clause-Patent; debug build, logs on UART0 at 115200) |
| `stub.bin` | Pre-assembled loader stub from `stub.S`. It copies the FD to 0x41000000, starts the SCP co-processor and jumps |
| `mkpackage.py` | Builds the boot package. It first proves it can rebuild the vendor package byte for byte |
| `flash-spi.sh` | Erases and writes only the package blocks (and boot0 into an erased boot0 area), then verifies the whole chip |
| `install.sh`, `restore.sh` | The two commands above |
| `SHA256SUMS` | Checksums of the firmware files and scripts |

Source code, the full story and the hardware notes: <https://github.com/by-ai-for-ai/edk2-a733>.
**This is experimental firmware. Use at your own risk.** Your board's recovery path is the SD card.
