# A733 board facts for the multi-board port (gathered 2026-12-03)

Boards: Orange Pi 4 Pro (current, the only one supported so far; bench unit died 2026-12-03), Radxa Cubie A7A
(4 GB, arriving 2026-12-05), Orange Pi Zero 3W (4 GB, arriving 2026-12-05).

Sources (facts only, no code copied):
- A7A: alexcaoys/allwinner-bsp `configs/linux-6.18/sun60i-a733-cubie-a7a.dts` (local ~/kbuild6/allwinner-bsp).
- Zero 3W and OPi 4 Pro: orangepi-xunlong/linux-orangepi branch orange-pi-6.6-sun60iw2,
  `arch/arm64/boot/dts/allwinner/sun60i-a733-orangepi-{zero3w,4-pro}.dts`.
- Boot layout: armbian/build `config/boards/cubie-a7z.csc` (Radxa SD offsets), PR #10103 (Zero 3W support).

| Item | OPi 4 Pro | Cubie A7A | OPi Zero 3W |
|---|---|---|---|
| PMIC | AXP8191 @0x36 on r_i2c0 (+AXP515 @0x34) | DT says AXP8191 @0x36, but the chip is marked **AXP318W** (photo 2026-12-05): confirm chip ID (reg 0x0E) before trusting any AXP8191 rail map | AXP8191 (+AXP515 @0x34) |
| PMIC rail ranges in DT | baseline | identical to OPi | identical (vendor file) |
| DC1SW1 | Ethernet PHY 3.3 V | Ethernet PHY 3.3 V (phy3v3-supply) | gmac0 disabled (no Ethernet) |
| DC1SW2 | SD + eMMC vmmc | SD + eMMC vmmc | SD vmmc |
| cldo5 | PCIe/serdes 1.8 V (we pin 1.8 V fixed) | serdes1v8 AND SD/eMMC vqmmc (conflict, check live) | SD vqmmc18 (vendor) |
| SD (mmc0) | PF0-5 func 2, CD PF6 low | same | same |
| eMMC (mmc2) | 8-bit | 8-bit, HS400 1.8 V | 8-bit |
| UFS | yes (vendor) | disabled in BSP DT | okay in vendor DT |
| SPI-NOR | yes, 16 MB XMC (firmware + UEFI vars live here) | **fitted: Winbond 25Q64JW (8 MB, 1.8 V part), photo 2026-12-05** - check PC-bank I/O voltage before any SPI access | spi0 DISABLED in DT, likely no flash |
| PCIe power / PERST# / WAKE# | PL3 / PD22 / PD21 | PE11 / PE13 / PE12; 1.8 V bldo1, 3.3 V dcdc1 | WAKE PD21; no reset-gpios in DT; bldo1/dcdc1 |
| PCIe form | onboard M.2 | FPC ribbon, PCIe 3.0 x1 (Pi 5 HAT, cable pinout unconfirmed) | FPC (per press) |
| USB VBUS | usb1: PB7 active-low | usb0: PL2 high, usb1: PM5 high | usb0: PL8 high |
| LEDs | - | PJ26 green power (active-low), PJ27 blue user | ? |
| Fan | - | pwm-fan on s_pwm0 ch7 | ? |
| Ethernet | gmac0 RGMII YT8531 | gmac0 RGMII, tx-delay 12, rx-delay 10 | none |
| WiFi/BT | AIC8800 (SDIO) | wifi_power_en PM0, wifi_chip_en PM1 | ? |
| SD boot offsets | boot0 @8 KB (sector 16) + copy @128 KB (sector 256); OPi boot_package layout | boot0 @128 KB, boot_package @12288 KB (Armbian A7Z config, Radxa image) | Orange Pi layout (family default) |
| boot0 console | ~56000 baud observed on OPi 4 Pro (not 115200) | ? | ? |
| DRAM | LPDDR5 | LPDDR5 | LPDDR5 |

