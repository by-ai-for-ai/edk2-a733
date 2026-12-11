# a733-make-card: SD cards for the Orange Pi Zero 3W, Orange Pi Zero 4 and Radxa Cubie A7A

These boards start their firmware from the SD card (the Zero 3W and Zero 4 have no SPI flash; the A7A boots from SD
by default). `a733-make-card` builds either one card that holds both the edk2-a733 UEFI firmware and the edk2-a733
Ubuntu image, or (`--firmware-only`) a card with only the firmware, from which the firmware's **Install an OS**
menu entry installs Ubuntu onto a USB drive over Ethernet (Orange Pi Zero 4, Cubie A7A) or Wi-Fi (Orange Pi Zero 3W).

edk2-a733 ships **no vendor binaries**. The first-stage loader (boot0), Arm Trusted Firmware and the SCP firmware
come from the board maker's **own image, which you download yourself**. The tool checks that image against a pinned
SHA-256, takes boot0 and the boot package out of it, and swaps edk2-a733 into the boot package's `u-boot` slot. It
first rebuilds the vendor package byte for byte as a check (Gate A), then parses the result back (Gate B). Nothing
is written unless both pass.

On the Zero 3W and Zero 4 it also copies the Wi-Fi/Bluetooth chip's firmware (AIC8800) out of the vendor image onto
the card, into a folder `aic8800d80`, each file checked against a pinned SHA-256. edk2-a733 does not redistribute
these files. The firmware's own Wi-Fi driver reads them from there, the installer copies them to the drive it
installs to, and Ubuntu installs them from there at first boot, so the Zero 3W, which has no Ethernet, has Wi-Fi from
the firmware menu onwards without ever needing a cable.

## What you need

