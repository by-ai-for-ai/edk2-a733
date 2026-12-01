# GPU acceleration on Linux 6.18 (Orange Pi 4 Pro, Imagination BXM-4-64)

Status 2026-12-01, tested on hardware (Linux 6.18.65 from by-ai-for-ai/linux-a733, Ubuntu 26.04 GNOME):

| Layer | Status |
|---|---|
| Kernel `powervr` driver + firmware `rogue_36.56.104.183_v1.fw` | binds at boot, `/dev/dri/renderD128` |
| Vulkan 1.2 (Mesa 26.3.1, PowerVR open driver) | works, no environment variables |
| OpenGL 3.2 / GLES via Zink | works, "Accelerated: yes", for Wayland and X11 (Xwayland) apps |
| GNOME login screen + desktop (Wayland) | composited on the GPU, no environment variables |
| Xorg desktop (XFCE) on the GPU | still stutters (glamor re-allocates buffers every frame); stays on software |

**How:** build and install Mesa with
[linux-a733/mesa/build-mesa.sh](https://github.com/by-ai-for-ai/linux-a733/tree/main/mesa) (into `/usr/local`, next
to Ubuntu's untouched Mesa 26.0). It applies two patches (the `sunxi-drm` dril entry; BXM-4-64 conformant, Mesa MR
!46329) and also builds the Broadcom Vulkan driver: Ubuntu's 26.0 copy leaks a handle to the display device on any
non-Broadcom board, which made GDM fail with "No GPUs found" (logind EBUSY).

`build-mesa.sh` in this directory is the earlier, opt-in build into `/opt` (needs the environment variables below);
kept for reference. Earlier notes:

(2026-11-30)

| Layer | Status |
|---|---|
| Kernel `powervr` driver + firmware `rogue_36.56.104.183_v1.fw` | binds at boot, `/dev/dri/renderD128` |
| Vulkan 1.2 (Mesa >= 26.1, PowerVR open driver) | works: renders, presents on screen, no GPU faults |
| OpenGL 3.2 / GLES 3.1 via Zink | works ("Accelerated: yes") |
| Desktop (Xorg glamor) on the GPU | works with `Xorg-a733`, but app presentation through DRI3 stalls (~3-4 fps FIFO; mailbox 78 fps); **off by default** |

Ubuntu 26.04 ships Mesa 26.0.3, which predates this GPU core (support landed in Mesa 26.1; the core passes Vulkan CTS
upstream, MR !46329 marks it conformant). Until distributions ship it:

1. `build-mesa.sh` builds Mesa 26.3.1 into `/opt/mesa-26.3` (the system Mesa is untouched; remove = `rm -rf`).
2. Run apps with:

       P=/opt/mesa-26.3; export LD_LIBRARY_PATH=$P/lib/aarch64-linux-gnu \
         VK_DRIVER_FILES=$P/share/vulkan/icd.d/powervr_mesa_icd.aarch64.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 \
         MESA_VK_WSI_DEBUG=sw                    # present by CPU copy (stock Xorg has no DRI3); ~33 fps cap
       # OpenGL through Zink additionally:
       export MESA_LOADER_DRIVER_OVERRIDE=zink __GLX_VENDOR_LIBRARY_NAME=mesa LIBGL_KOPPER_DRI2=1

3. GPU-accelerated Xorg (experimental): install `Xorg-a733` to `/usr/local/bin` and add
   `[Seat:*]\nxserver-command=/usr/local/bin/Xorg-a733` to `/etc/lightdm/lightdm.conf.d/60-a733-xorg.conf`. glamor then
   runs on the PowerVR GPU through kmsro + zink and DRI3 is enabled; apps then need no `MESA_VK_WSI_DEBUG=sw`, but
   FIFO presentation stalls (open issue: vblank delivery measured fine at 60 Hz, mailbox mode runs at 78 fps, so the
   wait is in Present-complete handling between the GPU client and glamor).
   Root cause found (strace of Xorg during FIFO presentation): glamor-on-zink allocates GPU buffers continuously -
   ~700 `DRM_IOCTL_PVR_CREATE_BO` in 8 s at ~30 ms each, with matching VM map/unmap and GEM close churn, i.e. ~20
   allocations per frame. Sync ioctls are numerous but fast. Next: find why zink does not reuse buffers on pvr, and
   why pvr buffer creation costs ~30 ms (likely synchronous zeroing).

`vk-present-probe.c`: minimal xcb + Vulkan swapchain test that prints every VkResult and the presented frame rate
(`gcc -O1 -o probe vk-present-probe.c -lvulkan -lxcb -lm`).
