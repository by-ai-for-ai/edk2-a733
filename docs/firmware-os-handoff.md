# What the firmware hands to the operating system

When the OS loader calls `ExitBootServices`, each driver in this firmware puts its hardware into one defined state.
This page lists those states so that kernel drivers can be written against them, and so that a difference between
this page and the code is a bug in one of the two.

The rule we aim for: the OS initialises what it owns, and the firmware leaves each controller either in reset or in
a state the OS driver is known to accept. Nothing here depends on the boot stages that run before EDK2.

"Run" in the tables means that this project's own Linux 6.18 images start from that state on that board. It does
not say anything about other kernels.

## PCIe

`Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiPcieDxe/SunxiPcieDxe.c`, `PcieOnExitBootServices()`

| Item | State at hand-over |
|---|---|
| NVMe drive | Shut down (shutdown notification, then controller disabled); memory decode and bus mastering off |
| PERST# | Asserted |
| Link training | Stopped |
| Outbound address windows | Closed |
| Controller resets (`PCIE_PWRUP`, `PCIE`) | Asserted |
| Controller clocks (`pcie-aux`, `pcie-axi-slv`) | Gated |
| Slot power, combo PHY, serdes reference clock, RTC DCXO gates | Left on |

| Board | PERST# | Slot power | Status |
|---|---|---|---|
| Orange Pi 4 Pro | PD22, low = asserted | PL3, high = on | Run |
| Radxa Cubie A7A | PE13, low = asserted | PE11, high = on | Builds; not run with this hand-over yet |
| Orange Pi Zero 3W | not in the board table | not in the board table | The firmware never touches PCIe |
| Orange Pi Zero 4 | not in the board table | not in the board table | The firmware never touches PCIe |

Before this hand-over existed the link was left trained (Gen3 x1) with the drive enabled. A kernel whose PCIe driver
starts from reset then hangs when its nvme driver loads (issue #6).

This hand-over is for an OS that brings PCIe up itself from the device tree. An OS that relies on the firmware's
PCIe configuration would lose the drive; this tree has no such boot path yet.

## USB

`Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiUsbDxe/SunxiUsbDxe.c`, `SunxiUsbOnExitBootServices()`

| Item | State at hand-over |
|---|---|
| EHCI, OHCI, xHCI | Halted and reset by their own drivers first |
| USB clocks | All gated |
| USB resets | All asserted |
| USB 3 combo PHY (combo-phy0), USB 2 PHY | Held in reset, PLL clock stopped |
| Shared serdes clock and reset, bus gates, power domains | Not touched |

This is the state the vendor U-Boot leaves, which is what the vendor kernel drivers expect. All four boards: run.

Port power is a separate matter and stays as the firmware set it:

| Board | Port power lines | State |
|---|---|---|
| Orange Pi 4 Pro | PB7, low = on | On |
| Radxa Cubie A7A | PM5 and PL2, high = on | On |
| Orange Pi Zero 3W, Zero 4 | PL8 is the source switch of the dual-role USB-C port | Never driven by the firmware |

On the Cubie A7A the Wi-Fi module sits on USB: its supply (PM0) and chip enable (PM1) are switched on and left on.

## HDMI

`Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiHdmiDxe/SunxiHdmiDxe.c`, `HdmiOnExitBootServices()`

| Item | State at hand-over |
|---|---|
| Display engine layer, blender | Switched off: the display engine no longer reads the firmware's framebuffer |
| HDMI PHY, timing controller, their clocks and resets | Left running |
| Power domains for the display engine and HDMI | Left on |

The display is left running for the vendor display driver, which enables the IOMMU before it re-initialises the
display engine; a display engine still reading the firmware's framebuffer faults at that moment. All four boards: run.

## Wi-Fi (AIC8800)

`Silicon/Allwinner/A733Pkg/Drivers/SunxiAic8800Dxe/`, `AicExitBootServices()` and `AicChipResetPulse()`

| Board | Chip | State at hand-over |
|---|---|---|
| Orange Pi Zero 3W, Zero 4 | AIC8800D80 on SDIO, reset = PM1, low = reset | If the firmware used Wi-Fi: reset asserted for 10 ms, then released, so the chip is in its boot ROM. Never held in reset. If Wi-Fi was not used: the line is not touched |
| Orange Pi 4 Pro | AIC8800 on SDIO | Not touched by the firmware at all |
| Radxa Cubie A7A | module on USB | Supply and chip enable on (see USB) |

## Ethernet

The PMIC switch DC1SW1, which feeds the Ethernet PHY's 3.3 V, is turned on and left on (Orange Pi 4 Pro, Orange Pi
Zero 4, Radxa Cubie A7A).

## Device tree

The firmware does not hand a device tree to the OS. It reports which board it is through the SMBIOS product name
(from the board table), and the boot loader in the OS image picks the matching device tree from the image. A board
name the image does not know gets no boot entry.
