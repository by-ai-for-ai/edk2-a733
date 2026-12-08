# UsbCdcEcm (by-ai-for-ai copy)

EDK2's `MdeModulePkg/Bus/Usb/UsbNetwork/UsbCdcEcm` (tianocore/edk2, last change b03a21a63e3b), BSD-2-Clause-Patent,
under investigation on the Orange Pi Zero 3W (Realtek RTL8152B in CDC ECM mode, behind a USB 2.0 hub on the xHCI):
no frame left the adapter. Changes so far:

- Bulk OUT (transmit) timeout 100 ms instead of 1 ms (`USB_ETHERNET_TX_TIMEOUT`).
- DEBUG_ERROR lines for the data interface's endpoints and alternate setting, and the first transmits/receives.

New FILE_GUID so it cannot be confused with the upstream driver in a firmware volume.

## Status 2026-12-08 (parked)

On the Zero 3W (RTL8152B behind the hub board's Terminus FE1.1s hub, on the xHCI): `UsbDefaultConfig` selects
configuration 2 (CDC ECM); SET_ETHERNET_PACKET_FILTER 0x001E and SET_INTERFACE 1 alt 1 succeed; endpoints bulk in
0x81, out 0x02, interrupt 0x83; frames are received. Transmitted frames are well formed (DHCP DISCOVER: dst
ff:ff:ff:ff:ff:ff, src = the adapter's MAC, IPv4/UDP 68->67, 295 bytes) and every bulk OUT completes with success,
but a capture on the same switch shows none of them on the wire. Next steps when resumed: compare with Linux
cdc_ether on configuration 2 (does the adapter transmit there?), and otherwise a native driver for Realtek's
vendor configuration.