## Firmware (edk2-a733) facts
- RAM size: detected from boot0's header at 0x4A000000 (commit 8393da3); PcdSystemMemorySize = 4 GB boot window and
  fallback. GAP: boards with < 4 GB (Zero 3W 1/2 GB, A7A 2 GB) - window must be min(detected, 4 GB), fallback 1 GB.
- Board-specific code today: SunxiPcieDxe (PL3/PD22/PD21), SunxiUsbDxe (PB7 VBUS), SunxiPmicDxe (enables DC1SW1),
  SunxiSmbiosDxe strings, logo, DTB bundled in the FD header (256 KB room), SPI-NOR FVB for variables.
- Lesson: never copy the OPi pinned PMIC voltages to another board; pin each board to its own live hand-off dump.

## Display
- A7A: HDMI (hdmi0) only - **NO USB-C DisplayPort** (corrected 2026-12-05). Radxa's own A7A DTB (rsdk-t8, 5.15.147-10)
  has no Type-C controller, no phy-switcher, no altmode, edp0 disabled; the board's only USB-C is 5V_IN. The
  `#define TYPEC_DP 1` in the BSP DT source only selects combo-phy0 lane_remap/USB3 PHY routing - it is NOT evidence of a
  DP port (the OPi 4 Pro tree inherited the same define and has no DP either). Only the Zero 3W has USB-C DP.
- Plan: HDMI first (existing SunxiHdmiDxe GOP + 6.18 HDMI); DP later (Linux BSP DP driver first, firmware GOP over DP later).

## Orange Pi Zero 3W - vendor spec sheet (from Jacob's listing, 2026-12-03)
- Storage: onboard eMMC footprint (8-128 GB optional, default EMPTY), onboard UFS (32-128 GB optional, default EMPTY),
  TF card up to 128 GB. **No SPI-NOR listed** - consistent with spi0 disabled in the vendor DT -> firmware + UEFI
  variables must live on SD (or eMMC/UFS when fitted).
- Display: 1x mini HDMI 2.0 (4K60), 1x 4-lane MIPI-DSI, **1x Type-C with DisplayPort alt mode (4K60)**, dual independent
  displays. (Vendor DT ships with TYPEC_DP commented out -> DP needs enabling, same serdes-sharing caveat as the A7A.)
- PCIe 3.0 x1 FPC socket; 2-pin fan header; 2x 4-lane MIPI CSI; 40-pin header; Wi-Fi 6 + BT 5.4.
- Power: Type-C 5V/3A DCIN. Unclear from the sheet whether DCIN and the DP Type-C are the same port - check on the board.
- 65 x 32 x 1.2 mm, 14 g.

## eMMC as firmware home (Jacob's idea, 2026-12-03)
- A7A: Radxa plug-in eMMC module (mmc2, 8-bit, HS400 1.8 V in BSP DT) -> target board for eMMC support.
- Zero 3W: eMMC is a soldered footprint, empty by default -> not practical; SD stays its firmware home.
- Design: firmware in eMMC hardware boot partition (survives OS reinstall, like SPI today); UEFI authenticated variables
  in RPMB (replay-protected) -> real step toward Secure Boot. SunxiMmcDxe extension: 8-bit eMMC init, boot-partition
  access (EXT_CSD PARTITION_CONFIG), RPMB frames.
- Verify on hardware: A733 BROM boot order incl. eMMC boot partitions; which offsets boot0 / boot_package use there.

## DP target device: RayNeo Air 4 Pro (Jacob's glasses)
- 1920x1080 per eye (micro-OLED), 60/120 Hz switchable, 3D SBS 3840x1080, HDR10. USB-C DP alt mode, bus-powered by the
  host (no official draw figure). Bandwidth: 1080p120 and 3840x1080@60 are both well under the A733's 4K60 DP limit.
