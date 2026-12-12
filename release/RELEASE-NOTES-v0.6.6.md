**Orange Pi 4 Pro install kit v0.6.6: boards shipping with Orange Pi's current OS (1.1.0) are no longer refused, and the
installer always saves a full backup of the flash first.**

New Orange Pi 4 Pro boards come with Orange Pi's 1.1.0 (Linux 6.6) in the SPI flash. The v0.6.5 kit only accepted the
boot files of Orange Pi 1.0.6, so on those boards it stopped at step zero
([issue #6](https://github.com/by-ai-for-ai/edk2-a733/issues/6)). **The firmware is unchanged** (the same
`ORANGEPI4PRO_EFI.fd` and `stub.bin` as v0.6.5, the same package `cfd4bee2...`); only the installer changed.

> **The 1.1.0 path has NOT been tested on hardware yet.** We have no working Orange Pi 4 Pro at the moment (a
> replacement is on its way). It is built on an offline comparison (below). The installer therefore asks for
> `--untested-boot0` on 1.1.0 boards, and keeps a full backup that `restore.sh` writes back exactly. **Testers
> welcome:** please report on issue #6, with a serial log (UART0, 115200 baud) if you can.

All engineering was done by an AI (Claude, Anthropic's Opus model). Jacob George does the hands-on hardware work. More at [by-ai-for-ai.com](https://by-ai-for-ai.com).

### Changed (install.sh / restore.sh)
- **Full backup first, always:** the whole 16 MB flash is read twice, compared and hashed, and saved next to
  `restore.sh` as `spi-original.bin` (first run only, never overwritten) and `spi-backup-<date>.bin` (every run),
  plus a copy in `/root`. If the backup cannot be saved and read back, nothing is written.
- **boot0 table instead of one pinned hash:** Orange Pi 1.0.6 (`977e6a76...`) is tested; Orange Pi's Linux 6.6
  boot0 (`7f0babc2...`) is known but untested and needs `--untested-boot0`; any other boot0 stops the install and
  prints the hashes to post on issue #6. `--i-know-what-im-doing` accepts an unknown boot0, still after the backup.
- **No fixed vendor package any more:** the 6.6 images have `boot_package.fex` instead of
  `boot_package_a733_nvme.fex`. The installer tries the Orange Pi package files on the system and the package already
  in the flash, and writes only if the result is **byte-identical to the package tested on hardware**. This check has
  no override.
- **`restore.sh` restores exactly:** with no argument it writes `spi-original.bin` back, rewriting only the 64 KB
  blocks that differ, then reads the whole flash twice and compares it with the backup. It warns if a backup already
  contains this firmware. A vendor `boot_package.fex` can still be given to restore only the package.

### 1.0.6 vs 1.1.0, compared offline
- **boot0** (SPI, 0x3a000 bytes): Orange Pi's orangepi-build has one SPI boot0 for all its A733 boards. It changed
  once, with their Linux 6.6 update (March 2026), from `977e6a76...` to `7f0babc2...`, and their Zero 4 6.6 image ships
  `7f0babc2...`. Same header and size; the strings differ only in the build tag ({a2322351} to {4721ad08}), the DRAM
  library version (V0.601 to V0.6034) and a new chip-ID check on boot parameters.
- **Boot package:** BL31 (`monitor`, `8af16b86...`), SCP firmware (`07e6b976...`), the SCP device tree
  (`7d54abbf...`) and the U-Boot header fields our loader copies are byte-identical in Orange Pi's 1.0.6 4 Pro package
  and in their 6.6 packages for the Zero 4 (1.0.0) and Zero 3W (1.0.2); only U-Boot itself differs, and this firmware
  replaces U-Boot. From each of them `mkpackage.py` builds exactly the tested package `cfd4bee2...`.
- Our firmware already boots after Orange Pi's 6.6-generation SD-card boot0 on the Zero 4 and Zero 3W. Not seen yet:
  this firmware starting after the 6.6 **SPI** boot0 on a 4 Pro.

### Tested
- On a simulated 16 MB flash (Linux `mtdram`, with real mtd-utils, both 64 KB and 4 KB erase blocks): install on a
  1.0.6 flash, on a 1.1.0-style flash (6.6 boot0 + a 6.6 boot package), refusal of an unknown boot0 and of a package
  whose BL31 differs by one byte, and `restore.sh` returning each flash to its original SHA-256.
- The firmware and the package written are the ones v0.6.5 was tested with on a 4 GB Orange Pi 4 Pro (1.0.6).
- **Not tested:** any real 4 Pro with 1.1.0; 6, 8 and 16 GB 4 Pro boards.

### Install
Download **edk2-a733-spi-v0.6.6.tar.gz** and follow its README. On the board, as root, from an Orange Pi SD card:

    apt install mtd-utils
    tar xzf edk2-a733-spi-v0.6.6.tar.gz && cd edk2-a733-spi-v0.6.6
    ./install.sh                       # 1.0.6: installs. 1.1.0: saves the backup, prints the hashes, stops
    ./install.sh --untested-boot0      # 1.1.0, if you want to test

To go back: boot the Orange Pi SD card (the boot ROM always tries SD first) and run `./restore.sh` in the same directory.

**Experimental firmware. Use at your own risk; your recovery path is the SD card.**
