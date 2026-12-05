# Bring-up checklist: Radxa Cubie A7A and Orange Pi Zero 3W (2026-12-05)

Rule for the whole day: **SD card only, zero writes to on-board storage** (SPI-NOR, eMMC, UFS) until that
board's evidence below is captured and backed up twice. Rollback at every step = pull the SD card.
Never write a PMIC voltage, and never copy a value from another board.

## 0. Before power
- [ ] Measure the PSU output at the plug: 5.0-5.25 V. Measure the UART adapter's TX idle level: 3.3 V (never 5 V).
- [ ] Wire UART: GND, board TX -> adapter RX, board RX -> adapter TX. No VCC wire.
- [ ] Cooler fitted before the first boot.
- [ ] Two boards at once: one CP2102 per board, labelled. Address them by USB port, not ttyUSBn (those swap):
      /dev/serial/by-path/pci-0000:17:00.0-usb-0:2:1.0-port0 and .../pci-0000:17:00.0-usb-0:3.4:1.0-port0;
      run one a733-console.py per path with its own -o log.
- [ ] Console: `tools/uart/a733-console.py -d /dev/ttyUSBx -o <board>-boot0.log` (finds the baud by itself;
      boot0 on the Orange Pi 4 Pro ran at ~56000, not 115200).

## 1. Vendor image boot - evidence (each board)
Images ready on the RAID: /mnt/frigate-raid/backups/a733-saturday/ (README.txt there):
A7A = Radxa's official t8 image; Zero 3W = the OFFICIAL Orange Pi Zero 3W 1.0.2 image (/mnt/hdd-raid/zero3w-vendor/*.img, sha verified).

- [ ] boot0 log: DRAM type/clock/size line, `para2`, PMIC line, the boot device it picks.
- [ ] From vendor Linux (root):
  - [ ] `cat /proc/device-tree/compatible`, `/proc/device-tree/model`; save `/sys/firmware/fdt` (live DTB).
  - [ ] AXP8191 full register dump (i2c bus of r_i2c0, addr 0x36) + `/sys/kernel/debug/regulator/regulator_summary`.
  - [ ] PIO dump 0x02000000-0x02000800 and R_PIO dump 0x07025000-0x07025080 (`scripts/pio_dump.py`).
  - [ ] boot0 header at 0x4A000000 (first 0x80 bytes) - confirms the DRAM-size offsets the firmware reads.
  - [ ] `/proc/mtd`, `dmesg | grep -i -E "spi|nor|jedec"` -> SPI-NOR present? JEDEC ID?
  - [ ] `lsblk`, eMMC/UFS present? `lspci` with the NVMe HAT fitted (A7A: try the Pi 5 cable; if nothing, suspect the cable pinout).
  - [ ] `cat /sys/kernel/debug/gpio` (which pins the vendor kernel holds, and their levels).
- [ ] Backups, each read twice and compared: full SPI-NOR (if present); first 32 MB of the SD; eMMC boot0/boot1 areas (if fitted).
- [ ] Save everything to `research/boards/<board>/` and the backups to the RAID.

## 2. Fill in the board table
- [ ] Cubie A7A (`Platform/Radxa/CubieA7APkg/Library/CubieA7ABoardLib`): check PE11/PE13/PE12 and PM5 against the live
      PIO/R_PIO dump + debugfs gpio; DC1SW1 against the PMIC dump (reg 0x11 bit 3) and the Ethernet PHY wiring.
- [ ] Zero 3W (`Platform/OrangePi/OrangePiZero3WPkg/...`): find PCIe power/PERST# on the board; USB VBUS PL8 (usb0).
- [ ] Record the real SD layout from the vendor image: boot0 offset(s), boot_package offset (scan for magics).
- [ ] cldo5 on the A7A: is it serdes 1.8 V, SD vqmmc, or both? Decide UHS handling from the live voltage, not the DT.

## 3. First EDK2 boot (second SD card, every table action still off)
- [ ] Build the board's firmware, package it with that board's OWN vendor boot0/ATF (mkpackage Gate A must
      reproduce the vendor package byte-exact first).
- [ ] Target: serial banner -> SD -> USB keyboard -> GRUB. Volatile variables on boards without SPI-NOR.

## 4. Enable one action at a time (each against the live dump)
- [ ] USB VBUS -> USB devices enumerate.
- [ ] DC1SW1 (A7A only) -> Ethernet PHY link under Linux.
- [ ] PCIe (A7A; Zero 3W only once PERST# is known) -> NVMe in the boot menu.

## 5. Only after an SD soak
- [ ] A7A: write SPI-NOR (if present) with the kit; rollback = vendor SD (BROM tries SD first) + `a733-config restore`.
- [ ] Never an in-circuit SPI programmer.

## Open questions to settle on the boards
- Zero 3W: is the Type-C DCIN the same port as the DisplayPort alt-mode port? (Matters for the RayNeo glasses.)
- Do the boot0 consoles run at 115200 or a different rate on these boards?
- A7A: does the Pi 5 NVMe HAT ribbon work, or is Radxa's cable needed?