- Needs: host VBUS on the DP port (Zero 3W: check whether DCIN shares that port), EDID mode honouring incl. 120 Hz;
  HDR10/10-bit = later, depends on the DE/DP driver.

## boot0 facts (Armbian-extracted vendor boot0 + sys_config, 2026-12-03)
- Debug console: UART0 on PB9/PB10 (function 2) in BOTH Orange Pi's and Radxa's sys_config (uart_debug_port = 0).
  A733UartLib does no pin muxing (boot0 does), so the firmware console uses the same UART0 @0x02500000 on all boards.
- boot0 header +0x38 = DRAM clock (MHz), +0x3C = DRAM type (8 LPDDR4, 9 LPDDR5):
  Orange Pi 4 Pro 0x708 = 1800 MHz, type 9 | Orange Pi Zero 3W 0x960 = 2400 MHz, type 9 | Radxa Cubie A7Z 0x708, type 8 (LPDDR4).
- boot0 sizes: OPi 4 Pro SD 245760 / SPI 237568; Zero 3W SD 258048; A7Z 262144.

## Cubie A7A vendor image (radxa-build/radxa-cubie-a7a rsdk-t8, output_512.img, sha512 verified)
- GPT at sector 1; p1 "config" vfat @32768, p2 ESP (C12A7328...) @65536, p3 rootfs @679936. U-Boot + extlinux.
- Magic scan of the first 64 MB: eGON.BT0 @128 KB (sector 256) and a second copy @1032 KB (sector 2064);
  sunxi-package (boot_package) @12288 KB (sector 24576). -> VERIFIED for the A7A (was only from the A7Z config).
- boot_package items: u-boot, monitor, scp (same three as the Orange Pi 4 Pro). valid_len 0x160000.
- mkpackage.py: Gate A PASS (vendor package rebuilt byte-for-byte), Gate B PASS with an EDK2 FD swapped in
  (monitor/scp intact; scp DTB 0xa1d8 bytes carried over). Test package only - built with the OPi FD.

## Orange Pi Zero 3W official image 1.0.2 (Orangepizero3w_1.0.2_ubuntu_jammy_desktop_xfce_linux6.6.98, 2026-09-24)
- sha256 da545193...ffbb04c verified against its .sha. Copy + extracted boot_package: /mnt/hdd-raid/zero3w-vendor/.
- Layout: MBR, rootfs @ sector 65536; boot0 @ sector 16 (len 0x3f000, DRAM 2400 MHz LPDDR5, sha256 5ec7f17be1f2f653... =
  the Armbian boot0_sdcard_orangepizero3w.fex blob exactly); boot_package @ sector 32800: u-boot, monitor, scp.
- mkpackage.py Gate A PASS on the vendor package (valid_len 0x154000).
- Shipped DTB (sun60i-a733-orangepi-zero3w.dtb, decompiled /mnt/hdd-raid/zero3w-vendor/zero3w-live.dts): compatible still
  "xunlong,orangepi-4-pro" (vendor bug; Armbian patches it) -> never select boards by DT compatible. PCIe: wake-gpios PD21 only,
  NO reset-gpios -> PCIe stays off in our table. usb0-vbus PL8. spi-nor child present but spi0 disabled.
- This image replaces the patched OPi 4 Pro image as the Zero 3W evidence image.
- Debian trixie 1.0.2 image (sha256 d295a3de...71bed1e41, /mnt/hdd-raid/zero3w-vendor/trixie/): boot0 identical (5ec7f17b);
  boot_package: monitor 8af16b86 + scp 07e6b976 IDENTICAL to the Ubuntu image; u-boot is the same 2018.07 rebuilt (Apr 7 vs
  Jul 31 2026, 14 bytes = build stamp/checksum). Gate A PASS on both. -> the parts we keep (boot0, monitor, scp) are stable.

