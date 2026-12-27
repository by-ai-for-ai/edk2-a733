#!/bin/bash
# setup-in-chroot.sh - run by build-ubuntu-image.sh inside the retro image's root filesystem (step 3b).
#   LOGIN               the image's administrator login (ubuntu / debian)
#   CORES               emulator core packages to install (scripts/image/retro/cores.conf + RETRO_EXTRA_CORES)
#   RETRO_LICENCE_GATE  1 (default): stop if a core does not come from the distribution's free-software archive
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
apt-get update -q

echo "-- licence gate"
# A package's archive component is the first part of its Section field when it is not "main":
# "non-free/games", "contrib/games", "multiverse/games", "restricted/...". Ubuntu's "universe" is free software too.
fail=0
for p in $CORES; do
  sec=$(apt-cache show --no-all-versions "$p" 2>/dev/null | awk '/^Section:/ {print $2; exit}')
  [ -n "$sec" ] || { echo "   $p: no such package in this distribution's archive"; fail=1; continue; }
  case $sec in
    non-free*|contrib/*|multiverse/*|restricted/*)
      if [ "$RETRO_LICENCE_GATE" = 1 ]; then echo "   $p: REFUSED, section $sec is not the free-software archive"; fail=1
      else echo "   $p: section $sec (licence gate is off: the fork's choice)"; fi ;;
    *) echo "   $p: ok ($sec)" ;;
  esac
done
[ $fail = 0 ] || { echo "licence gate: stopping. See scripts/image/retro/cores.conf"; exit 1; }
apt-get install -y --no-install-recommends $CORES

echo "-- libraries of this image's Mesa"
# The Mesa in /usr/local was built against this release's libraries, but a system without a desktop does not have
# all of them installed (LLVM above all). Find what is missing instead of naming a version here.
check() { for f in /usr/local/lib/aarch64-linux-gnu/libvulkan_powervr_mesa.so /usr/local/lib/aarch64-linux-gnu/libEGL_mesa.so.0 \
                   /usr/local/lib/aarch64-linux-gnu/libgbm.so.1 /usr/local/lib/aarch64-linux-gnu/libgallium-*.so; do
            [ -e "$f" ] && ldd "$f" 2>/dev/null | awk -v f="$f" '/not found/ {print $1}'; done | sort -u; }
ldconfig
missing=$(check)
for so in $missing; do
  case $so in
    libLLVM.so.*|libLLVM-*.so*) v=$(echo "$so" | sed -E 's/^libLLVM(\.so\.|-)([0-9]+).*/\2/'); echo "   $so -> libllvm$v"; apt-get install -y "libllvm$v" ;;
    *) echo "   $so: missing, and no package is known for it here" ;;
  esac
done
ldconfig
missing=$(check)
[ -z "$missing" ] || { echo "Mesa libraries still missing: $missing"; exit 1; }
echo "   all found"
ldd "$(command -v retroarch)" | grep 'not found' && { echo "retroarch: missing libraries"; exit 1; } || true
ldd "$(command -v cage)" | grep 'not found' && { echo "cage: missing libraries"; exit 1; } || true

echo "-- kiosk user and folders"
# "retro" runs the kiosk and has no password: nobody logs in as it. The administrator login can write the game folders.
id retro >/dev/null 2>&1 || useradd -m -s /bin/bash -G audio,video,render,input retro
passwd -l retro >/dev/null
usermod -aG retro "$LOGIN"
chmod 755 /home/retro
for d in roms bios saves states screenshots; do install -d -o retro -g retro -m 2775 /home/retro/$d; done
install -o retro -g retro -m 644 /etc/a733-retro/README-roms.txt /home/retro/roms/README.txt
install -d -m 755 /media

echo "-- A733 Arcade (the console's own front end)"
# Built here from the source the image builder put in /usr/local/src/a733-arcade (it stays in the image: BSD-2-Clause-
# Patent, a few hundred lines). The compiler and the SDL headers are needed only for these few seconds, so exactly the
# packages this step adds are removed again; "apt autoremove" is not used, it could take more than this step brought.
SRC=/usr/local/src/a733-arcade
if [ -d $SRC/tools/arcade ]; then
  apt-get install -y --no-install-recommends libsdl2-2.0-0 libegl1 libgles2      # what the program needs to run
  dpkg-query -W -f='${Package}\n' | sort > /tmp/pkgs.before
  apt-get install -y --no-install-recommends gcc libc6-dev make pkg-config libsdl2-dev
  make -C $SRC/tools/arcade a733-arcade
  install -m 755 $SRC/tools/arcade/a733-arcade /usr/local/bin/a733-arcade
  make -C $SRC/tools/arcade clean
  dpkg-query -W -f='${Package}\n' | sort > /tmp/pkgs.after
  apt-get purge -y $(comm -13 /tmp/pkgs.before /tmp/pkgs.after)
  rm -f /tmp/pkgs.before /tmp/pkgs.after
  ldd /usr/local/bin/a733-arcade | grep 'not found' && { echo "a733-arcade: missing libraries"; exit 1; } || true
  for l in libEGL.so.1 libGLESv2.so.2; do ldconfig -p | grep -q "$l" || { echo "a733-arcade: $l is gone after the clean-up"; exit 1; }; done
  echo "   a733-arcade $(sed -n 's/.*A733_ARCADE_VERSION *"\(.*\)".*/\1/p' $SRC/tools/arcade/arcade.h) installed"
else
  echo "   no source in $SRC: the kiosk starts RetroArch's own menu"
fi

echo "-- what is in this image"
D=/usr/share/doc/a733-retro; install -d $D
{ echo "Emulator cores in this image, from $(. /etc/os-release; echo "$PRETTY_NAME")'s package archive."
  echo "Each package's full licence text is in /usr/share/doc/<package>/copyright."
  echo "No BIOS files and no games are included, and the image downloads none."
  echo
  printf '%-36s %-22s %-18s %s\n' PACKAGE VERSION SECTION SYSTEM
  for p in $CORES; do
    sys=$(awk -F'|' -v p="$p" '{gsub(/^ +| +$/,"",$1)} $1==p {gsub(/^ +| +$/,"",$2); print $2}' /etc/a733-retro/cores.conf)
    printf '%-36s %-22s %-18s %s\n' "$p" "$(dpkg-query -W -f='${Version}' "$p")" "$(dpkg-query -W -f='${Section}' "$p")" "${sys:-added by the builder}"
  done
  echo
  echo "RetroArch $(dpkg-query -W -f='${Version}' retroarch) (GPL-3.0-or-later), cage $(dpkg-query -W -f='${Version}' cage) (MIT)."
  echo "Controller profiles: libretro/retroarch-joypad-autoconfig (MIT), /usr/local/share/a733-retro/autoconfig/COPYING."
  [ -x /usr/local/bin/a733-arcade ] && echo "A733 Arcade front end (BSD-2-Clause-Patent), source in /usr/local/src/a733-arcade."
} > $D/CORES.txt
cat $D/CORES.txt

systemctl enable a733-retro.service
systemctl disable getty@tty1.service 2>/dev/null || true
apt-get clean; rm -rf /var/lib/apt/lists/*
