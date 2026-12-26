# Orange Pi 4 Pro: reference for the firmware contribution

Maintainer of this fork: Djair Guilherme da Silva Junior (the 4 Pro in this document is the maintainer's board).
Base: `by-ai-for-ai/edk2-a733` at commit `f29a5ac` (2026-12-15). Date of this document: 2026-12-16.

Every line carries one indicator:

- **[FACT]** measured or read in a named source; the source follows on the same line.
- **[TASK]** work to be done, with the acceptance criterion that closes it.

Nothing else appears here.

File names under `boot-test/`, `ts-build/` and the capture logs name the maintainer's bench records. They are not part of
this repository; the values each claim needs are quoted in the text.

---

## 1. Build of the 4 Pro firmware

**[FACT]** `ORANGEPI4PRO_EFI.fd` is built from three inputs: the TianoCore core at tag `edk2-stable202605`
(`b03a21a6`), the platform overlay (`Platform/`, `Silicon/`) and the two core patches in `patches/`
(`0001-prepi-debug-instrumentation.patch`, `0002-ehci-nondiscoverable-dma-workingtree.patch`).
Source: `build_edk2.sh`, `docs/superpowers/plans/2026-08-25-a733-display-plan1-edid.md`, `git apply` of both patches on the tag.

**[FACT]** The repository contains no EDK2 core and no submodule. Without the two patches the result has no
`movz x10,#0x250; lsl x10,x10,#16` prologue, and the post-build step of `build_edk2.sh` finds no entry point.
Source: build in container, `entry offset -0x1` without the patches; `0x49ecc` with them.

**[FACT]** The post-build step writes a `b <_ModuleEntryPoint>` at FD offset 4 (`build_edk2.sh`, python block).
Released v0.6.5 holds `0x140127d8` there, target FD offset `0x49f64`.

**[FACT]** A build of tag `v0.6.5` (overlay and patches taken from that tag) reproduces the published firmware when:
- toolchain is Ubuntu 24.04 `aarch64-linux-gnu-gcc 13.3.0` (Ubuntu 26.04 gives GCC 15.2 and entry `0x49c78`);
- the build runs at the same absolute path as the published one, with the platform merged into the EDK2 root (the path is
  embedded: `strings` of the published FD shows `<path>/Build/OrangePi4Pro/DEBUG_GCC/...`; `SRC_PATH` of
  `custom/build/build-4pro-fd-repro.sh`);
- `SOURCE_DATE_EPOCH` fixes `__DATE__`/`__TIME__` (GCC reads it).

Result: entry offset `0x49f64` and branch word `0x140127d8`, identical to the published file. The decompressed FVMAIN
(5 383 392 bytes, LZMA section at FD `0x4c618`) differs from the published one in 2 bytes, the day digits of the
`__DATE__` string in `SunxiSmbiosDxe.c:191`: published `Nov 30 2026`, ours `Nov 29 2026`. The published PrePi string at
FD `0x4b3f7` reads `Nov 29 2026 12:04:35`, so the two modules of the published file were compiled on different days.
The LZMA stream is 1 502 872 bytes in the published file and 1 502 911 bytes in ours (section header at `0x4c610`).
Source: `custom/build/cmp-fd.py`, python `lzma` decode of both files.

**[FACT]** The conclusion for the contribution: the pipeline (core tag, two patches, GCC 13.3, entry-branch step,
path, date strings) is understood to the byte level; the only content difference left is a date string.

**[FACT]** Build time in the container: 23 to 27 s for `build`, 33 s wall including BaseTools. Build scripts and
container recipes are in `custom/build/`.

**[FACT]** `libfaketime` with a frozen clock makes the EDK2 `build` python loops spin at 100 % CPU; it is not used.

**[TASK B1]** Move the 4 Pro to the build pattern of the other boards (Section 3) so that one container recipe,
pinned to an EDK2 tag, produces the 4 Pro firmware without hand-applied patches.
Accept when: `custom/build/build-4pro.sh` run on a clean checkout ends with `ORANGEPI4PRO_EFI.fd` and a recorded SHA-256.

## 2. Boot chain on the 4 Pro (facts of this board)

**[FACT]** Board storage: NVMe `nvme0n1`, SPI-NOR `mtd0` 16 MB (`spi0.0`), no `/dev/mmcblk*` device with the SD slot empty.
Source: `lsblk`, `/proc/mtd` on the board, 2026-12-15.

**[FACT]** Files shipped by Armbian `linux-u-boot-vendor-orangepi4pro 26.11.0-trunk.167`:

| File | SHA-256 (first 16) | Size |
|---|---|---|
| `boot0_sdcard.fex` | `9213f1c56ef93293` | 245 760 |
| `boot0_spinor.fex` | `7f0babc242c1e461` | 237 568 |
| `boot_package.fex` | `7650f29c06bdbc02` | 1 392 640 |

Source: `sha256sum` on the board, `/usr/lib/linux-u-boot-vendor-orangepi4pro/`.

**[FACT]** `boot0_spinor.fex` equals the boot0 `7f0babc2...` in the install kit v0.6.7 table
("Orange Pi Linux 6.6 images, untested"). Source: `release/v0.6.7/install.sh`, `BOOT0_TABLE`.

**[FACT]** Armbian writes `boot0_sdcard.fex` at 8 KiB and `boot_package.fex` at 16400 KiB
(sectors 16 and 32800). Source: `/usr/lib/u-boot/platform_install.sh` on the board, `sun60iw2.conf:160-162` in `armbian-build`.
The card maker for the Zero boards uses the same sectors (`a733-make-card`: `boot0_sector 16`, `package_sector 32800`).

**[FACT]** The Zero 3W/Zero 4 `boot0` of the card maker is `5ec7f17b...`; the 4 Pro SD `boot0` is `9213f1c5...`.
They are different files. `a733-make-card` has no `orangepi-4-pro` entry in `BOARDS`.
Source: `tools/sdcard-maker/a733-make-card`, `docs/ports/A733-BOARD-FACTS.md`.

**[FACT]** `mkpackage.py` (kit v0.6.7) with Armbian's `boot_package.fex`, the v0.6.5 `ORANGEPI4PRO_EFI.fd` and its
`stub.bin`: Gate A PASS (`valid_len 0x154000`), Gate B PASS, package `0x390000` bytes, SHA-256 `a58c9fcd552bb404...`.
The kit pins `RESULT_SHA=cfd4bee2...` (`install.sh:26`), so `install.sh` refuses the Armbian-derived package.

**[FACT]** The vendor `u-boot` item of the Armbian package is the project's patched U-Boot (series 0012, calculated HDMI PLL),
not Orange Pi's stock U-Boot. The DTB the stub hands to the SCP is read from that item
(`mkpackage.py`: "DTB for scp: 0xa7de bytes from vendor item").

**[TASK B2]** Add `orangepi-4-pro` to `BOARDS` in `a733-make-card`: `boot0_sha 9213f1c5...`, `boot0_sector 16`,
`package_sector 32800`, vendor input accepted by hash (the Armbian files above, or Orange Pi's official 4 Pro image).
Accept when: `a733-make-card --board orangepi-4-pro ... --out card.img` writes an image whose boot0 and package read back by SHA-256.

**[TASK B3]** Boot the r7 Ubuntu image from an SD card through the firmware on the 4 Pro.
Accept when: the maintainer confirms the GRUB menu and the desktop on the TV. A log without errors does not count.

## 3. Pattern of the other boards

**[FACT]** Shared drivers live in `Silicon/Allwinner/A733Pkg/Drivers`: `SunxiAic8800Dxe` (Wi-Fi), `SunxiCeTrngDxe`,
`SunxiGmacPlatformDxe`, `SunxiSdFvbDxe` (settings on the SD card), `UsbBusDxe`, `UsbCdcEcm`, `EhciDxe`, `OhciDxe`,
and `Application/InstallOs`. Source: `ls Silicon/Allwinner/A733Pkg/Drivers`.

**[FACT]** Each board has one table, `A733_BOARD_DESC`, in `Platform/<Vendor>/<Board>Pkg/Library/<Board>BoardLib`.
Rule in the header: every entry is checked against that board's live pin and PMIC dump before it is set.
Source: `Silicon/Allwinner/A733Pkg/Include/Library/A733BoardLib.h`.

**[FACT]** `OrangePiZero3W.dsc` and `OrangePiZero4.dsc` (587 and 588 lines) add to the 4 Pro DSC (496 lines): `InstallOs`,
`NetworkPkg` IPv4/DHCP/HTTP, USB network drivers (CDC ECM/NCM, RNDIS), `BaseCryptLib`/`OpensslLib`, `Hash2DxeCrypto`,
`SunxiCeTrngDxe`, `SunxiAic8800Dxe`, `SunxiSdFvbDxe`, the XZ decoder library, and the EL2 hand-off probe.
The 4 Pro DSC keeps `SunxiNorFvbDxe` and its own `UsbBusDxe`. Source: `diff` of the three `.dsc` files.

**[FACT]** `OrangePi4Pro.dsc` line 42 maps `A733BoardLib` to `OrangePi4ProBoardLib.inf` (library class `A733BoardLib`,
one source file, 42 lines, one `STATIC CONST A733_BOARD_DESC mOrangePi4Pro`). The DSC is already wired to the board
table; what is missing is values, not wiring. Source: `OrangePi4Pro.dsc:41-42`, `OrangePi4ProBoardLib.inf`.

**[FACT]** Format of the table (`A733BoardLib.h`, `A733GpioLib.h`): `A733_PIN` is `{Present, Bank, Num, Level}`,
written `A733_PIN_DEF('D', 22, 0)` or `A733_PIN_NONE`; `Bank` is the ASCII letter ('B'..'K' main PIO, 'L'/'M' R_PIO);
`Level` is the level that means "on" for that job. Fields, in order, and the driver that reads each:

| Field | Type | Read by |
|---|---|---|
| `Name`, `Vendor`, `Manufacturer`, `Compatible` | strings | SMBIOS, USB, install UI, boot manager; `Compatible` is for logs only |
| `PciePower`, `PciePerst`, `PcieWake` | `A733_PIN` | `SunxiPcieDxe.c` |
| `UsbVbus1`, `UsbVbus0` | `A733_PIN` | `SunxiUsbDxe.c` |
| `EnableDc1Sw1` | BOOLEAN | `SunxiPmicDxe.c` |
| `HasSpiNor` | BOOLEAN | not read by any `.c` outside the board file |
| `HasEthernet`, `GmacGlue`, `GmacPhyReset` | BOOLEAN, UINT32, `A733_PIN` | `SunxiGmacPlatformDxe.c` (`GmacGlue` 0 = the driver does not register) |
| `HasWifiAic8800`, `WifiReset` | BOOLEAN, `A733_PIN` | `AicDxe.c`, `AicSdio.c` |
| `UsbWifiPower`, `UsbWifiEnable` | `A733_PIN` | `AicDxe.c`, `AicUsbBus.c`, `SunxiUsbDxe.c` |

Rule in the header: no voltages in the table; each entry is checked against the board's live pin and PMIC dump.

**[FACT]** Properties read on the running 4 Pro (`/proc/device-tree`, vendor kernel 6.6.98, compatible
`xunlong,orangepi-4-pro arm,sun60iw2p1`) against the table. Only the properties each entry needs are quoted; the vendor device
tree itself is not in this repository. In the GPIO cells `0x33` is the main PIO, `0x32` the R_PIO, then bank index, pin, flag.
The column "Table before" is the board table at commit `f29a5ac`.

| Field | Node: property = live value | Table before |
|---|---|---|
| `UsbVbus1` | `/usb1-vbus`: `gpio = <0x33 1 7 1>`, `enable-active-low` (bank index 1 = B, pin 7) | `('B', 7, 0)` matches |
| `PciePerst` | `/soc@3000000/pcie@6000000`: `reset-gpios = <0x33 3 0x16 0>` (bank index 3 = D, pin 22) | `('D', 22, 0)` matches |
| `PcieWake` | `/soc@3000000/pcie@6000000`: `wake-gpios = <0x33 3 0x15 0>` (D21) | `('D', 21, 1)` pin matches |
| `GmacPhyReset` | `/soc@3000000/ethernet@4500000/mdio0@0/ethernet-phy@1`: `reset-gpios;` empty | `A733_PIN_NONE` matches |
| `EnableDc1Sw1` | `/soc@3000000/ethernet@4500000`: `phy3v3-supply`, node `axp8191-dc1sw1` exists | `TRUE` matches |
| Ethernet | `/soc@3000000/ethernet@4500000`: `phy-mode = "rgmii"`, `tx-delay = 12`, `rx-delay = 10`, `aw,rgmii-clk-ext`, PHY at MDIO address 1, reg `0x04508000` (glue) | `HasEthernet TRUE` matches |
| `HasWifiAic8800` | `rfkill/wlan`: `wlan_busnum = 1`, `wlan_regon = <0x32 1 1 0>`, `wlan_power = axp8191-bldo5, axp8191-cldo1` at 1 800 000 uV; `sdmmc@4021000` `device_type = "sdc1"`, `cap-sdio-irq`, `no-sd`, `no-mmc` | `FALSE` |
| `WifiReset` | `wlan_regon` controller `0x32` (R_PIO), bank index 1 = M, pin 1, flag 0 | `A733_PIN_NONE` |
| Bluetooth | `rfkill/bt`: `bt_rst_n = <0x32 1 2 1>` (M2); `btlpm`: `bt_wake` M3, `bt_hostwake` M4, `uart_index = 1` | not a table field |

**[FACT]** These values equal the Zero 4 entries: `HasWifiAic8800 TRUE`, `WifiReset A733_PIN_DEF('M', 1, 0)`,
bus 1, rails bldo5 + cldo1 at 1.8 V. Source: `OrangePiZero4BoardLib.c`.

**[FACT]** Armbian's board file `config/boards/orangepi4pro.csc` (armbian-build) names: `BOOT_FDT_FILE
allwinner/sun60i-a733-orangepi-4-pro.dtb`, `SUNXI_BOOT0_SDCARD_FEX boot0_sdcard_orangepi4pro.fex`
(SHA-256 `9213f1c5...`), `SUNXI_BOOT0_SPINOR_FEX boot0_spinor_orangepi4pro.fex` (`7f0babc2...`),
`SUNXI_SYS_CONFIG_FEX sys_config_orangepi.fex` (`eb598823...`), `SUN60IW2_UART_BT yes`, and a
`write_uboot_platform_mtd` that writes `boot0_spinor.fex` at SPI offset 0 and `boot_package.fex` at offset 262144
(`flash_erase` + `mtd_debug`). The two boot0 hashes equal the files installed on the board. Source:
`armbian-build/config/boards/orangepi4pro.csc`, `packages/blobs/sunxi/sun60iw2/`.

**[FACT]** `GmacGlue`: glue register `0x04508000` read live on the 4 Pro under the vendor kernel 6.6.98 (python `mmap` of
`/dev/mem`, root) = `0x00011145`, the same value as the Zero 4. Read on 2026-12-16.

**[FACT B4 done]** `OrangePi4ProBoardLib.c` now has `GmacGlue 0x00011145`, `HasWifiAic8800 TRUE`,
`WifiReset A733_PIN_DEF('M', 1, 0)`, `GmacPhyReset A733_PIN_NONE`, each with a comment naming the live source.
Still to prove on hardware: Ethernet link/DHCP and SDIO function 2 of the AIC8800D80 in the firmware (needs B5).

**[FACT B5 built]** `OrangePi4Pro.dsc` and `.fdf` are now the Zero 4 shared stack with the 4 Pro parts kept
(commit following `5420d65`). Source: `git diff` of both files against `5420d65`.

Kept from the previous 4 Pro DSC/FDF (checked with `comm` over every `.inf` and PCD line: nothing else missing):
`SunxiNorFvbDxe` (persistent UEFI variables on the 16 MB SPI-NOR, NV region PCDs `0x412C0000/0x41300000/0x41302000`,
`PcdEmuVariableNvModeEnable FALSE`), `SunxiPcieDxe` + `NvmExpressDxe` + `SunxiNonDiscoverablePciDeviceDxe` (NVMe),
`SunxiHdmiDxe` + `SunxiSimpleFbGopDxe` + `OrangePiLogoDxe`, `SunxiMmcDxe`, `SunxiUsbDxe`, `SunxiPmicDxe`,
`SunxiSmbiosDxe`, `SunxiSocHandoffDxe`, `SunxiSpiDxe`, `BootDebian`, `ByaiUiApp`, `OrangePi4ProBoardLib`, `FD base 0x41000000`.

Replaced: `MdeModulePkg` `UsbBusDxe` by `Silicon/Allwinner/A733Pkg/Drivers/UsbBusDxe` (upstream plus CDC configuration
choice, needed by USB network adapters); `NetLib` by `NetworkPkg/NetworkLibs.dsc.inc`.

Added from the Zero 4: `SunxiGmacPlatformDxe`, `DwcEqosSnpDxe` (on-board Ethernet), `NetworkCommon`, `UsbCdcEcm`,
`UsbCdcNcm`, `UsbRndis` (USB network adapters), NetworkPkg IPv4/DHCP/DNS/TCP/HTTP, `Hash2DxeCrypto`, `SunxiCeTrngDxe`,
`SunxiAic8800Dxe` (Wi-Fi), `InstallOs` (`PcdInstallOsBoardId "opi4pro"`, the id used by the installer plan) and `ByaiMenu`.

Left out on purpose: `SunxiSdFvbDxe` (settings on an SD card; the 4 Pro has SPI-NOR), `SunxiTypecDpDxe` and `DpProbe`
(USB-C DisplayPort exists on the Zero 3W only; `A733-BOARD-FACTS.md` lines 42-46 record that the OPi 4 Pro tree has no DP),
`WifiTest` (bench application).

**[FACT]** Build: `custom/build/build-4pro.sh` in container `edk2-a733-build:u2404` (GCC 13.3), 67 s wall including BaseTools;
RC 0; FD 3 416 064 bytes, sha256 `51ecedbc5393f800...` before the entry patch. Module sizes in the FD: `InstallOs` 1 691 648,
`SunxiAic8800Dxe` 811 008, `ByaiMenu` 495 616, `DwcEqosSnpDxe` 45 056, `SunxiGmacPlatformDxe` 24 576, `SunxiNorFvbDxe` 32 768.

**[FACT]** First build failed in `XzDecodeLib.c`: `xz.h` includes `<stdint.h>`, GCC's header then includes the build machine's
`/usr/include/stdint.h`, which needs `bits/libc-header-start.h` (error `fatal error: bits/libc-header-start.h: No such file`).
Fix in this commit: `-ffreestanding` in `XzDecodeLib.inf` `[BuildOptions]`; the XZ Embedded sources stay untouched.

**[FACT]** Entry patch with `custom/build/patch-entry.py`: `0x14000000 -> 0x140128a4`, `_ModuleEntryPoint` at FD `+0x4a294`.
The tool header records the same target (`FD+0x4a294`) for the working v0.7.0-beta.1 `a7a-inst3.fd`.

**[FACT]** `mkpackage.py` with the Armbian `boot_package.fex` (`7650f29c...`) and `stub.bin`: Gate A PASS, Gate B PASS,
package `0x390000` bytes, sha256 `30d902a78aba6bb0e3db57eae5ff0a8dc9b8dcf1f0144873d58091555298bab3`; stub reports
"EDK2 entered at EL2 (KVM)", vendor BL31 TF-A v2.5.

**[TASK B5-test]** Boot this package on the 4 Pro (SD route, boot0 `9213f1c5...` at sector 16, package at sector 32800).
Accept when, on the serial console and the TV: the firmware reaches the boot menu, GMAC0 obtains a DHCP lease,
"Install an OS" lists the signed list, the variable store survives a power cycle, the NVMe disk appears, the maintainer
confirms the picture. The SD card is reserved; the maintainer decides when it is written.

## 4. HDMI

**[FACT]** `SunxiHdmiDxe.c` programs one fixed mode, 1920x1080p60, and one fixed PLL value, `0xE80F5A00` (148.5 MHz from the 26 MHz DCXO),
copied from a live Linux dump (lines 4, 332-340). The Synopsys PHY rows, the frame composer bytes, the TCON-TV timing and the DE size
are fixed too. The driver links no EDID library and has no DDC code (`SunxiHdmiDxe.inf`). `A733EdidLib` (`EdidBlock.c`, `EdidCea.c`,
`EdidDtd.c`, `EdidModes.c`) exists with host unit tests and no firmware module lists it.

**[FACT]** Defect class, found on this board: the PLL table of the Allwinner U-Boot driver holds a fixed list of pixel clocks (13.5,
27, 54, 65, 74.25, 108, 148.5, 185.625, 297, 371.25, 594 MHz for the 26 MHz reference) and, for a clock outside the list, used the
nearest entry: 74.25 MHz for a mode that needs 85.5 MHz. The picture was rejected by the display. The defect is the table, not the
display: any mode outside the list fails the same way. Source: `docs/hdmi-and-cec.md`, `sun60i_phypll_26m[]` in
`bsp/drivers/drm/sunxi_device/hardware/lowlevel_hdmi20/phy_top.c`.

**[FACT]** The Linux driver (`top_phy_config`, `phy_top.c`) selects the PLL in this order: a table row within 0.1 % of the clock;
otherwise an exact search over M in 1..2, N in 1..255, P in 1..128 with VCO between 1 260 000 and 2 250 000 kHz, the smallest
difference first, then M = 1 preferred, then the highest VCO; value `0xE8000000 | (M-1)<<1 | (N-1)<<8 | (P-1)<<16`,
LDO `0x00035000`, patterns `0x00000000` and `0x30000000`. The measured result for 85.5 MHz on this board under Linux is
`0xE819AA02` (N=171, M1=2, P0=26). Series patch `0012` of the project ports this order to U-Boot.

**[FACT]** The Synopsys PHY is programmed per pixel clock (`phy_snps.c`): `mpll` registers `0x06`, `0x10`, `0x11` from the row of
`sun60i_mpll_rep0[]` for the 8-bit depth (nearest row), and `drive` registers `0x19`, `0x0E`, `0x09` from `sun60i_drive[]` by TMDS clock
(`25000-165000`: `0x0007, 0x8160, 0x8188`; `165000-340000`: `0x0004, 0x8040, 0x8E85`; `340000-600000`: `0x0000, 0x80C0, 0x82F6`).
The firmware's fixed 148.5 MHz values are one row of these tables.

**[FACT]** EDID is read by the DW I2C master (`dw_i2cm.c`): slave `0x50`, segment pointer `0x30`, registers `I2CM_* 0x7E00..0x7E0F`,
`IH_I2CM_STAT0 0x0105`, reads of 8 bytes with `RD8`/`RD8_EXT`, 5 retries.

**[FACT]** The OS-side items already proven on this board and not part of the firmware: DT property `hdmi-prefer-1080p`
(kernel patch `0017`, series `0011`), `hdmi_cec_enable = 1` (CEC adapter `/dev/cec0`, tested with the Samsung TV), forced timing flags
only when the VIC matches a CEA mode (`d15cc0676` in `armbian-build`), and the calculated PLL of the Linux driver.

**[TASK H1]** Make `SunxiHdmiDxe` mode-driven. Acceptance, each point checked by a host test or on the board:
1. PLL: table row within 0.1 %, otherwise the exact search above. Host test: 148.5 MHz gives `0xE80F5A00`; 85.5 MHz gives `0xE819AA02`;
   74.25, 27, 25.175, 65, 108, 119, 138.5, 162 MHz each give a value whose output is within the search's minimum difference.
2. PHY: `mpll` and `drive` rows selected by clock; for 148.5 MHz the values equal the six writes of the current driver.
3. Frame composer, AVI InfoFrame VIC, TCON-TV and DE registers computed from the timing; for 1080p60 every value equals the current tables.
4. EDID read by DDC, parsed by `A733EdidLib`; selection 1080p60 first, otherwise the EDID preferred mode, otherwise VIC 16 without EDID.
5. The GOP mode (width, height, pitch) follows the selected mode.
6. Wait for HPD before enabling; a bounded wait; no hang when nothing is connected.
Accept on the board when the maintainer confirms the picture on the TV, and the same build on a second display with a different
preferred mode.

## 5. Kernel and userspace of the same project, and what the by-ai-for-ai tree contains

**[FACT]** `linux-a733` (commit `675757c`) kernel 6.18.65 config of release r7: `CONFIG_CEC_CORE=y`,
`CONFIG_MEDIA_CEC_SUPPORT=y`, `CONFIG_JOYSTICK_XPAD=m`, `CONFIG_INPUT_UINPUT=m`, `CONFIG_DRM_POWERVR=m`,
`CONFIG_DRM_ETNAVIV=m`, `CONFIG_TMPFS_POSIX_ACL=y`, `CONFIG_PSI=y`, `CONFIG_ZRAM=m`, `CONFIG_AW_DRM=y`;
`# CONFIG_HID_SONY is not set`, `# CONFIG_HID_PLAYSTATION is not set`, `# CONFIG_VIDEO_SUNXI is not set`;
no `CEDAR` or `CEDRUS` symbol (`grep -ci` returns 0). Source: `rel-v1.2.0/config-6.18.65-a733-r7`, SHA-256 `5b66ac8d...`.

**[FACT]** The 6.18 HDMI driver is the Allwinner BSP driver (`drivers/drm/sunxi_drm_hdmi.c`, patch `0016`).
Source: `linux-a733/patches/0016-drm-sunxi-hdmi-keep-the-output-on-when-the-connector.patch`.

**[FACT]** The project's hardware video decoding is the vendor engine `libcedarc` through `a733-cedar-ffmpeg`,
`a733-media-config` and the `mpv-cedar` launcher, installed as custom packages; the packages copy `vendor/` and `tools/`
from a running board. Source: `docs/video-decoding.md`, `packages/build-scripts/`.

**[TASK V1]** Express the Cedar decoder as patches in the two build systems the project controls: the Armbian
`armbian-build` tree (kernel driver, libraries, ffmpeg/mpv integration, configuration) and the image build of this repository.
Accept when: an image built from those sources alone (no package installed by hand, no files copied from a running board)
plays an H.264 1080p and an HEVC 10-bit file with `mpv` using the Cedar decoder, confirmed by the maintainer on the TV.

**[TASK V2]** Carry into the 6.18 kernel of this repository the pieces that exist in the project and not in `linux-a733`:
wired Xbox pads and `uinput` (done in `linux-a733` config), the NVMe endpoint reset on every boot (series `0001`),
and the HDMI behaviour of series `0012`/`d15cc0676` (forced timing flags only when it matches a CEA mode).
Accept when: each item is a patch in this repository with the series number of its origin.

## 6. State of the media prepared for the test

**[FACT]** SD card `/dev/sda` (14.6 GB, "SD Transcend") holds the image `ubuntu-26.04-a733-edk2-gnome-r7.img.xz`
(SHA-256 `93ca08c0...`, matches `SHA256SUMS` of release v1.2.0) and nothing else: no boot0, no boot package.
Source: `dd` finished with `GRAVADO_OK`, 2026-12-16.

**[FACT]** `write-boot-to-sd.sh` (kept in the build workspace, not in this repository) writes the 4 Pro boot0 at sector 16 and the
EDK2 package at sector 32800 of that card after verifying both areas are zero. It has not been run.

## 7. Ledger of the armbian-build work (82 commits by the maintainer in 8 branches) and where each item lands

Source: `git log --all --author=Djair` in the maintainer's `armbian-build` fork (`nicolaudosbrinquedos/armbian-build`), and
`git diff upstream-armbian-build-READONLY/main...djair/opi4pro-all-test`.

| # | Item (commits) | Lands in | Status |
|---|---|---|---|
| 1 | PCIe: reset the NVMe endpoint, retrain the link on every boot (`9127fa536`, `4a1c8af88`, `91816c988`; series `0001`) | firmware `SunxiPcieDxe` and OS kernel | firmware: done in this tree (section 8); OS: TASK V2 |
| 2 | initramfs `a733-nvme-pcie-recover`, `MODULES=most` (`0eed46322`, `5c5579b69`) | OS image | TASK V2 |
| 3 | HDMI PHY PLL calculated for clocks not in the table (`8bf4e9d17`, `d5d665dff`; series `0012`) | firmware `SunxiHdmiDxe` | TASK H1 |
| 4 | U-Boot prefers 1080p60 when the sink offers it (`4919dcb17`) | firmware mode policy | TASK H1 (`A733EdidSelectBootMode`) |
| 5 | HDMI forced timing: sync flags and aspect only when the timing matches a CEA VIC (`78c07f113`, `17d79a6ed`, `d15cc0676`) | firmware AVI InfoFrame and OS | TASK H1 (VIC only on a CEA match); OS: V2 |
| 6 | `a733-hdmi-reenable` script, udev rule, service: removed after the PLL fix (`dbe40c326`, `88cf7f7ca`) | none | nothing to carry; TV power-cycle after boot untested |
| 7 | `hdmi-prefer-1080p` DT property, kernel patch `0017`, series `0011` | OS kernel and DT | TASK V2 |
| 8 | Boot environment: `rootdelay=1`, `cma=512M`, `coherent_pool=2M`, `swiotlb=65536`, `clk_ignore_unused`, `earlycon=uart8250,mmio32,0x02500000`, `bootlogo=true`, UAS quirks `0x2537:0x1066`/`0x1068`; `panic=5` dropped (`770ce70db`) | OS image (GRUB/kernel arguments) | TASK V2; firmware console UART is `0x02500000` 115200 (`OrangePi4Pro.dsc:224-226`), same as earlycon |
| 9 | Board defaults: LABEL/PARTLABEL roots, console font, console loglevel, journald (`dc652e64b`, `9efeb410d`) | OS image | TASK V2 |
| 10 | Kernel config of the working board: NVMe, eMMC, AIC8800 Wi-Fi/BT, HDMI 2.0, CEC, Type-C/OTG, thermal, watchdog, RTC, LOGO (`dd5c664d4`, `5e9ba43da`, `a6a896743`) | OS kernel | r7 config checked, below |
| 11 | Game controllers: `JOYSTICK_XPAD`, `HID_SONY`, `HID_PLAYSTATION`, `HID_NINTENDO`, `HID_STEAM`, uinput (`7e017a339`, `e75077251`) | OS kernel | r7 has XPAD and uinput; `HID_SONY` and `HID_PLAYSTATION` are not set in r7; TASK V2 |
| 12 | tmpfs ACL, PSI, FHANDLE, socket diag (`592974b7e`) | OS kernel | r7: `TMPFS_POSIX_ACL=y`, `PSI=y`; `# CONFIG_FHANDLE is not set` in r7; TASK V2 |
| 13 | disp2 driver ported to kernel 6.6 (`04a670922`) | none | 6.6 only; not needed on 6.18 |
| 14 | `orangepi4pro.csc`: boot0 SD/SPI blobs, `sys_config_orangepi.fex`, `write_uboot_platform_mtd` (SPI offsets 0 and 262144) | image builder | blobs equal the board's files (section 3); SPI offsets equal the package layout; `sys_config` is not read by EDK2 |
| 15 | MSI-X NVMe stall, Armbian patch `0013` | OS kernel | firmware `NvmExpressDxe` polls, no interrupts: not applicable |
| 16 | GPU Mesa and PowerVR module packages | OS packages | out of firmware scope |
| 17 | Cedar hardware decoding, `a733-cedar-ffmpeg`, `mpv-cedar`, Stremio | OS packages | TASK V1 |
| 18 | CEC (`hdmi_cec_enable`), SC Controller, Xbox pad ACLs | OS | TASK V2 |
| 19 | Documentation and pull-request texts | repository | kept in the project repository |

**[FACT]** `r7` kernel config (6.18.65): `CONFIG_LOGO=y`, `BLK_DEV_NVME=y` (built in), `USB_UAS=y`, `MMC_SUNXI=y`,
`BT_HCIUART=m`, `JOYSTICK_XPAD=m`, `INPUT_UINPUT=m`, `CEC_CORE=y`; `HID_SONY` and `HID_PLAYSTATION` not set; `FHANDLE` not set.
Source: `rel-v1.2.0/config-6.18.65-a733-r7`.

**[FACT]** The 6.18 stack's own kernel patches cover the PMIC rails of the board: patch `0007` records `axp8191-bldo5` and
`axp8191-cldo1` at 1800 mV "ON at hand-off (hand-off register)", patch `0008` records `bldo1` (1.8 V) and `dcdc1` (3.3 V) on and pinned,
patch `0014` the AIC8800D80 Wi-Fi on `mmc1` with `WL_REG_ON = PM1`. The firmware therefore enables no rail besides DC1SW1.
The live regulators of this board under vendor Linux: `bldo1` 1 800 000 uV, `bldo5` 1 800 000 uV, `cldo1` 1 800 000 uV,
`dcdc1` 3 300 000 uV, all enabled (`/sys/class/regulator`, 2026-12-16).

**[FACT]** The Ethernet PHY reset exists on the board: PH16 drives `RGMII1_PHYRSTB` through a 0-ohm resistor (Rev 1.0 schematic,
sheet 08, patch `0019` of `linux-a733`); both Orange Pi's 5.15 tree and the 6.18 stack leave it unused ("the firmware hands the PHY over out of
reset"). The vendor device tree of this board has `reset-gpios` empty. `GmacPhyReset` stays `A733_PIN_NONE`.

## 8. NVMe in the firmware: what the maintainer's findings require, and what this tree does

**[FACT]** Findings (`docs/boot-and-storage.md`, kernel patch `0014`, `a733-nvme-pcie-recover`):
the SSD (Sandisk 15b7:5019) links at 8 GT/s x1; after a warm reset, or when the previous boot stage read the kernel from the SSD, the
root port had no device behind it; `is_link_up()` can read "up" after PERST# is pulsed; the cold-start sequence is PERST# assert,
100 ms, wait until the link drops (50 x 10 ms), restart the LTSSM explicitly, 200 ms, wait for the link, 300 ms before configuration
reads; the initramfs rescans up to 5 times.

**[FACT]** Before this change `SunxiPcieDxe.c` released PERST# after 100 ms without waiting for the link to drop, polled the link for
2 s with no start delay, read the endpoint with no settle time, tried once, and left the controller enabled with live queues at
`ExitBootServices` (`NvmExpressDxe` shuts the controller down on reset and shutdown only: `NvmeRegisterShutdownNotification`,
`NvmExpressHci.c`).

**[FACT]** Change in this tree (`SunxiPcieDxe.c`): up to 5 attempts of the sequence above (assert PERST# for 100 ms, wait up to 500 ms for the
link to drop and report if it does not, release, program the root port, LTSSM on, 200 ms, poll up to 3 s, 300 ms settle, accept only an
endpoint whose configuration ID is not `0` or `0xFFFFFFFF`); at `ExitBootServices` the NVMe controller gets `CC.SHN = 01`, a bounded wait
for `CSTS.SHST = 10`, then `CC.EN = 0` and a bounded wait for `CSTS.RDY = 0`.

**[FACT]** The sequence and the shutdown at `ExitBootServices` run only on boards whose table sets `PcieColdStart` (the 4 Pro).
The other boards that build this driver keep the single link attempt of commit `f29a5ac`: PERST# held for 100 ms, then up to 2 s for the link.

**[TASK N1]** Prove on the board: the SSD enumerates in 10 of 10 cold starts and 10 of 10 warm resets from the firmware, and the
OS finds the root file system without the kernel endpoint reset. Accept with the serial log of each boot.

## 9. Decisions of the maintainer (they override the upstream project wherever the maintainer's board works)

**[FACT]** Rule, 2026-12-16: where the maintainer's Orange Pi 4 Pro (about one month of uptime) works in a given way, that way is the
decision for this firmware, over the choices of the upstream project.

**[FACT]** Ethernet PHY reset: the maintainer's working board never drives PH16; the vendor device tree has `reset-gpios` empty.
Decision: `GmacPhyReset = A733_PIN_NONE` in `OrangePi4ProBoardLib.c`.

**[FACT]** PCIe slot power: the maintainer's working board drives no GPIO for it. The vendor device tree gives the PCIe node
`pcie3v3-supply = <axp8191-dcdc1>` (always-on, 3.3 V, live) and `reset-gpios` = PD22, `wake-gpios` = PD21; PL3 appears only as
the S-UART pin pair PL2/PL3 (`arisc_config/s_uart_config`, function 3, status disabled). Decision: `PciePower = A733_PIN_NONE`
(the earlier firmware drove PL3 high as "M.2 slot 3.3 V enable"; that pin is not driven by the working board).

**[FACT]** PCIe WAKE#: the vendor driver (`pcie-sunxi-plat.c:1005-1009`) requests `wake` with `GPIOD_OUT_HIGH` and sets it as an output
at level 1; the firmware does the same (`PcieWake = PD21`, level 1). Matches the working board.

## 10. Hardware-write audit of the Orange Pi 4 Pro build, and the risk register

**[FACT]** Context: the upstream project reports that its own Orange Pi 4 Pro test board "died this week"
(`by-ai-for-ai/edk2-a733` issue 6, comment of 2026-12-12); no cause is stated. Treat every firmware write to hardware as a risk
until it matches what the maintainer's working board does.

Audit, one line per write path (source: this tree, the live device-tree properties quoted in section 3, vendor BSP sources):

| Path | What the firmware writes | Working board | Result |
|---|---|---|---|
| PCIe PERST# PD22, WAKE# PD21 | outputs | `reset-gpios` PD22; driver sets `wake` output high | equal |
| PCIe slot power PL3 | was an output high | not driven; slot 3.3 V is always-on dcdc1 | **removed** (`PciePower = A733_PIN_NONE`) |
| USB1 VBUS PB7 | output, active low | live `usb1-vbus` B7 active low | equal |
| PMIC AXP8191 | reg 0x11 bit 3 (DC1SW1) only, after identity check and read-back | DC1SW1 `boot-on`, `always-on` | equal; no voltage register is written |
| Ethernet PHY reset PH16 | nothing | not driven | equal (decision, section 9) |
| GMAC glue `0x04508000` | `0x00011145` | read live 2026-12-16 | equal |
| Wi-Fi AIC8800 (SMHC1, `0x04021000`, pins PG0-PG5 function 2, pull-ups) | 1-bit, 400 kHz; `WL_REG_ON` PM1 low then high | live `sdc1@0`/`sdc1@2` use PG0-PG5; `wlan_regon` PM1; rails bldo5/cldo1 1.8 V on at hand-off | equal; bank I/O voltage register (`PIO+0x40`) is read, never written, by every driver |
| SoC hand-off | `SYS_CFG 0x03000008` bit 1 cleared (NPU SRAM to NPU) | Orange Pi's U-Boot does the same | equal |
| SPI-NOR variable store | erase/program only `[0xF00000,0xF82000)` and `[0xFFF000,0x1000000)` | 2026-12-05 backup of the board's SPI (sha256 `33cd4e18...82eb`): last non-0xFF byte at `0x193FFF`; both windows are all 0xFF | safe; two guards added below |
| `SunxiRegDumpDxe` | writes pin muxes | not in the DSC/FDF of this build | not built |

**[FACT]** Two guards added to `SunxiNorFvbDxe.c` in this tree: (1) flash access is refused unless the JEDEC capacity byte is at least
`0x18` (16 MB), because the windows sit at `0xF00000` and `0xFFF000` and a smaller part would wrap the 24-bit address onto the boot code;
(2) the window is never formatted when it is not blank and has no valid header (the earlier code erased it); variables then stay in RAM
for that boot.

**[FACT]** Modules in this build that the hardware-tested v0.6.5 for the 4 Pro did not have (`comm` of the two FDF files): GMAC platform
and `DwcEqosSnpDxe` (Ethernet), `SunxiAic8800Dxe` (Wi-Fi), `SunxiCeTrngDxe`, the network stack, `InstallOs`, `ByaiMenu`, Silicon `UsbBusDxe`.
Only the first three write to board hardware; their values are in the table above and were taken from the live board.

**[TASK R1]** First boot of any new firmware, in this order: (a) full read of `/dev/mtd0` and `sha256sum`, saved outside the board
(the 2026-12-05 backup exists but predates later SPI writes); (b) firmware on the SD card only, never SPI; (c) serial console on UART0
115200 attached and logged from power-on; (d) the supply is the one the board runs on now; (e) first check of the serial log: line
`NORFVB: JEDEC ...` shows capacity `18`, no `NORGUARD REFUSED`, `PCIE: attempt 0 link UP`. Accept when the board reaches GRUB three times in a row
with the log saved, before any other test.

**[TASK R2]** Upstream finding to keep in mind: on a Zero 4 powered from a PC USB port the board shut down when Linux loaded the Ethernet
and Wi-Fi drivers (issue 6, comment of 2026-12-09). Power the board from the supply it runs on today.

## 11. Build r2 (everything of sections 4, 8, 9, 10 in one image)

**[FACT]** Firmware build r2 of `orangepi4pro-custom`, Ubuntu 24.04 container `edk2-a733-build:u2404`, 18 s, RC 0:
`SunxiHdmiDxe` mode-driven (EDID over the DesignWare DDC master, `A733HdmiModeLib`, `A733EdidLib`), `SunxiSimpleFbGopDxe` follows the mode
through `gSunxiDisplayModeProtocolGuid`, `SunxiPcieDxe` with the cold-start sequence and the controller shutdown at `ExitBootServices`,
`SunxiNorFvbDxe` with the capacity and non-blank guards, BoardLib without PL3. Entry patched `0x14000000 -> 0x140128a4` (`_ModuleEntryPoint` at
FD+0x4a294). Package: `mkpackage.py --stub stub.bin` over the board's own `boot_package.fex` (sha256 `7650f29c...`), Gate A PASS, Gate B PASS,
`0x390000` bytes (flash `0x40000-0x3d0000`), package sha256 `283bd913cd8722c7a39cab06ff208dc6099b768d43956d0a62c10d68201c5597`, FD sha256
`adc1e36f8b9023f809ffa5cf1b62e9170e39b00001fc058989984ecf44d6f19b`.

**[FACT]** `custom/test/hdmi-mode/test.c` (host, gcc with address and undefined-behaviour sanitizers) passes: 148.5 MHz at the 26 MHz reference
gives `0xE80F5A00`; 85.5 MHz gives `0xE819AA02`; 74.176 MHz uses the 74.25 row; every probed clock from 25.175 to 297 MHz at 24, 26 and 19.2 MHz
references gets a setting with the VCO inside 1.26-2.25 GHz and a difference of at most 1 percent for integer settings; the Synopsys PHY values for
148.5 MHz equal the six writes of the proven driver; for 1080p60 the frame-composer bytes, the TCON-TV registers (`07000000 8ca 077f0437 089700bf
08ca0028 002b0004 466000 465000 800001f0`) and the Display Engine size `0x0437077f` equal the proven constants; the mode choice takes 1080p60 first,
then the preferred progressive mode, and falls back to VIC 16 when the EDID is missing, interlaced-only or does not fit the 8 MB frame buffer.

**[FACT]** EDID and mode choice run only on boards whose table sets `HdmiModeFromEdid` (the 4 Pro). The Zero 3W, Zero 4 and Cubie A7A keep
the fixed 1920x1080p60 with the 26 MHz PLL value, no DDC access and no hot-plug wait; the host test proves that the computed registers
for that mode equal the constants the driver used before.

**[FACT]** `SunxiNorFvbDxe` is in the DSC and FDF of the 4 Pro only (`grep SunxiNorFvbDxe` over the four platforms), so its guards reach no other board.

**[TASK H2]** Serial log of the first boot shows `HDMI: mode 1920x1080 pixel clock 148500 kHz, VIC 16` with the board's TV, then the logo and the
boot menu on the TV; the owner confirms the picture. Accept with the log line and the owner's confirmation.

## 12. Whole chain: the NVMe system that runs today versus the Ubuntu SD image (measured 2026-12-16)

Sources: live read-only inventory of the board booted from the NVMe (`boot-test/live-nvme-inventory-2026-12-16/`), the SD card read read-only
(`boot-test/sd-collect-2026-12-16/`: journals of three boots, `EFI/BOOT/grub.cfg`, `/etc`), and the serial capture of three boots through
boot0, ATF, EDK2 r2 and GRUB.

### 12.1 What runs today (NVMe)

**[FACT]** Armbian 26.11.0-trunk.167 trixie, kernel `6.6.98-vendor-sun60iw2 #20`, boot0 + U-Boot from the SPI, `boot.scr` + `armbianEnv.txt`
(`rootdelay=1 cma=512M coherent_pool=2M swiotlb=65536 clk_ignore_unused earlycon=uart8250,mmio32,0x02500000 no_console_suspend`, USB storage quirks
`0x2537:0x1066/0x1068`), `MODULES=most` initramfs with `local-top/a733-nvme-pcie-recover`, DTB `allwinner/sun60i-a733-orangepi-4-pro.dtb`.
`lspci` lists the root port `1f6d:abcd` and the NVMe `15b7:5019` (WD Green SN350); `end0` and `wlan0` are up; no failed units.

**[FACT]** Kernel config on the NVMe system: `FHANDLE=y`, `PSI=y`, `HID_SONY=m`, `HID_PLAYSTATION=m`, `HID_NINTENDO=m`, `HID_STEAM=m`, `JOYSTICK_XPAD=m`,
`INPUT_UINPUT=m`, `NTFS3_FS=y`, `ZRAM=m`, `USB_UAS=y`, `CEC_CORE=y`, `BLK_DEV_NVME=y`, `AIC8800_WLAN_SUPPORT=m`, `AIC8800_BTLPM_SUPPORT=m`, `WATCHDOG_HANDLE_BOOT_ENABLED=y`.

**[FACT]** Userspace on the NVMe system: local packages `a733-cedar-ffmpeg 7.1.3+cedar1`, `a733-media-config 1.1.0`, `a733-mesa-open 27.0.0~git202610251245.e737139f66+a733.16`,
`a733-powervr-modules 1.2.2`, `armbian-bsp-cli-orangepi4pro-vendor`, `armbian-firmware`; `/usr/local/lib/a733-cedar`, `/usr/local/lib/a733-gl`, `/usr/local/bin/mpv-cedar`,
`/usr/local/sbin/a733-gpu-select`; units `a733-cpu-performance.service`, `aic8800-bluetooth.service` (`hciattach -n -s 1500000 /dev/ttyS1 any 1500000 flow nosleep`
after `echo 1 > /proc/bluetooth/sleep/btwrite`), NetworkManager, `armbian-zram-config`, `armbian-hardware-optimize`, GDM; udev `99-sun60iw2-permissions.rules`
(dma_heap, `cedar_dev`, `cedar_dev_ve2`, `g2d`, `vipcore`, `renderD128`); AIC8800D80 firmware in `/lib/firmware` (`fw_patch_table_8800d80_u02.bin`, `fmacfw_8800d80_u02.bin`, `lmacfw_rf_8800d80_u02.bin`, ...);
systemd runs with `RuntimeWatchdogSec` at its default (off).

### 12.2 What the Ubuntu SD image does (r7 from by-ai-for-ai, EDK2 r2 firmware)

**[FACT]** The firmware r2 boots on the board three times in a row: `NORFVB: JEDEC 20 41 18`, `PCIE: attempt 0 link UP`, `HDMI: mode 1366x768 pixel clock 85500 kHz`, NVMe listed as `BLKDEV 3` (238 GB), GRUB with
`Ubuntu - Linux 6.18 - Orange Pi 4 Pro`, kernel starts. The owner saw the picture on the TV all the time.

**[FACT]** The SD image is the stock r7: kernel `6.18.65-a733`, DTB `sun60i-a733-orangepi-4-pro.dtb` (identical to `rel-v1.2.0`), ESP holds only `vmlinuz-618`, `dtb/`, `EFI/BOOT/{BOOTAA64.EFI,grub.cfg}` (no initrd),
GRUB args `root=PARTUUID=... rootwait console=tty1 console=ttyS0,115200 clk_ignore_unused pd_ignore_unused regulator_ignore_unused cpufreq.default_governor=schedutil quiet splash plymouth.ignore-serial-consoles` + `video=HDMI-A-1:e`.

**[FACT]** Journal of the three boots: the kernel logs `pcie is already link up`, `PCIe speed of Gen3` and enumerates only the root port (`PCI bridge to [bus 01-ff]`); no `0000:01:00.0`, no `nvme`.
`sunxi-wdt` is armed and systemd uses it (`Using hardware watchdog /dev/watchdog0 ... 16s`); in boot 2 the journal ends at 59.8 s with no panic and the board resets. In boot 0 `dbus`, `polkit`, `snapd`,
`accounts-daemon`, `switcheroo-control` hit `start operation timed out` (138 s), NetworkManager fails by dependency, `systemd-logind` activation through dbus times out (25 s, repeatedly),
`a733-bluetooth.service` fails 6+ times (`/usr/local/bin/hciattach_opi` missing), `a733-board-init` fails (`/sys/class/gpio/export` missing), Wi-Fi fails
(`/usr/lib/firmware/aic8800d80/fw_patch_table_8800d80_u02.bin` missing), `a733-firstboot` rewrites the disk ID and the root UUID during the boot.

**[FACT]** The Armbian-side script `a733-nvme-pcie-recover` records the same symptom on the NVMe system ("root port enumerated with no device behind it"), and names the fix: the cold-start sequence in the kernel PCIe driver
(`patch/kernel/archive/sun60iw2-opi-vendor/0014-pcie-sunxi-reset-endpoint-and-retrain-link-on-every-boot.patch`, drivers `bsp/drivers/pci/controller/allwinner/pcie-sunxi-rc.c`). The 6.18 driver prints the same message (`pcie is already link up`) that this patch removes.

**[FACT]** The PCIe node (`compatible allwinner,sunxi-pcie-v300-rc`, `reset-gpios` PD22, `wake-gpios` PD21, supplies, clocks) is the same in the 6.18 DTB and in the live DTB. 583 nodes are common, 119 only in 6.18, 296 only live
(`boot-test/dtb-compare-6.18-vs-live.txt`). Enabled live and disabled in 6.18: `ce@4603000`, `hwspinlock@3005000`, `msgbox@3004000`, `lradc@2524000`, `i2s4`, `rfkill`, `vind` (camera).

### 12.3 Tasks (each ends when the acceptance criterion holds on the board)

| Task | Content | Acceptance criterion |
|---|---|---|
| C1 | Port the PCIe cold-start patch (live `0014`) to the 6.18 BSP driver `pcie-sunxi-rc.c`; build kernel 6.18.65 | journal shows `0000:01:00.0` and `nvme0` in 5 of 5 cold boots |
| C2 | Kernel config of the NVMe system into the 6.18 config: `FHANDLE`, `HID_SONY`, `HID_PLAYSTATION`, `HID_NINTENDO`, `HID_STEAM`, `NTFS3_FS`, `ZRAM`, `PSI`, `USB_UAS`, `CEC_CORE` | `zcat /proc/config.gz` of the new kernel contains each option |
| C3 | Boot arguments of the NVMe system in `grub.cfg`: `rootdelay=1 cma=512M coherent_pool=2M swiotlb=65536 usb-storage.quirks=0x2537:0x1066:u,0x2537:0x1068:u no_console_suspend` (`panic=5` stays out) | `/proc/cmdline` lists them |
| C4 | systemd without the 16 s hardware watchdog (`RuntimeWatchdogSec=off` drop-in) as on the NVMe system | `systemctl show -p RuntimeWatchdogUSec` prints `0` and a 60 s stall does not reset the board |
| C5 | Wi-Fi: AIC8800D80 firmware files of the NVMe system in `/usr/lib/firmware/aic8800d80/`; Bluetooth unit equal to `aic8800-bluetooth.service` (`/usr/bin/hciattach`) | `wlan0` associates; `hciconfig` lists `hci0` |
| C6 | Remove `a733-board-init` GPIO sysfs writes that do not exist; compare USB hub power with the live DT | no failed unit; USB hub devices enumerate |
| C7 | Network ready at boot: NetworkManager starts, `end0` gets DHCP | `ip -br a` shows `end0` UP with an address within 60 s of boot |
| C8 | GPU userspace: the r7 image already carries the repository's Mesa 26.3.1 in `/usr/local` (decision of the maintainer 2026-12-16: the project's own `a733-mesa-open`, `a733-powervr-modules`, `a733-gpu-select` are not installed). **Done, nothing to build.** | `glxinfo -B` reports `zink Vulkan 1.2 (PowerVR B-Series BXM-4-64 MC1 (IMAGINATION_OPEN_SOURCE_MESA))`: PASS on 2026-12-16 over SSH. Remaining: the maintainer confirms the GNOME desktop on the TV |
| C9 | DTB: nodes enabled live and disabled in 6.18 (`msgbox`, `hwspinlock`, `ce`, `lradc`) enabled where the 6.18 drivers use them | each driver probes without error in the journal |
| C10 | `a733-firstboot` must not rewrite the disk ID / root UUID of an installed system (GRUB reads the PARTUUID at boot) | two consecutive boots keep the same disk ID |
| C11 | Extra GRUB entry that boots the NVMe system's kernel (needs `CONFIG_EFI_STUB`; `# CONFIG_EFI is not set` in the vendor 6.6 config) | menu entry boots to the NVMe login |
| C12 | One reproducible image build (script + patches in the repository), no hand-installed files | clean rebuild produces an image that passes C1..C10 |

### 12.4 Result of the first V2 card boot (2026-12-16, measured over SSH on the board)

Card: 7.4 GiB, image r7 + V2 layer + `boot0_sdcard.fex` (sector 16) + EDK2 r2 package (sector 32800), written and read back by SHA-256 per 32 MiB block.

**[FACT]** The r7 image has zeros at sector 16: the ROM does not find a boot0 on a card written from the plain r7 image, falls back to the SPI boot0 and boots the NVMe system. Writing `boot0_sdcard.fex` (`9213f1c5...`) at sector 16 fixes it. Source: serial log 14:42 (`spinor id is` after boot0) versus 14:47 (`SD/MMC 0 init OK`), `dd`/`strings` of the image.

**[FACT]** C1 passes on the first boot: `lspci` shows `01:00.0 Non-Volatile memory controller: WD Green SN350`, `nvme0n1` 232.9 GB, kernel 6.18.65-a733. The log still prints `link still reports up with PERST# asserted`. Source: `lspci`, `lsblk`, `journalctl -k` on the board.
**[FACT]** C1 was a cold start: the maintainer unplugged the board from power, inserted the card and booted; the NVMe was present on that first boot. The 5-boot cold-start repeat is not required (maintainer, 2026-12-16). Source: maintainer's report and `lspci` over SSH.

**[FACT]** C3, C4 pass: command line has `quiet splash no_console_suspend rootdelay=1 cma=512M swiotlb=65536 usb-storage.quirks=...`; `RuntimeWatchdogUSec=0`; `efifb` 1366x768 and `fbcon` take the console; GDM active; `graphical.target` after 58 s in userspace; no failed unit; `end0` and `wlan0` up; Bluetooth controller listed. Source: `systemctl`, `journalctl`, `ip`, `bluetoothctl` on the board.

**[FACT]** C5 passes: AIC8800D80 firmware loads from `/usr/lib/firmware/aic8800d80`, `a733-bluetooth` active with `hciattach_opi`. Source: serial log and `systemctl is-active`.

**[FACT]** Open on this boot: `a733-board-init` fails (`/sys/class/gpio/gpio40` missing: `CONFIG_GPIO_SYSFS` off) = C6; the GPU runs the Ubuntu Mesa 26.0.3 with the mainline `powervr` and `etnaviv` modules, none of the `a733-*` packages is installed = C8; first boot took 3 min 0.7 s of userspace (growpart, host keys). Source: `journalctl -u a733-board-init`, `dpkg -l`, `lsmod`, `systemd-analyze`.
**[TASK C6]** `a733-board-init` needs `/sys/class/gpio` (`CONFIG_GPIO_SYSFS=y`, now in `linux-a733/config-extra.fragment`). Install the rebuilt kernel and modules through the running board (scp + sudo), not by moving the card. Accept when `a733-board-init` finishes without error and `/sys/class/gpio/gpio40/value` reads 1. The maintainer decided this stays (2026-12-16); the USB hub already enumerates without it, which does not change the decision.

### 12.5 Remote desktop (RDP) on the running Ubuntu image (2026-12-16)

**[FACT]** RDP is `gnome-remote-desktop` 50.0 in per-user mode (port 3389, shares the TV session; Remmina connects). Two settings it needs, applied on the board: the login keyring is unencrypted and empty so `grdctl rdp set-credentials` can store the credential (autologin leaves the encrypted one locked: `Cannot create an item in a locked collection`); screen lock is off (`org.gnome.desktop.screensaver lock-enabled false`), because GNOME refuses RDP sessions while locked (`Session creation inhibited`). Source: `journalctl --user -u gnome-remote-desktop` on the board.

**[FACT]** With the Vulkan device visible to the RDP daemon the client shows a white rectangle: the daemon logs `Could not acquire Vulkan physical device: Could not find proper device`, then `PipeWire stream error: error alloc buffers: Invalid argument`. Without Vulkan (`VK_DRIVER_FILES=/nonexistent` in `~/.config/systemd/user/gnome-remote-desktop.service.d/no-vulkan.conf`) the desktop is shown. That file is the interim state.

**[FACT]** The daemon rejects a Vulkan device unless it has `timestampComputeAndGraphics`, the extensions `VK_KHR_synchronization2`, `VK_KHR_external_memory_fd`, `VK_EXT_external_memory_dma_buf`, `VK_EXT_image_drm_format_modifier`, `VK_KHR_format_feature_flags2`, `VK_KHR_zero_initialize_workgroup_memory`, `VK_EXT_physical_device_drm`, `VK_KHR_external_semaphore_fd`, and its DRM render node equals the EGL one; it also asserts `timestampPeriod > 0` and uses `vkCmdWriteTimestamp2`. Source: `src/grd-hwaccel-vulkan.c` (`check_physical_device`) and `src/grd-vk-device.c` at tag 50.0 of gitlab.gnome.org/GNOME/gnome-remote-desktop. Measured on the board with debug on and only the PowerVR ICD loaded: device 1/2 `Support for 'timestampComputeAndGraphics' is missing`; device 2/2 `Missing extension 'VK_EXT_physical_device_drm'`.

**[FACT]** Mesa 26.3.1 (tag `mesa-26.3.1`, the base of the `/usr/local` build in the image) hard-codes `.timestampComputeAndGraphics = false` in `src/imagination/vulkan/pvr_physical_device.c`. The project tree `mesa-a18` sets it from `pdevice->ws->features.supports_timestamps`, which `winsys/powervr/pvr_drm.c` turns on when `DRM_IOCTL_PVR_CREATE_TIMESTAMP_BO` succeeds (patches 0011, 0012, 0015, 0065 of `packages/mesa/`). The `powervr` module of the image kernel 6.18.65-a733 has no timestamp-buffer ioctl; the ioctl is only in `powervr-port/` (`include/uapi/drm/pvr_drm.h`).

**[FACT]** A Mesa patch that only reports `timestampComputeAndGraphics = true` is not acceptable: the daemon would then use timestamps that do not exist (assert on `timestampPeriod`, `vkCmdWriteTimestamp2`). The correct change is GPU timestamps end to end: kernel ioctl (`powervr-port`) plus the Mesa timestamp patches above.

**[TASK C13]** RDP with Vulkan on the image. Acceptance: with `no-vulkan.conf` removed, the Remmina session shows the TV desktop (no white rectangle) and the daemon log has no `Could not find proper device`. Needs GPU timestamps on this kernel (powervr module with the timestamp ioctl, Mesa with the timestamp patches). Device 2/2 of the log is the Ubuntu `lvp` (llvmpipe) ICD, which has no `VK_EXT_physical_device_drm`; the daemon skips it, nothing to fix there (see the FACT below).

**[FACT]** C13 work done in `linux-a733` (commits `4aeac70`, `246817a`, local, not pushed): kernel patch `kpatches/0002-drm-imagination-GPU-timestamp-buffers-and-per-job-PRE-POST-timestamps.patch` (14 files: the ioctls, `pvr_timestamp.[ch]`, per-job PRE/POST slots, the Makefile entry; the firmware interface of Linux 6.18.65 already has the timestamp fields) and Mesa patches `mesa/0009..0012` (the project's timestamp patches 0011, 0012, 0015, 0065 of `packages/mesa/`). Checked: the four Mesa patches apply in order on `mesa-26.3.1` plus `mesa/0001..0008` (`git apply`); the kernel patch applies on the 6.18.65 sources and `drivers/gpu/drm/imagination` builds as a module in the `a733-kbuild:u2404` container with no warnings (`powervr.ko`, vermagic `6.18.65-a733 SMP preempt mod_unload aarch64`, contains `pvr_ioctl_create_timestamp_bo`, sha256 `79c2c8b9…0998`, kept in `boot-test/powervr-ts/`). Not yet checked: Mesa compiled with the 12 patches, and anything on the board.

**[TASK C13b]** Install and prove, on the board, in this order: (1) the new `powervr.ko` in `/lib/modules/6.18.65-a733/kernel/drivers/gpu/drm/imagination/` (keep the installed one as `.prev`), reboot, the GNOME session is up; (2) Mesa 26.3.1 + `mesa/0001..0012` built in the cross container and put in `/usr/local` (keep the current libraries as `.prev`); (3) acceptance of C13 above. Rollback of each step: copy the `.prev` file back and reboot.

**[FACT]** RDP with Vulkan works on the board (2026-12-16, owner saw the TV desktop in Remmina; PipeWire dump taken in the same session). Three independent causes had to be removed, in this order of discovery: (1) `gnome-remote-desktop` 50.0 rejects a device without `timestampComputeAndGraphics` and without the 8 extensions it lists (`src/grd-hwaccel-vulkan.c`, `src/grd-vk-device.c`, tag 50.0); stock Mesa 26.3.1 hard-codes `timestampComputeAndGraphics = false` and lacks `VK_KHR_zero_initialize_workgroup_memory` for this driver, so the daemon logged `Could not find proper device`; the second device in that log is `lvp` (llvmpipe), skipped as expected. (2) The PowerVR build with the timestamp ioctl in `powervr.ko` (kpatch 0002) and Mesa `mesa/0009..0015` passes the check: `vkenum` on the board shows `timestampComputeAndGraphics=1`, `timestampPeriod=1`, all 8 extensions, `hasRender=1 render=226:129`. (3) With (2) the stream still failed with `error alloc buffers: Invalid argument` (white rectangle). Cause, read in the code and measured: `grd` publishes `ParamBuffers` with `metaType = 1<<SPA_META_SyncTimeline` (512) as MANDATORY when its EGL supports explicit sync (`grd-rdp-pipewire-stream.c` lines 547-553); `mutter` 50.1 publishes the explicit-sync `ParamBuffers` only if `explicit_sync_supported()` (`meta-screen-cast-stream-src.c` lines 1768-1805: `COGL_WINSYS_FEATURE_SYNC_FD` and `drmGetCap(DRM_CAP_SYNCOBJ_TIMELINE) != 0` on its render device's DRM fd); PipeWire 1.6.2 returns `-EINVAL` when a mandatory property is missing on the other side (`spa/pod/filter.h` lines 293-294). On the board the display node `card0` (`sunxi-drm`, the only node with connectors) reported `DRM_CAP_SYNCOBJ=0` and `DRM_CAP_SYNCOBJ_TIMELINE=0` while `card2`/`renderD129` (`powervr`) reported 1/1, and the `mutter` port carried only the fallback `ParamBuffers` (`blocks=1`, no `SyncTimeline`). That `mutter` reads the `card0` fd is inferred from the code; the test of the inference is below. Fix: `sunxi_drm_drv.c` `.driver_features` gained `DRIVER_SYNCOBJ | DRIVER_SYNCOBJ_TIMELINE` (`linux-a733/patches/0032`, BSP commit `c9e2ae23`; `sunxidrm` is built into the `Image`, there is no module). After installing that kernel (Image sha256 `a3b76b60…8246c`, `uname -v` `#3 SMP PREEMPT Wed Dec 16 19:39:27 UTC 2026`): `card0`, `card2`, `renderD129` all report `SYNCOBJ=1 TIMELINE=1`; the `mutter` video port publishes `blocks=3`, `dataType` DmaBuf, `metaType` 512 and a `SyncTimeline` meta; the link `gnome-shell -> gnome-remote-desktop-daemon` is `active` with no error; the daemon logs `[HWAccel.Vulkan] Initialization of Vulkan was successful`.

**[FACT]** What is installed on the board for this, and how to go back: kernel `vmlinuz-618` on the ESP replaced by the Image above, the previous one kept as `vmlinuz-618.before-syncobj` (sha256 `53182d77…cfd0`) and the previous `grub.cfg` as `grub.cfg.before-syncobj` (`boot-test/install-kernel-syncobj.sh`; its GRUB fallback entry was NOT created because the `menuentry` lines of this `grub.cfg` are indented, so the pattern `^menuentry` did not match). Rollback: copy `vmlinuz-618.before-syncobj` over `vmlinuz-618` on the ESP and reboot. `powervr.ko` is the timestamp build (`powervr.ko.prev` is the previous module). The Vulkan driver of `mesa/0001..0015` is in `/usr/local/lib/aarch64-linux-gnu/libvulkan_powervr_mesa.so` since 2026-12-16 (sha256 `17e8ba08…09e6`, built by `ts-build/cross.sh` from Mesa 26.3.1 + `mesa/0001..0015`; the previous library is kept as `libvulkan_powervr_mesa.so.prev`, sha256 `2f6d1218…b7d0`; installer `boot-test/install-vulkan-driver.sh`), and the `gnome-remote-desktop` drop-in is gone (kept as `vk-test.conf.removed`). Rollback: copy the `.prev` library over it and reboot.

**[FACT]** C13c done and accepted (2026-12-16). After a clean boot with no drop-in: `gdm` active, `systemctl --failed` empty, the `gnome-shell` process maps `/usr/local/lib/aarch64-linux-gnu/libvulkan_powervr_mesa.so`, the RDP daemon maps the same library, its service environment is empty, and the maintainer connected Remmina and saw the TV desktop (RDP with Vulkan OK). Cost check made before installing, `vkmark` headless 1280x720, 3 runs per scene, same session, loaded library path and sha256 recorded by `boot-test/bench/vk-bench.sh` (results in `boot-test/bench/results/`): vertex -1.6%, phong -0.7%, texture +0.9%, texture linear +0.5%, desktop +0.2%, clear +2.5%, effect2d 0%, cube +0.8% against the stock library, all inside the run-to-run variation of the stock one; `vkmark` writes no timestamps, so this shows no cost on the common path, not the cost of timestamp users. Not checked: Stremio, Terraria and Cedar with this library.