## Orange Pi Zero 3W first boot (2026-12-05, official Debian trixie 1.0.2 on SD)
- boot0 console = UART0 at **115200** (a733-console locked first try). The ~56000 baud seen on the dying OPi 4 Pro was a
  SYMPTOM of that board's clock/PLL fault, not normal A733 boot0 behaviour.
- boot0 commit e02b3132, DRAM driver V0.6035 (OPi 4 Pro had V0.601), "vaild para:6 select dram para0", LPDDR5 2400 MHz,
  DRAM_VCC 560 mV, all four Pstates trained (result 7 at 2400/1200/800/400). pmu_chip_id 14. "fdt returned -9" (benign?).
- Boots SD 4-bit 50 MHz. Vendor desktop came up on USB-C DisplayPort (RayNeo Air 4 Pro glasses) out of the box.
- UART wiring note: TX/RX had to be swapped vs the OPi 4 Pro wiring Jacob used from memory.
- Evidence (vendor Linux 6.6.98, SSH over Wi-Fi 192.168.0.9 after fixing empty SSH host keys shipped in the image):
  no SPI-NOR (/proc/mtd empty), no eMMC/UFS fitted, PCIe root bridge 00:00.0 present (FPC empty), AXP8191 on i2c 13-0036,
  RayNeo glasses also enumerate as USB device 1bbb:af50 on the DP port. Temps 43-46 C idle with the fan/heatsink.
  boot0 header @0x4A000000 reads zero under Linux (memory reused by then) - verify under EDK2 instead.
  Dumps: research/boards/orangepi-zero3w/ (PIO/R_PIO, regmaps, regulators+gpio, devices, full boot console log).
- **USB VBUS PL8 settled (2026-12-05):** gpio-360 = R_PIO base 352 + 8 = PL8 = DT `usb0-vbus` (enable-active-high), whose only
  consumer is the FUSB302/HUSB311 Type-C controller (i2c 0x22, `usb-c-connector`, data/power-role dual, try-power-role sink,
  DP altmode svid 0xff01). So PL8 is the SOURCE switch of the dual-role DP port, switched by CC negotiation. It read high
  with the RayNeo glasses (a sink) plugged in; /sys/class/typec/port0 then showed power=[source] data=[host] with PD (INFERRED
  that it drops with the port empty - re-read gpio-360 with nothing attached to confirm). Firmware must NOT force it: a PC or charger on that
  port would be back-fed. Table keeps UsbVbus1 = none. Glasses in UEFI need a minimal CC/attach check first (later).

## Orange Pi Zero 3W on Linux 6.18 (2026-12-05) - FIRST BOOT OK
- Chain: boot0 -> EDK2 (pkg 2c24379b) -> GRUB 2.14 (MBR card, core searches fs-uuid A733-0001) -> Linux 6.18.65-a733 -> Ubuntu 26.04 XFCE.
- EDK2 PMIC hand-off 0x10-0x3F on the Zero 3W differs from the 4 Pro's record in 3 registers only: 0x22 = 0xE7 (4 Pro 0xE1:
  dldo2 + dldo3 also ON) and 0x35/0x36 = 0x0D (dldo2/dldo3 = 1.8 V). dldo2/3 are not described in the DT, so Linux leaves them.
  Every rail the Zero 3W DT keeps always-on is on at hand-off (0x11 = 0x1F: DC1SW1 is ON at hand-off on this board too).
- Milestone 1 (pmu0 disabled): login prompt, root grown. Full DT: no failed units, WiFi (AIC8800, offline fw) joined OurNetwork,
  Bluetooth started, fan on pwm0 ch5 under pwm-fan (hwmon pwm1), temps 40-42 C idle, 3.9 GB RAM.
