# r4: one Ubuntu image for every A733 board + SD card maker (plan, 2026-12-06; RELEASED 2026-12-06 as ubuntu-26.04-images-2026.12.06-r4, testers: issue #6)

Goal: one OS image that boots on the Orange Pi 4 Pro, Orange Pi Zero 3W and Radxa Cubie A7A, with GPU and NPU working,
plus a card-maker tool for boards whose firmware lives on the SD card. Rule: **no vendor binaries in any release.**

## Blocking before release

- [x] **Universal device tree choice in GRUB.** DONE 2026-12-06: scripts/image/grub/grub.cfg; QEMU: default + "Radxa Cubie A7Z" refused, 4 Pro/Zero 3W/A7A names matched; hardware: Zero 3W and A7A booted their own DTB through it. 4 Pro string "Orange Pi 4 Pro" taken from the v0.6.5 tag. STILL TODO in the builder: GRUB core from $cmdpath (no fs-uuid search). EDK2 reports the board in SMBIOS (Type 1 product: "Orange Pi 4 Pro"
      [check the exact v0.6.5 string], "Orange Pi Zero 3W", "Radxa Cubie A7A"). GRUB (`smbios.mod`) reads it and picks
      the DTB. Unknown or empty product = stop with a message, never a default DTB. Test the refuse path in QEMU, the
      match path on both boards. GRUB must use the device it was loaded from (no fs-uuid search: an r3 disk with the same
      UUID could supply a grub.cfg that hardcodes another board's DTB).
- [x] **Build from the image builder, never from today's cards.** DONE 2026-12-06: scripts/image/build-ubuntu-image.sh (x86-64 + qemu-user-static) built ubuntu-26.04-a733-edk2-xfce.img; scripts/image/secrets-gate.sh PASS (Wi-Fi keys, board passwords, SSH keys: 0 in raw image and files; no host keys/authorized_keys/saved logins/machine-id; positive control found). Booted from fresh cards on the Zero 3W (Wi-Fi via the card maker's vendor-firmware copy, BT UP, no failed units) and the A7A (Ethernet, GPU powervr + NPU etnaviv bound, no failed units); GRUB picked each board's DTB by SMBIOS name. Those carry the WiFi key, set passwords, an SSH key and
      host keys. Release gate: count matches of the WiFi key / password / SSH key in every final image (must be 0).
- [x] **Audit every a733-* script, service and rule for Orange Pi 4 Pro assumptions** (2026-12-06: board-init gated; a733-config refuses non-4-Pro by name; UART Bluetooth gated to 4 Pro/Zero 3W; ethernet-leds acts only on DT LED nodes; bt-reset/bt-addr generic; wifi-firmware = harmless download on the A7A - A7A USB WiFi still TODO) (board-init was found by accident):
      a733-config (writes mtd0 - the A7A has an 8 MB mtd0 with a different layout), a733-bluetooth (ttyS1, SDIO AIC8800;
      the A7A's is USB), a733-ethernet-leds (YT8531), a733-wifi-firmware (SDIO 8800d80 only), a733-bt-addr, a733-bt-reset.
      Gate each on the DT compatible or make it board-aware.
- [ ] **The 4 Pro cannot be tested** (bench unit dead). Either keep r3 as the 4 Pro image, or say "not booted on a 4 Pro"
      in the r4 notes. No 4 Pro firmware release from `multiboard`.
- [x] **Source-built artifacts only:** VERIFIED 2026-12-06 on both boards with the source-built kernel/modules/DTBs (linux-a733 873f22c+, build 'Sun Dec 6 08:10:22') + libteflon.so built on the A7A from mesa-main.tar.xz (pax commit 3978c342) + mesa/npu 0001-0017: no failed units, Zero 3W DP-1 connected, MobileNetV1 4.9/6.1 ms, SSD + MobileDet detections = CPU. Artifacts + SHA256SUMS: /mnt/hdd-raid/r4-artifacts. (2026-12-06: linux-a733 build.sh now builds all 3 DTBs; fresh build OK - Zero 3W DTB content = tested, A7A = tested + model name, etnaviv.ko carries the hwdb entry. Mesa: the 4 Pro's source was /var/tmp/mesa-main.tar.xz = GitLab archive of commit 3978c342b8e6ebcc394787da1f680d20e8d2abf4, which is NOT in upstream mesa/mesa (a fork's main) -> ship that tarball (sha256 4364c953...) + patches as the source; libteflon building on the A7A. Pending: board test of the source-built kernel + libteflon.) etnaviv.ko from linux-a733 patch 0026 (NPU hwdb), kernel + all three DTBs from
      build.sh, libteflon.so from Mesa main 3978c34 + linux-a733/mesa/npu 0001-0017. Re-run MobileNetV1, SSD and MobileDet
      on both boards against those builds (today's numbers came from the 4 Pro backup binaries).
- [x] **Card maker** DONE 2026-12-06: tools/sdcard-maker/a733-make-card. Zero 3W card = byte-identical (d7112d84) to the hand-built card that booted; A7A picks the SD/eMMC boot0 by hash and reproduces the running v5 package (af36bafd); refuses wrong vendor image, GPT OS image, unpatched FD, non-removable disk. (Zero 3W, A7A): takes the user's own official vendor image (pinned SHA-256 per board/version),
      finds boot0 and the boot_package by magic scan, A7A: the SD/eMMC boot0 (sector 256), not the UFS copy (2064);
      mkpackage Gate A (vendor package rebuilt byte-exact) + Gate B; MBR layout with ESP at sector 65536; refuses
      non-removable targets; reads back and compares.

## Not blocking

- DONE 2026-12-06: DRAM check is now a 64 MB grid over every power-of-two window from a 1 GB boot window (1-16 GB boards); fixes a probe race that missed the A7A's 6 GB misreport on ~1 warm boot in 3 and hung the kernel. A7A 10/10 warm reboots + Zero 3W keep-path verified. 8/16 GB and a real 6 GB board (Zero 4 ordered) still untested on hardware.
- Card maker copies the Zero 3W Wi-Fi/BT firmware from the user's own vendor image to \\aic8800d80 on the ESP (the Zero 3W has no Ethernet to download it). Re-download the Radxa image for the A7A card-maker path (backup of the vendor card: /mnt/hdd-raid/vendor-card-backups).
- A7A loads the SDIO aic8800 driver at boot for nothing (its Wi-Fi is USB): ~2 s; gate modules-load by board.
- NPU benchmark not re-run on the r4 image itself (same sha-verified libteflon/etnaviv as the 08:10 board test).

- (superseded, see DRAM grid above)
- Zero 3W tree includes the 4 Pro file: make the GPIO-consumer diff a build.sh check against a per-board allowlist.
- A7A boot is slow (Xorg at ~79 s vs ~15 s on the Zero 3W): find the probe that times out (eMMC slot? UFS? audio I2C 0x1a).
- A7A Ethernet MAC is random each boot: derive a stable one (Radxa passes a SID-based mac_addr from U-Boot).
- A7A WiFi/BT: AIC8800 USB variant needs the USB driver. Zero 3W: USB-C data role switch; DP in the firmware (GOP).
- Per-board GPU/NPU clocks: check clk_summary (gpu0, npu) against the rail voltage on every new board.
