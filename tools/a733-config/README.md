# a733-config

Manage the edk2-a733 UEFI firmware in the Orange Pi 4 Pro's SPI flash from Linux, like Orange Pi's
`orangepi-config`. Installed on the edk2-a733 Ubuntu images; on any other system copy `a733-config` to
`/usr/local/sbin/` and `../spi-release/flash-spi.sh` to `/usr/local/lib/a733-config/`.

    sudo a733-config            # menu
    sudo a733-config status     # running firmware, what is in the flash
    sudo a733-config backup     # whole 16 MB flash -> /var/lib/a733-config/spi-<date>.bin
    sudo a733-config update     # latest release from GitHub (or: update edk2-a733-spi-vX.tar.gz)
    sudo a733-config restore <backup.bin | boot_package.fex>

**No vendor image needed for updates.** The boot package already in the flash supplies the vendor parts (ATF,
SCP firmware and its device tree); only the EDK2 part is replaced. The new package must be byte-identical to the
one that release was tested with, or nothing is written. boot0 and the UEFI variable store are never touched, and
every write is read back and checked.

Needs the SPI flash to be visible as `mtd0`: the vendor 5.15 kernel, or linux-a733 v0.1.1+ on Linux 6.18. Needs
`python3`, `mtd-utils` and (for `update` without a file) `curl`; the menu uses `whiptail`.

Tested on the board (Linux 6.18, 2026-12-02): status, backup, restore of the v0.6.3 package, then `update` from
GitHub back to v0.6.4. Afterwards the whole flash was bit-identical to the backup taken before.