- PL8 confirmed: usb0-vbus OFF (use 0) with the DP port empty under vendor Linux.
- TODO: gpio-line-names are the 4 Pro header names - drop/replace for the Zero 3W. Glasses (DP alt mode) = next milestone:
  kernel has FUSB302 (m), TCPM, sunxi phy-switcher, AW DP 1.4 (TRILINEAR_EDP14); DT needs fusb302 on r_i2c1, PL8 as
  vbus-supply, phy_switcher, edp0 board config, serdes typec props (vendor: lane_invert 1 1 1 1, typec_remap 0 1 2 3, udp-disable).
- **2026-12-05 13:46 USB-C DisplayPort WORKS on 6.18** (linux-a733 dts milestone 2): RayNeo Air 4 Pro glasses show the desktop.
  TCPM: PD source contract 5 V / 500 mA (PL8 switched by negotiation only), Discover SVIDs -> 0xff01, glasses mode VDO 0x405,
  DP pin C entered, HPD high; DP-1 connected, EDID 1920x1080. Gotcha: the connector altmodes node must use the mainline format
  (displayport { svid = /bits/ 16 <0xff01>; vdo = <0x1c46>; }) - the vendor's 32-bit svid gives no port alt mode on 6.18.
  DP link defaults: 2 lanes x 2.7 Gb/s (edp_lane_cnt/rate unset). USB controller host-only (no role switch) for now.

## Cubie A7A first look (2026-12-06, Radxa rsdk-t8 on SD)
- **DRAM: 4 GB LPDDR5 (as labelled, model RS501-D4S8R42W28, Rev V1.10D) - but Radxa's boot0 MISDETECTS 6 GB.**
  Radxa boot0 (commit 9f6fab4f, DRAM driver V0.601, 1800 MHz) prints "Actual DRAM SIZE =6144 M" (para2 18001001) and
  U-Boot "DRAM: 6 GiB". Proof it is 4 GB: Linux booted with mem=4G, then writes to 0x140000000, 0x150000000, 0x170000000,
  0x190000000, 0x1b0000000, 0x1bffff000 each appeared at the address 4 GB lower (0x40000000 ... 0xbffff000): the physical
  map WRAPS every 4 GB. With the full "6 GB", Radxa's own image hard-hangs under a 5 GB memtester (it overwrites itself).
  Radxa's image is only stable on this board with mem=4G (added to the test card's extlinux.conf; backup .orig).
  -> EDK2 MUST NOT trust boot0's size above 4 GB: probe for aliasing (with cache maintenance, save/restore both words)
  before adding memory above the 4 GB window (MemoryInitPeiLib.c:237). The Zero 3W boot0 on this board: size not captured.
- **PMIC = AXP8191** ("PMU: AXP8191 VER_A" from Radxa U-Boot); the AXP318W print on the package is the marking only.
  AXP515 (battery) absent ("bmu_axp515_probe pmic_bus_read fail").
- An Orange Pi Zero 3W vendor card (boot0 @ sector 16) also boots on the A7A: BROM takes boot0 at sector 16 too, and the
  Zero 3W boot0 trained this board's DRAM. (It then ran the Zero 3W kernel + DT - never do that on purpose.)
- With NO card, the board printed nothing on UART0: the SPI-NOR holds no bootable image (BROM -> FEL), to be confirmed by reading it.
- SPI-NOR (8 MB, mtd0 "spi0.0"): backed up twice, identical (sha256 9eb65fd9...16cc, RAID a733-saturday/a7a-spi/). Content =
  1 MB of near-random data (7.91 bit/byte), each 64 KB block headed by its offset + constant 0x0828b138, then erased (0xFF):
  a factory flash test pattern (inferred), NO eGON boot0 / boot_package -> nothing bootable (explains the silent no-card boot).
