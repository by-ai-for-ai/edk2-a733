# UsbBusDxe (by-ai-for-ai copy)

EDK2's `MdeModulePkg/Bus/Usb/UsbBusDxe` (tianocore/edk2, last change b03a21a63e3b, 2026-05-08), BSD-2-Clause-Patent,
copied unmodified except for one change:

- **Configuration choice** (`UsbDefaultConfig` in `UsbEnumer.c`, used where upstream takes `Configs[0]` in
  `UsbEnumerateNewDev` and `UsbIoPortReset`): when every interface of a device's first configuration is
  vendor-specific (class 0xFF) and a later configuration has a CDC ECM (0x02/0x06) or NCM (0x02/0x0D) communication
  interface, that configuration is selected, so `MdeModulePkg/Bus/Usb/UsbNetwork/UsbCdcEcm` (or `UsbCdcNcm`) can drive
  the adapter. All other devices get the first configuration, as upstream. Needed for the Realtek RTL8152B on the
  Orange Pi Zero 3W Ethernet/USB hub board (configuration 1 vendor-specific, configuration 2 CDC ECM), the Zero 3W's
  only wired network in firmware. Linux does the same when the vendor driver is absent (`r8152-cfgselector`).

New FILE_GUID so it cannot be confused with the upstream driver in a firmware volume.

  Exception: the Realtek RTL8152 (0bda:8152) stays in its vendor configuration. Its ECM configuration does not
  hold a link ("disconnected" every 50 ms, bulk OUT refused), seen in firmware and from Linux on 2026-12-09. The
  RTL8153's ECM configuration works and is still selected. The RTL8152 needs a native (vendor-mode) driver.
