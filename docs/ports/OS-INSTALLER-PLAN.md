# "Install an OS" from the firmware menu: plan (2026-12-07)

Goal: a firmware menu entry, like the Raspberry Pi 5's network install, that downloads an OS release and installs it,
even onto a blank NVMe/SD/USB disk. Every step is logged in a structured form (machine-readable, for diagnosing failed installs).

## Architecture
- **Everything in UEFI first.** A firmware app fetches a signed manifest, lists the OSes, downloads the image in blocks,
  decompresses (xz), verifies SHA-256 per block, and writes the target disk. A signed Linux installer (for Wi-Fi) can be
  added later as one more manifest entry.
- **Trust rests on signatures, not on TLS.** The firmware embeds the manifest public key (RSA-3072, active + spare);
  the manifest carries a SHA-256 for every image block. v1 can therefore download over plain HTTP; TLS comes later
  (needs OpenSSL, CA roots and a trusted clock: set the clock to max(build date, manifest `issued`)).
- **Image**: the same `.img.xz`, rebuilt as multi-block xz (`--block-size=32MiB`), so the firmware fetches blocks with
  HTTP Range requests: bounded RAM, resume per block, verify before write. `xz -d` still works for users.
- **SD self-install** (Zero 3W / A7A firmware on the same card): never write sectors 1..65535 (boot0, boot package);
  write the data from 65536 up first and MBR bytes 440..511 (disk id, table, 55AA) last. Images whose disk id is
  a7330005 (r5.3+: GRUB reads the boot disk's PARTUUID, fstab names no IDs) get a random disk id at that commit;
  older images (a7330004, written into their grub.cfg) keep theirs. First boot replaces the filesystem IDs.

## Verified facts (2026-12-07)
- NVMe (SunxiPcieDxe + NvmExpressDxe) is already in all three FDFs. No network drivers anywhere yet.
- SunxiMmcDxe is read-only: `SunxiMmcWriteBlocks` returns EFI_WRITE_PROTECTED. SD writes (CMD24/25) must be built.
- `UsbBusDxe` always selects configuration 0 (`UsbEnumer.c` ~line 830): USB NICs whose CDC-ECM function is in a later
  configuration won't bind without a configuration-select quirk.
- **RTL8152B (the Zero 3W Ethernet/USB hub HAT, 0bda:8152), verified 2026-12-07 with `lsusb -v` on the Zero 3W:**
  2 configurations. Config 1 = vendor class 255/255 (what Linux's r8152 uses after `r8152-cfgselector`); **config 2 =
  CDC Ethernet (class 2 / subclass 6, wMaxSegmentSize 1514) + CDC Data** - so EDK2's stock `UsbCdcEcm` binds once
  UsbBusDxe picks config 2 (quirk: prefer a CDC-ECM configuration when configuration 1 is vendor-specific). No new
  NIC driver needed. Measured under Linux through the hub: 94 Mbit/s (100 Mbit line rate), Wi-Fi 87 Mbit/s.
  The hub must be fed from the USB-C port (the HAT's pogo pins match Raspberry Pi Zero pads, not the Zero 3W's).
- edk2 has no xz/LZMA2 decoder (only `LzmaDec.c`). Candidates: XZ Embedded (0BSD) or the LZMA SDK Xz files (public
  domain); confirm the licence text of the exact version imported.
- Cubie A7A Ethernet: `allwinner,sunxi-gmac-210` / `snps,dwmac-5.20` at 0x04500000 (DWMAC4/5 = Ethernet QoS), PHY ID
  0x7b744412 (Maxio, Linux uses the generic PHY driver), RGMII, 1000/full on our bench.
- A BSD-2-Clause-Patent EQoS SNP driver exists: edk2-porting/edk2-rk3588
  `edk2-rockchip/Silicon/Synopsys/DesignWare/Drivers/DwcEqosSnpDxe` (Mario Bălănică 2025, Jared McNeill 2022; every
  file checked: BSD-2-Clause-Patent). It binds to `gDwcEqosPlatformDeviceProtocolGuid`, so we write only an A733
  platform glue driver (base, clocks/resets, RGMII mode, PHY reset/25 MHz fanout, MAC address). Import with credit.

## Milestones (each tested on hardware)
1. **A7A Ethernet**: import DwcEqosSnpDxe + A733 glue + Snp/Mnp/Arp/Ip4/Udp4/Dhcp4. Test: shell `ifconfig -s eth0 dhcp`,
   `ping` the gateway. Glue facts from a live-register diff (Linux vs firmware), register facts only.
   **Done 2026-12-07**: DHCP + ping on the A7A. The stack also needs `EFI_RNG_PROTOCOL`: `SunxiCeTrngDxe` (A733 crypto-engine
   TRNG, Raw) provides it with `PcdEnforceSecureRngAlgorithms` = TRUE; it also seeds Linux (KASLR, `efi: RNG=`). Facts:
   `research/a733-ce-trng-facts.md`; evidence: `research/boards/radxa-cubie-a7a/a7a-ce-trng-2026-12-07.txt`.
2. **HTTP**: Dns/Tcp/HttpDxe/HttpUtilities. Test: shell `http` pulls 100 MB from a LAN server, SHA-256 matches, MB/s noted.
   **Done 2026-12-08** (A7A): `HttpProbe.efi` streams 100 MiB into memory and hashes it: 18.5 s, 5.65 MB/s, SHA-256
   matches, zero TCP retransmissions. Needed Hash2DxeCrypto (TcpDxe depex), EQoS RX ring/flow-control/PBL fixes and a
   256 KiB HTTP window; the shell `http` command can't be used because the SD driver is still read-only (milestone 6).
   Evidence: `research/boards/radxa-cubie-a7a/a7a-http-2026-12-08.txt`.
3. **Manifest + install log**: InstallOs app skeleton from the boot menu; signed manifest verified; tampered one refused.
   **Done from the Shell 2026-12-08** (A7A, dev key): good manifest verified and listed for the board; tampered manifest,
   flipped signature bit, other key, short signature, oversized and missing manifest all refused with fixed error
   classes; 46 log lines, all valid JSON (`research/boards/radxa-cubie-a7a/a7a-installer-m3-2026-12-08.txt`). Also
   launched from the firmware Boot Manager (no Shell/arguments, PCD URL, `"launch":"boot-menu"`, waits for a key, hands
   back). Still to do: anti-rollback `serial`, release key. Needed a boot-stub fix
   first: boot0 stamps its 2 KB boot-parameter block at FD +0x1EF000 (`a7a-bootparam-overwrite-2026-12-08.txt`).
4. **xz block decoder**: host unit test, then firmware. Test: block hashes match.
   **Done 2026-12-08**: XZ Embedded (0BSD) raw LZMA2 per block, fetched by HTTP Range; dry run of the r4.1 XFCE image on
   the A7A verified all 193 blocks (`research/boards/radxa-cubie-a7a/a7a-installer-dryrun-2026-12-08.txt`).
5. **Install to a USB stick** on the A7A. Test: the stick boots Ubuntu.
   **Done 2026-12-08**: from Setup > Boot Manager > "Install an OS (network)": pick the OS, pick the drive, type ERASE.
   Ubuntu 26.04 XFCE (r4.2) to a 128 GB USB stick in 625 s (download 6.4 MB/s, write 24 MB/s, full read-back 64 MB/s,
   partition table last); with the SD card removed the A7A booted it from SPI firmware to a login prompt, root on the
   stick, grown to 115 GB, install log on its ESP. Needed linux-a733 patch 0028 (usb-storage/uas built in: the images
   have no initramfs). Evidence: `research/boards/radxa-cubie-a7a/a7a-installer-usb-install-2026-12-08.txt`.
6. **SD write path** (CMD24/25) and **self-install** on the Zero 3W / A7A; pull power mid-write, firmware still boots.
7. **Blank NVMe** (4 Pro, when a board is available). 8. **USB NICs** (Zero 3W HAT quirk, phone tethering via RNDIS/NCM).
9. **TLS** (direct GitHub). 10. **Linux installer payload** (Wi-Fi).

## Manifest (draft)
`manifest.json` + `manifest.json.sig` (RSA-PSS/SHA-256 over the exact bytes):

    {"schema":1,"issued":"2026-12-07T00:00:00Z","serial":1,
     "os":[{"id":"ubuntu-26.04-xfce-r4.1","name":"Ubuntu 26.04 XFCE","type":"disk-image",
       "boards":["opi4pro","cubie-a7a","opizero3w"],"min_fw":"0.8.0","raw_size":0,"raw_sha256":"...",
       "disk_id":"a7330005","first_data_lba":65536,"urls":["http://mirror/...img.xz"],
       "blocks":[{"coff":0,"csize":0,"rsize":33554432,"sha256":"...","zero":false}]}]}

## Install log (JSONL, one event per line)

    {"v":1,"sid":"<random>","seq":17,"t_ms":48211,"fw":"0.8.0","board":"cubie-a7a","step":"WRITE_BLOCK",
     "result":"FAIL","err":"MEDIA_WRITE","efi_status":"0x8000000000000007",
     "ctx":{"target":"usb","lba":1234567,"block":41,"retries":3,"nic":"eqos","link":"1000/full","mbps":11.2}}

Fixed `step` enum (NIC_DETECT, LINK, DHCP, DNS, HTTP_CONNECT, MANIFEST_FETCH, MANIFEST_VERIFY, TARGET_SELECT,
TARGET_PROBE, BLOCK_FETCH, BLOCK_VERIFY, DECOMPRESS, WRITE_BLOCK, READBACK, MBR_COMMIT, DONE), fixed `err` classes,
raw EFI_STATUS, free text only in `ctx.msg`. Sinks: UART + RAM ring; on success `\EFI\byai\install-<sid>.jsonl` on
the new ESP; on failure any writable FAT volume. MACs/serials hashed; upload opt-in only. A fault-injection build flag
generates labelled failure scenarios on purpose.

## Open decisions (Jacob)
- Where the plain-HTTP download mirror lives (bandwidth for ~1.5 GB per install).
- Who holds the manifest signing key, and where (offline).
- Rebuilding the release image as multi-block xz (same file name and format).

Plan drafted with Fable 5, claims checked against the tree and hardware by Claude.