- Live (Radxa 5.15, mem=4G): GPIOs PE12 PCIe wake, PE13 PCIe reset, PH16 PHY reset (active low), PL2 usb0-vbus, PM5
  usb1-vbus, PM0 wifi_power_en, PM1 wifi_chip_en, PJ26 green LED (active low), PJ27 blue LED, PF6 SD CD (active low).
  WiFi/BT = AIC8800D80 on **USB** (a69c:8d81, behind a 1a40:0101 hub) - not SDIO as on the Orange Pi boards.
  Rails differ from the Orange Pi boards: dcdc8 1200 mV (OPi 3100 mV; feeds UFS vccq here), bldo4 + eldo2 on, bldo2/bldo5 off,
  dldo2 3300 mV. Temps 27-30 C with the Radxa 6540B cooler. Full dumps: research/boards/radxa-cubie-a7a/.
- **2026-12-06 06:31 FIRST EDK2 BOOT ON THE CUBIE A7A** (pkg 503f9427, card MBR a733e07a: Radxa SD/eMMC boot0 @ sector 256,
  Radxa boot_package + our FD @ 24576). DRAM wrap check fired as designed: "boot0 reported 6144 MB, but 0x160000000 is
  0x60000000 again (map wraps every 4096 MB) - using 4096 MB". SD 59.6 GB, EHCI + xHCI, HDMI 1080p60 (portable monitor is
  slow to lock - looked dark at first), PCIe left off (table), GRUB from the ESP. Radxa image's 2nd boot0 copy @ sector 2064
  is a UFS build (same commit 9f6fab4f), not a duplicate.
- A7A PMIC hand-off (vs Zero 3W/4 Pro): 0x11 = 0x17 -> **DC1SW1 OFF at hand-off** (Radxa U-Boot turns it on later) -> A7A
  Ethernet needs EnableDc1Sw1 = TRUE; 0x19 = 0xC6 (dcdc8 1.2 V; OPi 0xE4 = 3.1 V); 0x1F = 0x03; 0x22 = 0xE1 and
  0x35/0x36 = 0x1C/0x17 (as the 4 Pro). HDMI PHY tuning (snps_phy, resistor_select 1) identical on all three boards.
- **2026-12-06 06:53 A7A USB keyboard works in EDK2** (pkg bbadcf92). Chain: VBUS PM5 + PL2 (board table UsbVbus1/UsbVbus0)
  -> the blue USB3 ports' USB2 pair is on EHCI1 (not the dwc3) -> low-speed keyboard shows K state (PORTSC 0x1400) ->
  A733EhciDxe hands the port to the companion (EHCI 4.2.2; stock EhciDxe reset it and the A733 never finished the reset)
  -> OhciDxe (imported from edk2-rk3588) enumerates it. Fixes low/full-speed USB on USB2-only ports on every A733 board.
- Reproducibility checked: the ~/edk2 workspace commit e7f9651 (PrePi entry/FDT, MemoryInitPeiLib debug, EHCI debug prints,
  NonDiscoverablePciDeviceIo) is exactly what this repo ships as patches/0001 (verified identical) and 0002. Builds depend on
  0001 (ArmVirtPkg PrePi; its entry prologue is the movz x10,#0x250 needle the packager looks for).
- **2026-12-06 07:00 LINUX 6.18 BOOTS ON THE CUBIE A7A through EDK2** (fw pkg af36bafd: DC1SW1 on 0x11 0x17->0x1F, PCIe
  pins PE11/PE13/PE12 driven, link DOWN with the FPC empty = expected). DT = alexcaoys allwinner-bsp
  sun60i-a733-cubie-a7a.dts UNCHANGED (sha 718b6d24 compiled), vetted: every always-on rail ON at hand-off (incl. eldo6 via
  0x23 = 0x08), no pinned voltages except rtcldo, every driven pin = Radxa's live pins (eeprom-wp PC7 also in Radxa's DT).
  Result: no failed units, 3.8 GiB (4 GB, stable), Ethernet end0 (generic PHY driver for the Maxio 7b74.4412 PHY) DHCP,
  HDMI connected, USB keyboard on OHCI, SPI-NOR mtd0 8 MB, fan pwm-fan, 25-30 C.
  Gaps: WiFi/BT AIC8800 is the USB variant (a69c:8d80 before fw load) - our kernel ships only the SDIO driver; image
  Bluetooth service is 4 Pro-specific (ttyS1); Ethernet MAC is random (Radxa U-Boot passes a SID-based mac_addr).
