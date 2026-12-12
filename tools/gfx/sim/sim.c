// sim.c - render the firmware's graphical screens on a PC, with sample data, to PPM files (see run.sh).
// Builds the very same ByaiGfxCore.c / ByaiUi.c the firmware uses.
#include <stdio.h>
#include <stdlib.h>
#include <Library/ByaiUi.h>

static BYAI_SURFACE S;
static BYAI_UI_CHROME C = { "Radxa Cubie A7A", "v1.3.0-beta.1", NULL, 0, 0, NULL };

static void save(const char *dir, const char *name) {
  char p[512]; snprintf(p, sizeof p, "%s/%s.ppm", dir, name);
  FILE *f = fopen(p, "wb"); fprintf(f, "P6\n%d %d\n255\n", S.W, S.H);
  for (int i = 0; i < S.W * S.H; i++) { unsigned char c[3] = { S.Px[i] >> 16, S.Px[i] >> 8, S.Px[i] }; fwrite(c, 1, 3, f); }
  fclose(f);
}

int main(int argc, char **argv) {
  const char *out = argc > 1 ? argv[1] : ".";
  S.W = 1920; S.H = 1080; S.Px = malloc(S.W * S.H * 4); GfxDirtyReset(&S);
  if (argc > 2) {                                   // splash as raw RGB, 1920x1080
    FILE *f = fopen(argv[2], "rb"); UINT32 *a = malloc(1920 * 1080 * 4); unsigned char c[3];
    for (int i = 0; i < 1920 * 1080 && fread(c, 1, 3, f) == 3; i++) a[i] = c[0] << 16 | c[1] << 8 | c[2];
    fclose(f); C.Art = a; C.ArtW = 1920; C.ArtH = 1080;
  }

  static const BYAI_UI_FACT board[] = {
    { "Board", "Radxa Cubie A7A" }, { "Chip", "Allwinner A733, 8 cores" }, { "Memory", "8 GB" },
    { "Firmware", "v1.3.0-beta.1 (EDK2)" }, { "Started from", "SD card" }, { "Network", "Ethernet, Wi-Fi" },
    { "Drives", "NVMe 500.1 GB, USB 250.3 GB" }, { "Settings", "saved on the SD card" } };
  static const BYAI_UI_ITEM menu[] = {
    { "Install an OS", "Download and write an operating system to a drive", "key I",
      "Pick an operating system and a drive. The firmware downloads it, checks every block against a signed list, and writes it. No other computer is needed.", NULL, 0, 0 },
    { "Start from a drive", "Ubuntu on NVMe, SD card, USB", "key F7", "Choose which drive to start from this time.", NULL, 0, 0 },
    { "Continue starting", "Carry on with the normal start order", NULL, "Start the first operating system in the start order.", NULL, 0, 0 },
    { "Settings", "Start order, devices, Secure Boot keys", NULL, "The classic setup pages: start order, device list, boot maintenance.", NULL, 0, 0 },
    { "UEFI Shell", "Command line for diagnostics", NULL, "A command line inside the firmware, for diagnostics and scripts.", NULL, 0, 0 },
    { "Restart", NULL, NULL, "Restart the board.", NULL, 0, 0 } };
  static const BYAI_UI_HINT mh[] = { { "Up/Down", "Select" }, { "Enter", "Open" }, { "Esc", "Continue starting" } };
  UiDrawMenu(&S, &C, menu, 6, 0, board, 8, mh, 3); save(out, "1-menu");
  UiDrawMenu(&S, &C, menu, 6, 3, board, 8, mh, 3); save(out, "1b-menu-settings");

  static const BYAI_UI_FACT f1[] = { { "Download", "0.85 GB" }, { "On the drive", "5.4 GB" }, { "Desktop", "XFCE" }, { "Kernel", "Linux 6.18" }, { "Release", "r7, 11 Dec 2026" } };
  static const BYAI_UI_FACT f2[] = { { "Download", "0.92 GB" }, { "On the drive", "6.1 GB" }, { "Desktop", "GNOME" }, { "Kernel", "Linux 6.18" }, { "Release", "r7, 11 Dec 2026" } };
  static const BYAI_UI_FACT f3[] = { { "Download", "0.41 GB" }, { "On the drive", "2.6 GB" }, { "Desktop", "none (text)" }, { "Kernel", "Linux 6.18" }, { "Release", "r8" } };
  static const BYAI_UI_ITEM os[] = {
    { "Ubuntu 26.04 LTS - XFCE desktop", "Light desktop, quick on every board", "0.85 GB",
      "A light, fast desktop. The best choice for boards with 4 GB of memory or less, and the one we test most. Graphics, video, Wi-Fi, Bluetooth and KVM work out of the box.", f1, 5, 0 },
    { "Ubuntu 26.04 LTS - GNOME desktop", "The standard Ubuntu desktop", "0.92 GB",
      "The standard Ubuntu desktop, with more polish and more memory use. Best with 8 GB or more.", f2, 5, 0 },
    { "Ubuntu 26.04 LTS - Server", "No desktop: SSH, containers, virtual machines", "0.41 GB",
      "No desktop. Starts quickly, uses little memory, and is ready for SSH, containers and KVM virtual machines.", f3, 5, 0 },
    { "Debian 13 - XFCE desktop", "Coming soon", NULL, "Not available yet.", NULL, 0, 1 } };
  static const BYAI_UI_HINT ph[] = { { "Up/Down", "Select" }, { "Enter", "Choose" }, { "1-9", "Choose by number" }, { "Esc", "Back" } };
  UiDrawPicker(&S, &C, BYAI_UI_STEP_OS, "Choose an operating system", "List verified: serial 8, issued 2026-12-12, key 5f3a9c1e77b0d2a4", os, 4, 0, NULL, "Orange Pi 4 Pro: this firmware stays on v0.6.5 until a test board arrives. Testers welcome at by-ai-for-ai.com.", ph, 4); save(out, "2-os");
  UiDrawPicker(&S, &C, BYAI_UI_STEP_OS, "Choose an operating system", "List verified: serial 8, issued 2026-12-12, key 5f3a9c1e77b0d2a4", os, 4, 2, "3", NULL, ph, 4); save(out, "2b-os-server");

  {
    static const CHAR8 *const tabs[] = { "Ubuntu", "Debian", "OpenWrt", "Android", "Gaming", "More" };
    static const BYAI_UI_HINT th[] = { { "Left/Right", "Family" }, { "Up/Down", "Select" }, { "Enter", "Choose" }, { "Esc", "Back" } };
    static const BYAI_UI_FACT r1[] = { { "Download", "1.9 GB" }, { "On the drive", "8.0 GB" }, { "Based on", "Linux 6.18, RetroArch" }, { "Controllers", "USB and Bluetooth" } };
    static const BYAI_UI_FACT r2[] = { { "Download", "0.6 GB" }, { "On the drive", "2.0 GB" }, { "Based on", "Linux 6.18" } };
    static const BYAI_UI_ITEM retro[] = {
      { "Batocera Linux", "Console and arcade emulation, ready for a TV", "1.9 GB", "Starts straight into a game library made for a TV and a controller. Add your own game files over the network or from a USB drive.", r1, 4, 0 },
      { "RetroPie", "Coming soon", NULL, "Not available for this board yet.", NULL, 0, 1 },
      { "Lakka", "Coming soon", NULL, "Not available for this board yet.", NULL, 0, 1 } };
    UiDrawCatalog(&S, &C, BYAI_UI_STEP_OS, "Choose an operating system", "List verified: serial 9, issued 2026-12-20, key 5f3a9c1e77b0d2a4", tabs, 6, 0, os, 3, 0, NULL, NULL, th, 4); save(out, "8-catalog-ubuntu");
    UiDrawCatalog(&S, &C, BYAI_UI_STEP_OS, "Choose an operating system", "List verified: serial 9, issued 2026-12-20, key 5f3a9c1e77b0d2a4", tabs, 6, 4, retro, 3, 0, NULL, NULL, th, 4); save(out, "8b-catalog-gaming");
  }

  static const BYAI_UI_FACT d1[] = { { "Size", "500.1 GB" }, { "Connection", "NVMe (PCIe)" }, { "Now on it", "partitions, disk ID 5c1e09aa" }, { "Path", "PciRoot(0x0)/Pci(0x0,0x0)/NVMe(0x1,...)" } };
  static const BYAI_UI_FACT d2[] = { { "Size", "250.3 GB" }, { "Connection", "USB" }, { "Now on it", "partitions, disk ID 9a7730b2" }, { "Path", "VenHw(...)/USB(0x0,0x0)" } };
  static const BYAI_UI_FACT d3[] = { { "Size", "63.9 GB" }, { "Connection", "SD card" }, { "Why not", "this card starts the board" } };
  static const BYAI_UI_ITEM dr[] = {
    { "SanDisk GX 7100", "NVMe drive", "500.1 GB", "Everything on this drive will be erased.", d1, 4, 0 },
    { "USB drive", "USB", "250.3 GB", "Everything on this drive will be erased.", d2, 4, 0 },
    { "SD card", "holds the board firmware", "63.9 GB", "This card starts the board, so the installer will not write to it.", d3, 3, 1 } };
  static const BYAI_UI_HINT dh[] = { { "Up/Down", "Select" }, { "Enter", "Choose" }, { "R", "Look again" }, { "Esc", "Back" } };
  UiDrawPicker(&S, &C, BYAI_UI_STEP_STORAGE, "Choose storage", "Ubuntu 26.04 LTS - XFCE desktop needs 5.4 GB", dr, 3, 0, NULL, NULL, dh, 4); save(out, "3-storage");

  static const BYAI_UI_HINT ch[] = { { "Enter", "Erase and install" }, { "Esc", "Cancel" } };
  UiDrawConfirm(&S, &C, "SanDisk GX 7100, 500.1 GB (NVMe)", "PciRoot(0x0)/Pci(0x0,0x0)/NVMe(0x1,00-1B-44-8B-4A-33-1D-0A)   disk ID now 5c1e09aa", "Ubuntu 26.04 LTS - XFCE desktop", NULL, "ERA", ch, 2); save(out, "4-confirm");

  static const BYAI_UI_FACT pf[] = { { "Downloaded", "412 of 868 MB" }, { "Written", "2.6 of 5.4 GB" }, { "Speed", "11.3 MB/s" }, { "Time left", "about 3 min 20 s" }, { "Blocks verified", "114 of 240" } };
  UiDrawProgress(&S, &C, "Installing Ubuntu 26.04 LTS - XFCE desktop", "Downloading, checking and writing", 475, pf, 5, "Keep the power on. The drive reads as blank until the last step.", 1); save(out, "5-progress");
  UiDrawProgress(&S, &C, "Installing Ubuntu 26.04 LTS - XFCE desktop", "Reading the drive back to check it", 930, pf, 5, "Keep the power on. The drive reads as blank until the last step.", 1); save(out, "5b-progress-93");

  static BYAI_UI_LINE cl[] = { { "Wi-Fi", 1 }, { "  Looking for networks...", 0 }, { "    1. HomeNet            -48 dBm  WPA2", 6 }, { "    2. HomeNet-5G         -55 dBm  WPA2", 6 }, { "    3. Neighbour          -81 dBm  WPA2", 5 }, { "", 0 }, { "  Type the number of the network, then Enter (Esc to use a cable): 1", 0 }, { "  Password for HomeNet: ********", 0 }, { "  Joined HomeNet.", 2 }, { "  Connecting to the network...", 0 } };
  static const BYAI_UI_HINT kh[] = { { "Esc", "Back" } };
  UiDrawConsole(&S, &C, BYAI_UI_STEP_NETWORK, cl, 10, kh, 1); save(out, "6-console");

  static BYAI_UI_LINE rl[] = { { "Checked byte for byte against the signed list. It took 6 min 55 s.", 0 }, { "The install log is on the drive in \\EFI\\byai\\install-1f3c.jsonl.", 5 } };
  static const BYAI_UI_HINT rh[] = { { "Any key", "Restart the board" } };
  UiDrawResult(&S, &C, 1, "Ubuntu 26.04 LTS - XFCE desktop is installed on SanDisk GX 7100", rl, 2, rh, 1); save(out, "7-done");
  static BYAI_UI_LINE fl[] = { { "The drive was left without a partition table, so it will not try to start.", 0 }, { "The log on the serial port says which step failed.", 5 } };
  static const BYAI_UI_HINT fh[] = { { "Any key", "Back to the menu" } };
  UiDrawResult(&S, &C, 0, "The install did not complete", fl, 2, fh, 1); save(out, "7b-failed");
  {                                                 // Wi-Fi and network settings (designs)
    static const BYAI_UI_FACT w1[] = { { "Signal", "-48 dBm, strong" }, { "Band", "5 GHz, channel 36" }, { "Security", "WPA2 Personal" }, { "Access point", "3c:84:6a:1f:90:2e" } };
    static const BYAI_UI_FACT w2[] = { { "Signal", "-66 dBm, good" }, { "Band", "2.4 GHz, channel 6" }, { "Security", "WPA2 Personal" }, { "Access point", "3c:84:6a:1f:90:2d" } };
    static const BYAI_UI_FACT w4[] = { { "Signal", "-71 dBm, fair" }, { "Band", "5 GHz, channel 149" }, { "Security", "WPA3 only" }, { "Access point", "b0:be:76:55:01:c4" } };
    static const BYAI_UI_ITEM wifi[] = {
      { "HomeNet-5G", "WPA2, 5 GHz", NULL, "Secured with WPA2. You type the password on the next screen.", w1, 4, 0, 0, 5 },
      { "HomeNet", "WPA2, 2.4 GHz", NULL, "Secured with WPA2. You type the password on the next screen.", w2, 4, 0, 0, 4 },
      { "CoffeeShop", "Open, 2.4 GHz", NULL, "An open network: no password, and nothing you send is private. The download is still checked against the signed list.", w2, 4, 0, 0, 3 },
      { "Office-Secure", "WPA3 only: the firmware cannot join it", NULL, "This network accepts WPA3 only. The firmware joins WPA2 and WPA2/WPA3 networks.", w4, 4, 1, 0, 3 },
      { "Neighbour", "WPA2, 2.4 GHz", NULL, "Secured with WPA2. You type the password on the next screen.", w2, 4, 0, 0, 2 } };
    static const BYAI_UI_HINT wh[] = { { "Up/Down", "Select" }, { "Enter", "Connect" }, { "R", "Scan again" }, { "A", "Advanced" }, { "Esc", "Use a cable" } };
    UiDrawPicker(&S, &C, BYAI_UI_STEP_NETWORK, "Connect to Wi-Fi", "No network cable is connected. 5 networks found.", wifi, 5, 0, NULL, NULL, wh, 5); save(out, "10-wifi-list");
    static const BYAI_UI_HINT ih[] = { { "Enter", "Connect" }, { "Tab", "Show or hide" }, { "Esc", "Back" } };
    UiDrawInput(&S, &C, BYAI_UI_STEP_NETWORK, "Connect to HomeNet-5G", "WPA2 Personal. A password has 8 to 63 characters.", "PASSWORD", "************", "", 0, "HomeNet-5G", "The password is kept only until the board restarts. It is not saved on the drive or sent anywhere.", w1, 4, ih, 3); save(out, "11-wifi-password");
    UiDrawInput(&S, &C, BYAI_UI_STEP_NETWORK, "Connect to HomeNet-5G", "WPA2 Personal. A password has 8 to 63 characters.", "PASSWORD", "hunter2-wifi", "The network did not accept that password. Check it and try again.", 4, "HomeNet-5G", "The password is kept only until the board restarts. It is not saved on the drive or sent anywhere.", w1, 4, ih, 3); save(out, "11b-wifi-wrong-password");
    static const BYAI_UI_FACT cf[] = { { "Network", "HomeNet-5G (Wi-Fi)" }, { "Signal", "-48 dBm, strong" }, { "Address", "192.168.0.57, from the router" }, { "Router", "192.168.0.1" }, { "Name server", "192.168.0.1" }, { "Board address", "02:00:a7:33:5e:10" }, { "Mirror", "reached in 38 ms" } };
    static const BYAI_UI_FIELD af[] = {
      { "Addressing", "Manual", "Left/Right", 0 },
      { "Address", "192.168.0.57", NULL, 0 },
      { "Netmask", "255.255.255.0", "/24", 0 },
      { "Router", "192.168.0.1", NULL, 0 },
      { "Name server", "1.1.1.1", NULL, 0 } };
    static const BYAI_UI_FIELD df[] = {
      { "Addressing", "Automatic (DHCP)", "Left/Right", 0 },
      { "Address", "192.168.0.57", NULL, 1 },
      { "Netmask", "255.255.255.0", "/24", 1 },
      { "Router", "192.168.0.1", NULL, 1 },
      { "Name server", "192.168.0.1", NULL, 1 } };
    static const BYAI_UI_HINT fh[] = { { "Up/Down", "Field" }, { "Left/Right", "Change" }, { "Enter", "Apply" }, { "Esc", "Back" } };
    UiDrawForm(&S, &C, BYAI_UI_STEP_NETWORK, "Network settings", "Connected to HomeNet-5G. The address came from the router.", df, 5, 0, "This connection", "Everything is working. Press Enter to carry on, or switch Addressing to Manual to set a fixed address.", cf, 7, fh, 4); save(out, "12-network-connected");
    UiDrawForm(&S, &C, BYAI_UI_STEP_NETWORK, "Network settings", "Manual addressing: used until the board restarts.", af, 5, 1, "This connection", "For networks without DHCP. All four values are needed. They apply to the cable or the Wi-Fi link in use now.", cf, 7, fh, 4); save(out, "13-network-manual");
  }

  if (C.Art != NULL) {                              // the opening transition, a few frames of it
    int far = S.W / 2 + S.H / 2 + 160; char name[32];
    GfxBackdrop(&S, C.Art, 1920, 1080, 256);
    for (int i = 1; i <= 16; i++) {
      int r = 70 + (int)((long long)(far - 70) * i * i * i / 4096);
      GfxBloom(&S, C.Art, 1920, 1080, S.W / 2, S.H / 2 + 23, r, r / 2 + 30);
      if (i == 6 || i == 10 || i == 13) { snprintf(name, sizeof name, "9-intro-%02d", i); save(out, name); }
    }
    UINT32 *fin = malloc(S.W * S.H * 4);
    UiDrawMenu(&S, &C, menu, 6, 0, board, 8, mh, 3); memcpy(fin, S.Px, S.W * S.H * 4);
    GfxFade(&S, NULL, fin, 256 * 4 / 10); save(out, "9-intro-fade-4");
  }
  return 0;
}
