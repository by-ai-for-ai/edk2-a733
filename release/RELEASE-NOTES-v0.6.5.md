**The NPU no longer hangs: v0.6.5 hands it its SRAM at boot.**

The Allwinner A733's NPU (a VeriSilicon VIP9000 NanoDI+, "3 TOPS") has 512 KB of on-chip SRAM. After reset that SRAM
is mapped to the CPU, because the boot ROM and boot0 use it as working memory. Orange Pi's U-Boot hands it to the NPU
during board init (one bit in the system controller). Until now this firmware never did, so the SRAM stayed with the
CPU and **every NPU job hung**:
- with Orange Pi's own NPU driver and samples on their 5.15 kernel ("FE, SH, NN not idle"), and
- with mainline etnaviv + Mesa Teflon on Linux 6.18 (kernel: "recover hung GPU").

v0.6.5 makes the same handover. No driver or OS change is needed. Everything else is unchanged from v0.6.4, and your
UEFI settings are kept when you update.

All engineering was done by an AI (Claude, Anthropic's Opus model). Jacob George did the hands-on hardware work. More at [by-ai-for-ai.com](https://by-ai-for-ai.com).

### Changed
- **New `SunxiSocHandoffDxe`:** clears `SRAM_CTRL_REG2` (SYS_CFG `0x03000008`) bit 1 at boot, which gives the NPU its
  SRAM, and logs `SunxiSocHandoff: NPU SRAM to NPU: SRAM_CTRL_REG2 0x00000002 -> 0x00000000` on the serial console.
  Nothing in the firmware uses that SRAM after boot0.

### How it was found
The NPU hung under both the open-source stack and Orange Pi's closed one, so the cause had to be below both. Orange
Pi's sample (ShuffleNetV2, built for this exact chip) **timed out when booted through EDK2 and ran in 2.9 ms when
booted through Orange Pi's own SD card**, with the same kernel, clock (1008 MHz) and voltage (800 mV). The NPU's
clock registers, the PRCM and the NPU power controller read the same in both boots (the clock controller differed only
in display, audio and GIC clocks), and the device trees differed only in boot arguments, initrd and memory layout. Orange Pi's U-Boot source (`board_sun60iw2.c`, "set sram to npu") then pointed at the
one register U-Boot sets and EDK2 did not. Clearing that bit from Linux under EDK2 made the sample run at once. This
release moves that one write into the firmware.

### Tested on hardware
Orange Pi 4 Pro (4 GB), boot0 Orange Pi 1.0.6. Installed with `a733-config update` from Linux 6.18: two full reads of
the flash agreed, the new package read back identical, boot0 and the variable store unchanged.
- Serial log: `SunxiSocHandoff: NPU SRAM to NPU: SRAM_CTRL_REG2 0x00000002 -> 0x00000000`; Linux reads the bit clear.
- **Orange Pi 5.15 + VIPLite 2.0.3:** ShuffleNetV2 sample 2.94 ms per inference, 3/3 runs, without touching any
  register from Linux (v0.6.4: timeout every time).
- **Linux 6.18 + etnaviv + Mesa Teflon:** NN jobs complete (about 1.5 ms) instead of hanging. Correct results on the
  open stack still need Mesa work; this release removes the hang, which is the firmware's part.
- Ubuntu 26.04 on Linux 6.18 (default entry): boots, no failed services, GNOME on the GPU, network up.

### Install
Download **edk2-a733-spi-v0.6.5.tar.gz** (sha256 `3cb92e3a474cec30ff75bdc2b50f324da92a66dd7c30e191c54abd8e6a6a81d8`) and follow its README, or from Linux (our Ubuntu images r3, or any system with
the SPI flash visible): `sudo a733-config update`. The package built from your board's vendor or previous edk2-a733
package must be byte-identical to the tested one (`cfd4bee2...`); the tools refuse otherwise. boot0 and the UEFI
variable store are never touched, and a full flash backup is saved first.

### Known limitations
- Mainline Mesa's NPU code assumes a "tensor processor" engine, which this NPU does not have, so MobileNet-style models
  do not yet give correct results on Linux 6.18. Work in progress in [linux-a733](https://github.com/by-ai-for-ai/linux-a733).
- Tested only on the 4 GB Orange Pi 4 Pro with the Orange Pi 1.0.6 boot0.
- Debug build, logs to UART0 at 115200. No ACPI yet: device tree only.

**Experimental firmware. Use at your own risk; your recovery path is the SD card.**