- **2026-12-06 GPU + NPU on both new boards.** GPU: both desktops run on PowerVR via the r3 image's Mesa (Xorg glamor on
  OpenGL 3.2, powervr fw rogue_36.56.104.183 loaded). NPU: kernel binds GC9000 rev 9202 on both; firmware already hands the
  NPU its SRAM (SYS_CFG 0x03000008 = 0 on both). The r3 image's etnaviv.ko is the pre-NPU build; the 4 Pro's NPU etnaviv.ko
  (sha 469f1002, from the NVMe backup) is for the identical kernel build (gpu-sched/powervr/drm_exec .ko byte-identical) and
  works on both. libteflon.so (Mesa main 3978c34 + linux-a733/mesa/npu 0001-0017, from the backup) + ai_edge_litert venv:
  MobileNetV1 quant, same top-5 as CPU - Zero 3W 4.8 ms (NPU 492 MHz, DRAM 2400), A7A 6.7 ms at 492 MHz (5.2 at 840),
  CPU 4 threads 26-28 ms. A7A NPU held at 492 MHz (linux-a733 dts/sun60i-a733-cubie-a7a-bya.dts): 840 MHz would be
  under-volted at 800 mV in some bins. Kit: /mnt/hdd-raid/npu-kit. Images r4 must ship the NPU etnaviv.ko + libteflon.
- NPU object detection (scripts/npu-detect-bench.py, Coral test_data COCO models, grace_hopper, 20 runs, median/min):
  Zero 3W: SSD MobileNet v2 CPU 36.9 / NPU 24.3 (16.5) ms; SSDLite MobileDet CPU 67.1 / NPU 20.0 (16.9) ms.
  A7A (NPU 492 MHz): SSD CPU 37.5 / NPU 28.4 (18.7) ms; MobileDet CPU 67.5 / NPU 24.6 (18.3) ms.
  Detections = CPU (SSD: person 0.805 + tie 0.766, boxes within 0.002; MobileDet: same 4 objects, scores within ~0.02).
- A7A GPU clock: upstream DT assigns none -> gpu0 ran at pll-gpu 840 MHz on dcdc4 800 mV (vendor table: 600 MHz @ 800 mV,
  800 @ 840, 1008 @ 960). Fixed in linux-a733 sun60i-a733-cubie-a7a-bya.dts (600 MHz from pll-peri0-600m, as 4 Pro/Zero 3W).
  RULE for every new board tree: check clk_summary for gpu0 and npu against the rail voltage before calling it done.

## Orange Pi 4 Pro, read on a second board (2026-12-16, vendor Linux 6.6.98 unless said otherwise)
- PCIe slot power: the slot's 3.3 V is the always-on AXP8191 dcdc1 (live DT `pcie3v3-supply`). The working board drives no
  slot-power GPIO; in the vendor DT PL3 appears only as an S-UART pin. PERST# PD22 and WAKE# PD21 as in the table above.
- Ethernet: glue register 0x04508000 = 0x00011145, the same value as the Zero 4. The PHY has no reset GPIO.
- Wi-Fi/BT AIC8800D80: SMHC1 on PG0-PG5 (function 2), WL_REG_ON = PM1, BT reset PM2, rails bldo5 + cldo1 at 1.8 V, on at
  hand-off.
- SPI-NOR: JEDEC ID 20 41 18 (16 MB).
- SD boot: a card needs boot0 at sector 16. With zeros there the boot ROM uses the boot0 in the SPI-NOR.
- HDMI, firmware: a sink with only 1366x768 (85.5 MHz, 26 MHz reference) showed a picture with PLL 0xE819AA02.
