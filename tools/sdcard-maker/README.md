# a733-make-card: SD cards for the Orange Pi Zero 3W and Radxa Cubie A7A

These two boards keep their firmware on the SD card (there is no SPI flash to hold it on the Zero 3W, and the
A7A boots from SD by default). `a733-make-card` builds one card that holds both the edk2-a733 UEFI firmware and the
edk2-a733 Ubuntu image.

edk2-a733 ships **no vendor binaries**. The first-stage loader (boot0), Arm Trusted Firmware and the SCP firmware
come from the board maker's **own image, which you download yourself**. The tool checks that image against a pinned
SHA-256, takes boot0 and the boot package out of it, and swaps edk2-a733 into the boot package's `u-boot` slot. It
first rebuilds the vendor package byte for byte as a check (Gate A), then parses the result back (Gate B). Nothing
is written unless both pass.

On the Zero 3W it also copies the Wi-Fi/Bluetooth firmware (AIC8800) out of the vendor image onto the card. The
Zero 3W has no Ethernet, so the Ubuntu image could not download it. Every file is checked against a pinned SHA-256.

## What you need

| | Orange Pi Zero 3W | Radxa Cubie A7A |
|---|---|---|
| Vendor image (raw `.img`, decompress first) | [Orange Pi Zero 3W 1.0.2](http://www.orangepi.org/html/hardWare/computerAndMicrocontrollers/service-and-support/Orange-Pi-Zero-3W.html): `Orangepizero3w_1.0.2_ubuntu_jammy_desktop_xfce_linux6.6.98.img` or `..._debian_trixie_...img` | [Radxa rsdk-t8](https://github.com/radxa-build/radxa-cubie-a7a/releases/tag/rsdk-t8): `radxa-cubie-a7a_bullseye_kde_t8.output_512.img` |
| Firmware | `edk2-a733-orangepi-zero3w-<version>.fd` | `edk2-a733-cubie-a7a-<version>.fd` |
| OS image | `ubuntu-26.04-a733-edk2-xfce.img` (decompressed) | same |

Python 3. For the Zero 3W Wi-Fi firmware copy: `debugfs` (e2fsprogs) and `mtools`
(`sudo apt install e2fsprogs mtools`). Keep `mkpackage.py` next to `a733-make-card` (or run it from a clone of
this repository).

## Use

    # write a card image file (no root needed)
    ./a733-make-card --board orangepi-zero3w \
        --vendor-image Orangepizero3w_1.0.2_ubuntu_jammy_desktop_xfce_linux6.6.98.img \
        --firmware edk2-a733-orangepi-zero3w-v0.7.0-beta.1.fd \
        --os-image ubuntu-26.04-a733-edk2-xfce.img --out zero3w-card.img

    # or write straight to a card (removable/USB/SD devices only; the whole card is read back afterwards)
    sudo ./a733-make-card --board cubie-a7a \
        --vendor-image radxa-cubie-a7a_bullseye_kde_t8.output_512.img \
        --firmware edk2-a733-cubie-a7a-v0.7.0-beta.1.fd \
        --os-image ubuntu-26.04-a733-edk2-xfce.img --write /dev/sdX

A card image file can also be written with balenaEtcher or Raspberry Pi Imager.

Unpacking the downloads: Orange Pi ships `.7z` archives (`7z x Orangepizero3w_1.0.2_..._linux6.6.98.7z`, from the
`p7zip-full` or `7zip` package), Radxa ships `.img.xz` (`xz -dk radxa-cubie-a7a_..._output_512.img.xz`), and the
edk2-a733 OS image is `.img.xz` too. The tool needs the raw `.img` files.

The tool refuses: a vendor image it was not tested with, a GPT OS image (the firmware needs sectors 1-65535), an
unpatched firmware file, and any target that is not a removable, USB or SD device.

Copyright (c) 2026, by-ai-for-ai. BSD-2-Clause-Patent.
