# A733EhciDxe

Copy of MdeModulePkg/Bus/Pci/EhciDxe from tianocore/edk2 commit b03a21a63e3bd001f52c527e5a57feddb53a690b
(2026-05-08), BSD-2-Clause-Patent, with ONE functional change (Ehci.c, EfiUsbPortReset): a port whose line state is K
(low-speed device, not yet enabled) is handed to the companion OHCI controller instead of being reset, as the EHCI 1.0
specification (section 4.2.2) and Linux's ehci-hub.c do. The A733 EHCI never completes a reset of a low-speed device,
so stock EDK2 timed out before its own release-after-reset path. Own BASE_NAME/FILE_GUID so it cannot be confused with
the stock driver. Candidate for upstreaming (check tianocore's contribution and AI policy first).
