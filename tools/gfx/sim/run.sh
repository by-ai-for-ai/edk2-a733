#!/bin/sh
# run.sh <out-dir> [splash.bmp] : build the simulator and write each screen as a PNG into <out-dir>.
set -e
here=$(cd "$(dirname "$0")" && pwd); pkg=$here/../../../Silicon/Allwinner/A733Pkg; lib=$pkg/Library/ByaiGfxLib
out=${1:?out dir}; mkdir -p "$out"
[ -n "$2" ] && convert "$2" -depth 8 "rgb:$out/splash.rgb"
cc -O2 -DBYAI_HOST -I"$pkg/Include" -o "$out/sim" "$here/sim.c" "$lib/ByaiGfxCore.c" "$lib/ByaiUi.c" "$lib"/Fonts/Font*.c
if [ -n "$2" ]; then "$out/sim" "$out" "$out/splash.rgb"; else "$out/sim" "$out"; fi
for f in "$out"/*.ppm; do convert "$f" "${f%.ppm}.png"; done
ls "$out"/*.png
