Your games go here.

This image ships no games and no BIOS files, and it downloads none. Copy your own:

  * over the network:  sftp  <login>@<board name>.local   then   cd /home/retro/roms
    (the login is the one printed on the console at first start; it belongs to the "retro" group and may write here)
  * or leave them on a USB stick: it appears in RetroArch under  Load Content -> /media/usb-...

Make one folder per console: nes, snes, gb, gbc, gba, nds, vb, ws, wsc. Each time RetroArch starts, every such folder
becomes a list in the menu (one per console, games by name, the right core already chosen). After copying new games,
quit RetroArch from its menu; it comes straight back with the lists updated. Games elsewhere still work through
Load Content.
BIOS files, for the few cores that want one, go in /home/retro/bios.

The cores in this image and their licences are listed in /usr/share/doc/a733-retro/CORES.txt