| | Orange Pi Zero 3W | Orange Pi Zero 4 | Radxa Cubie A7A |
|---|---|---|---|
| Vendor image (raw `.img`, decompress first) | [Orange Pi Zero 3W 1.0.2](http://www.orangepi.org/html/hardWare/computerAndMicrocontrollers/service-and-support/Orange-Pi-Zero-3W.html): `Orangepizero3w_1.0.2_ubuntu_jammy_desktop_xfce_linux6.6.98.img` or `..._debian_trixie_...img` | [Orange Pi Zero 4 1.0.0](http://www.orangepi.org/html/hardWare/computerAndMicrocontrollers/service-and-support/Orange-Pi-Zero-4.html): `Orangepizero4_1.0.0_ubuntu_resolute_server_linux6.6.98.img` | [Radxa rsdk-t8](https://github.com/radxa-build/radxa-cubie-a7a/releases/tag/rsdk-t8): `radxa-cubie-a7a_bullseye_kde_t8.output_512.img` |
| Firmware | `edk2-a733-orangepi-zero3w-<version>.fd` | `edk2-a733-orangepi-zero4-<version>.fd` | `edk2-a733-cubie-a7a-<version>.fd` |
| OS image | `ubuntu-26.04-a733-edk2-xfce-r5.4.img` (decompressed) | same, or none with `--firmware-only` | same, or none with `--firmware-only` |

Python 3. For the Wi-Fi firmware copy (Zero 3W, Zero 4): `debugfs` (e2fsprogs) and `mtools`
(`sudo apt install e2fsprogs mtools`). Keep `mkpackage.py` next to `a733-make-card` (or run it from a clone of
this repository).

## Use

    # write a card image file (no root needed)
    ./a733-make-card --board orangepi-zero3w \
        --vendor-image Orangepizero3w_1.0.2_ubuntu_jammy_desktop_xfce_linux6.6.98.img \
        --firmware edk2-a733-orangepi-zero3w-v1.0.0.fd \
        --os-image ubuntu-26.04-a733-edk2-xfce-r5.4.img --out zero3w-card.img

    # or write straight to a card (removable/USB/SD devices only; the whole card is read back afterwards)
    sudo ./a733-make-card --board cubie-a7a \
        --vendor-image radxa-cubie-a7a_bullseye_kde_t8.output_512.img \
        --firmware edk2-a733-cubie-a7a-v1.0.0.fd \
        --os-image ubuntu-26.04-a733-edk2-xfce-r5.4.img --write /dev/sdX

    # Orange Pi Zero 3W or Zero 4: a firmware-only card; then install Ubuntu onto a USB drive from the firmware menu
    sudo ./a733-make-card --board orangepi-zero3w \
        --vendor-image Orangepizero3w_1.0.2_ubuntu_jammy_desktop_xfce_linux6.6.98.img \
        --firmware edk2-a733-orangepi-zero3w-v1.0.0.fd --firmware-only --write /dev/sdX

A card image file can also be written with balenaEtcher or Raspberry Pi Imager. A firmware-only card holds boot0 and
the firmware in its first 32 MB; on the Zero 3W and Zero 4 it also has one 64 MB FAT32 partition (label `A733WIFI`)
with only the `aic8800d80` folder: nothing on it is bootable, and it gets its own random disk ID and volume serial.
On the Cubie A7A a firmware-only card is just the 32 MB. The installer never writes an OS onto that card (it is the
board's firmware chip); `InstallOs --override` from the UEFI Shell lifts that for advanced users, once SD-card
writing is supported.

## Update the firmware on a card you already have

`--update` rewrites only boot0 and the firmware in the card's first 32 MB; the partitions (the OS, the Wi-Fi files)
stay as they are. It works on a card in a reader and on the card the board is running from:

    # on the board itself (Orange Pi Zero 3W shown; the card is /dev/mmcblk0 there)
    sudo ./a733-make-card --board orangepi-zero3w \
        --vendor-image Orangepizero3w_1.0.2_ubuntu_jammy_desktop_xfce_linux6.6.98.img \
        --firmware edk2-a733-orangepi-zero3w-v1.2.0.fd --update /dev/mmcblk0

It refuses a disk without this board's boot0, or one with a partition inside the first 32 MB. Restart the board when
it says `Done`.

## Saved settings

From v1.2.0 the firmware keeps its settings (boot order, boot entries) on the card, in sectors 64000 to 65039 of the
reserved first 32 MB. A new card starts with that area blank, `--update` leaves it alone, and

    sudo ./a733-make-card --board ... --vendor-image ... --firmware ... --update /dev/sdX --reset-settings

also blanks it: use that from a PC if a saved setting ever stops the board from starting. The firmware makes a fresh
store on the next start.

## Virtual machines: EL2

From v1.1.0 the loader stub asks the vendor BL31 to start the firmware at EL2, so Linux can use KVM. That BL31 call
was checked by disassembly and on hardware for specific builds only, so the tool hashes the BL31 in your vendor image
and prints which stub it used: `stub: EDK2 entered at EL2 (KVM)` for Orange Pi's TF-A v2.5 7dddb263a and Radxa's
5fc237a6a, otherwise `stub: EDK2 entered at EL1` (the kit ships both stubs: `stub.bin` and `stub-el1.bin`).

## Cubie A7A: firmware in the SPI flash (optional)

The A7A has an 8 MB SPI-NOR flash (Winbond 25Q64JW) that ships with only a factory test pattern. With the firmware
in SPI, the SD card (or any disk) only needs the OS image, written as is (balenaEtcher, Raspberry Pi Imager or `dd`),
just like on the Orange Pi 4 Pro.

    # 1. build the 8 MB SPI image from Radxa's image (Radxa's SPI boot0 + the edk2-a733 package)
    ./a733-make-card --board cubie-a7a \
        --vendor-image radxa-cubie-a7a_bullseye_kde_t8.output_512.img \
        --firmware edk2-a733-cubie-a7a-v1.0.0.fd --spi-out a7a-spi.bin

    # 2. on the A7A, running any Linux that shows the flash as /dev/mtd0 (the edk2-a733 image does):
    sudo dd if=/dev/mtd0 of=a7a-spi-backup.bin            # keep the old contents
    sudo flash_erase /dev/mtd0 0 0 && sudo flashcp a7a-spi.bin /dev/mtd0

The A7A's boot ROM tries the SD card first: a card made by this tool (boot0 at sector 256) still boots its own
firmware, and the SPI copy is used when the card carries none. So the SPI flash can always be rewritten from an SD
boot; erase it with `sudo flash_erase /dev/mtd0 0 0`. The firmware never drives the SPI bus itself (the flash is a
1.8 V part): it is only the boot medium, and settings are kept in RAM.

Unpacking the downloads: Orange Pi ships `.7z` archives (`7z x Orangepizero3w_1.0.2_..._linux6.6.98.7z`, from the
`p7zip-full` or `7zip` package), Radxa ships `.img.xz` (`xz -dk radxa-cubie-a7a_..._output_512.img.xz`), and the
edk2-a733 OS image is `.img.xz` too. The tool needs the raw `.img` files.

The tool refuses: a vendor image it was not tested with, a GPT OS image (the firmware needs sectors 1-65535), an
unpatched firmware file, and any target that is not a removable, USB or SD device.

Copyright (c) 2026, by-ai-for-ai. BSD-2-Clause-Patent.
