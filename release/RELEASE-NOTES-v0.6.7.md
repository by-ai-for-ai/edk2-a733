**Orange Pi 4 Pro install kit v0.6.7: boards whose SPI flash is empty can now be installed.**

Some Orange Pi 4 Pro boards leave the factory with nothing in the SPI flash and boot from the SD card only. The
v0.6.6 installer assumed Orange Pi's boot0 was already in the flash, and on those boards it stopped at step 2 with
"no boot0 at the start of the SPI flash" ([issue #6](https://github.com/by-ai-for-ai/edk2-a733/issues/6); thank you
@SirDonZ for the report and the dumps). **The firmware is unchanged** (the same `ORANGEPI4PRO_EFI.fd` and `stub.bin`
as v0.6.5, the same package `cfd4bee2...`); only the installer changed.

> **The empty-flash path has NOT been tested on hardware yet.** We have no working Orange Pi 4 Pro at the moment (a
> replacement is on its way). The scripts were run against a simulated 16 MB flash (below). The installer asks for
> `--untested` on this path and keeps a full backup that `restore.sh` writes back exactly. **Testers welcome:**
> please report on issue #6, with a serial log (UART0, 115200 baud) if you can.

All engineering was done by an AI (Claude, Anthropic's Fable model). Jacob George does the hands-on hardware work. More at [by-ai-for-ai.com](https://by-ai-for-ai.com).

### Changed (install.sh / flash-spi.sh / restore.sh)
- **Empty SPI flash:** when the boot0 area (the first 0x3a000 bytes) is erased, the installer takes Orange Pi's SPI boot0 from the
  user's own system (`/usr/lib/linux-u-boot-*/boot0_spinor_a733.fex`, or `--boot0 FILE`). It accepts the file only
  if its SHA-256 is in the same table as before (`977e6a76...` from 1.0.6, `7f0babc2...` from the Linux 6.6 images)
  and writes it at 0x0 after the package, so an interrupted install leaves no boot0 and the boot ROM skips the flash.
  No vendor file is shipped. An existing boot0 is never replaced, nothing below 0x40000 is erased, and anything
  between the end of boot0 and 0x40000 is left as it is.
- **The first run reports everything:** without a flag it saves the backup, describes the flash and also builds
  the package from the vendor files, then stops if the path is untested. So one run shows whether the board's
  own boot package gives the tested firmware package.
- **Stops that say what was found:** if the start of the flash is neither a boot0 nor erased, the installer prints
  the first 16 bytes, which 64 KB blocks hold data and which known signatures exist, and asks for them on issue #6.
- **`restore.sh` accepts a backup of an empty flash** and returns the flash to empty.
- `--untested` replaces `--untested-boot0` (still accepted). The empty-flash path needs it whichever boot0 is used.
- Unchanged: the full backup is always taken first; the package must be byte-identical to the hardware-tested one,
  with no override; only the package blocks are erased; 0xF00000 and above are never touched.

### Why writing the file is enough
The flash our firmware was tested with is boot0 at 0x0, the boot package at 0x40000 and UEFI variables from
0xF00000, and its boot0 is byte for byte Orange Pi's 1.0.6 `boot0_spinor_a733.fex` (`977e6a76...`). (The factory
flash of that board also had 4 KB of filler just below 0x40000; the board ran for weeks with that block erased.) The
installer produces that layout on an empty flash, from the files on the user's system.

### Tested (simulated flash, no board)
Linux `mtdram`, 16 MB, with 64 KB and with 4 KB erase blocks, 27 checks each, all passing:
empty flash with the 1.1.0 boot0 file (stops without `--untested`; installs with it; boot0 equals the file, the
package equals `cfd4bee2...`, the variable area is untouched; a second run finds the firmware already installed;
`restore.sh` returns the flash to empty), an empty boot0 area with data elsewhere, both high in the flash and
in the 4 KB just below 0x40000 (left alone, and restored exactly), the 1.0.6 boot0 file
(still needs `--untested`), no boot0 file, a boot0 file that is not in the table (refused), an unrecognised start of
flash (refused even with every override), and the two existing paths: a flash that already has the 1.0.6 boot0
(installs without a flag, boot0 not rewritten, exact restore) and one with the 1.1.0 boot0.

### Install
On the board as root, from an Orange Pi SD card:

```
apt install mtd-utils
tar xzf edk2-a733-spi-v0.6.7.tar.gz && cd edk2-a733-spi-v0.6.7
./install.sh                # saves the backup, prints what is in the flash, stops on an untested path
./install.sh --untested     # after reading what it printed
```

Then power off, take the SD card out and power on. If the firmware does not come up, put the Orange Pi SD card back
(the boot ROM always tries SD first), boot it, and run `./restore.sh` in the same directory.

### Known limits
- Not run on a real board yet: the empty-flash path, and the 1.1.0 boot0.
- Checked after release (2026-12-14) with the boot files from Orange Pi's own 4 Pro 1.1.0 image
  (`Orangepi4pro_1.1.0_ubuntu_resolute_desktop_xfce_linux6.6.98`): its `boot_package.fex` (`b3c3bf61...`) gives
  exactly the tested package `cfd4bee2...`, its `boot0_spinor_a733.fex` is `7f0babc2...`, and all 27 simulated-flash
  checks pass with those two files. The first run shows the same check for the files on your board.
- The firmware has only been tested on a 4 GB board.
