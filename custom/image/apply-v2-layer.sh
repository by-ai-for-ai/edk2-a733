#!/bin/bash
# Orange Pi 4 Pro: apply the V2 layer (kernel 6.18 with the PCIe cold-start patch, config of the NVMe system, boot arguments of the NVMe system,
# no hardware watchdog in systemd) onto an edk2-a733 Ubuntu r7 image whose ESP and root are mounted.
# usage: apply-v2-layer.sh ESP_MOUNT ROOT_MOUNT LINUX_A733_WORK_DIR [AIC8800D80_FIRMWARE_DIR]
# The firmware directory holds the files and hashes of a733-wifi-firmware (SHA256SUMS + hciattach_opi_arm64); default: firmware-aic8800d80 next to this repository.
# Run as root. Every file it replaces is kept once as <name>.r7. Idempotent.
set -euo pipefail
ESP=$1; ROOT=$2; W=$3
FW=${4:-$(cd "$(dirname "$0")/../../.." && pwd)/firmware-aic8800d80}
KREL=$(cat "$W/out/include/config/kernel.release")
IMG=$W/out/arch/arm64/boot/Image
MODS=$W/modules/lib/modules/$KREL
[ -f "$IMG" ] && [ -d "$MODS" ] && [ -f "$ESP/EFI/BOOT/grub.cfg" ] && [ -d "$ROOT/lib/modules" ] || { echo "inputs missing"; exit 1; }
keep() { [ -e "$1.r7" ] || cp -a "$1" "$1.r7"; }

# 1. kernel and DTBs
keep "$ESP/vmlinuz-618"; install -m 0644 "$IMG" "$ESP/vmlinuz-618"
for d in "$W"/out/arch/arm64/boot/dts/allwinner/sun60i-a733-*.dtb; do
  b=$(basename "$d"); [ -f "$ESP/dtb/$b" ] && keep "$ESP/dtb/$b"; install -m 0644 "$d" "$ESP/dtb/$b"
done

# 2. modules (kernel tree and out-of-tree AIC8800), depmod for the target tree
rm -rf "$ROOT/lib/modules/$KREL"; mkdir -p "$ROOT/lib/modules"
cp -a "$MODS" "$ROOT/lib/modules/$KREL"
depmod -b "$ROOT" -a "$KREL"

# 3. boot arguments of the NVMe system (armbianEnv extraargs + swiotlb + usb quirks); panic=5 stays out
G=$ESP/EFI/BOOT/grub.cfg; keep "$G"
if ! grep -q 'a733-v2-args' "$G"; then
  sed -i 's/ quiet splash plymouth.ignore-serial-consoles/ quiet splash plymouth.ignore-serial-consoles no_console_suspend rootdelay=1 cma=512M coherent_pool=2M swiotlb=65536 usb-storage.quirks=0x2537:0x1066:u,0x2537:0x1068:u # a733-v2-args/' "$G"
  # the trailing comment must not land inside the quoted string: move it to its own line
  sed -i 's/ # a733-v2-args"/"\n# a733-v2-args: boot arguments of the Orange Pi 4 Pro system that boots from the NVMe/' "$G"
fi

# 4. systemd: no hardware watchdog (the NVMe system runs without it; a stall during first boot reset the board)
install -d "$ROOT/etc/systemd/system.conf.d"
printf '[Manager]\n# The Orange Pi 4 Pro system that boots from the NVMe runs with the default (off). r7 sets 15 s in 60-a733-watchdog.conf.\nRuntimeWatchdogSec=off\n' \
  > "$ROOT/etc/systemd/system.conf.d/70-a733-orangepi4pro.conf"

# 5. Wi-Fi/Bluetooth firmware and hciattach_opi, verified against the hashes pinned in a733-wifi-firmware, so the first boot needs no network
( cd "$FW" && sha256sum -c --quiet SHA256SUMS ) && echo "5f0c2f7a57b75156b09185cdb0f0ee17864593af2af863cf273115c615ca8f5b  $FW/hciattach_opi_arm64" | sha256sum -c --quiet
install -d "$ROOT/usr/lib/firmware/aic8800d80" "$ESP/aic8800d80" "$ROOT/usr/local/bin"
for f in $(awk '{print $2}' "$FW/SHA256SUMS"); do
  install -m 0644 "$FW/$f" "$ROOT/usr/lib/firmware/aic8800d80/$f"
  install -m 0644 "$FW/$f" "$ESP/aic8800d80/$f"
done
install -m 0755 "$FW/hciattach_opi_arm64" "$ROOT/usr/local/bin/hciattach_opi"
install -m 0755 "$FW/hciattach_opi_arm64" "$ESP/aic8800d80/hciattach_opi_arm64"

# 6. Boot speed and login of the maintainer's board: GRUB boots at once (no 5 s wait, menu hidden), GDM logs user ubuntu in.
sed -i 's/^set timeout=5$/set timeout=0\nset timeout_style=hidden/' "$G"
python3 - "$ROOT/etc/gdm3/custom.conf" <<'PY'
import sys,re
p=sys.argv[1]; s=open(p).read()
s=re.sub(r'^\s*#?\s*AutomaticLogin(Enable)?\s*=.*\n','',s,flags=re.M)
s=s.replace('[daemon]\n','[daemon]\nAutomaticLoginEnable=true\nAutomaticLogin=ubuntu\n',1)
open(p,'w').write(s)
PY
echo "V2 layer applied: kernel $KREL"
