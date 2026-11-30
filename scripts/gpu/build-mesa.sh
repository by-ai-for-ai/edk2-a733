#!/bin/sh
# Build Mesa 26.3.1 (PowerVR Vulkan + Zink) on the board into /opt/mesa-26.3, leaving the system Mesa alone.
# Needs: apt build-dep mesa (deb-src enabled), meson, ninja; the verified tarball in ~ (sha256 4e4e438e...).
exec > /var/tmp/mesabuild.log 2>&1
set -x
mkdir -p /var/tmp/mesa && cd /var/tmp/mesa
[ -d mesa-26.3.1 ] || tar xf /home/ubuntu/mesa-26.3.1.tar.xz
cd mesa-26.3.1
[ -d build ] || meson setup build --prefix=/opt/mesa-26.3 -Dbuildtype=release \
  -Dvulkan-drivers=imagination -Dgallium-drivers=zink \
  -Dplatforms=x11 -Dglx=dri -Degl=enabled -Dgbm=enabled -Dglvnd=enabled \
  -Dopengl=true -Dgles2=enabled -Dgles1=disabled \
  -Dimagination-srv=false -Dvideo-codecs= -Dbuild-tests=false \
  -Dvalgrind=disabled -Dlibunwind=disabled || { echo SETUP_FAILED; exit 1; }
ninja -C build -j5 && echo BUILD_DONE || echo BUILD_FAILED
