/** @file
  PlatformBootManagerLib for Orange Pi 4 Pro (Allwinner A733).

  Wires the serial UART as ConOut/ConIn/ErrOut, connects all controllers,
  and registers a UEFI Shell boot option from the firmware volume.

  Copyright (c) 2024-2026, carpi-os contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/A733BoardLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/BootLogoLib.h>
#include <Library/UefiLib.h>
#include <Library/ByaiGfxLib.h>
#include <Library/DebugLib.h>
#include <Library/PcdLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/SerialIo.h>
#include <Protocol/BlockIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/SimpleTextInEx.h>
#include <Guid/FileInfo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/FirmwareVolume2.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/A733TypecDp.h>
#include <Protocol/Hash2.h>
#include <Protocol/HiiFont.h>
#include <Protocol/ServiceBinding.h>
#include <Guid/SerialPortLibVendor.h>
#include <Guid/GlobalVariable.h>
#include <Guid/EventGroup.h>

#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH        SerialDxe;
  UART_DEVICE_PATH          Uart;
  VENDOR_DEVICE_PATH        TermType;
  EFI_DEVICE_PATH_PROTOCOL  End;
} PLATFORM_SERIAL_CONSOLE;
#pragma pack()

#define PLATFORM_PC_ANSI_GUID \
  { 0xe0c14753, 0xf9be, 0x11d2, { 0x9a, 0x0c, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d } }

STATIC PLATFORM_SERIAL_CONSOLE  mSerialConsole = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP,
      { (UINT8)sizeof (VENDOR_DEVICE_PATH), 0 } },
    EDKII_SERIAL_PORT_LIB_VENDOR_GUID
  },
  {
    { MESSAGING_DEVICE_PATH, MSG_UART_DP,
      { (UINT8)sizeof (UART_DEVICE_PATH), 0 } },
    0, 115200, 8, 1, 1
  },
  {
    { MESSAGING_DEVICE_PATH, MSG_VENDOR_DP,
      { (UINT8)sizeof (VENDOR_DEVICE_PATH), 0 } },
    PLATFORM_PC_ANSI_GUID
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE,
    { (UINT8)sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

//
// USB Class wildcard device path that matches any USB HID boot-protocol
// keyboard. ConPlatformDxe expands wildcard ConIn entries against every
// SimpleTextInputEx instance UsbBusDxe/UsbKbDxe instantiates, so any USB
// keyboard plugged into any port is auto-added to console input.
//
#pragma pack(1)
typedef struct {
  USB_CLASS_DEVICE_PATH     UsbClass;
  EFI_DEVICE_PATH_PROTOCOL  End;
} PLATFORM_USB_KEYBOARD;
#pragma pack()

STATIC PLATFORM_USB_KEYBOARD  mUsbKeyboard = {
  {
    { MESSAGING_DEVICE_PATH, MSG_USB_CLASS_DP,
      { (UINT8)sizeof (USB_CLASS_DEVICE_PATH), 0 } },
    0xFFFF, // VendorId  (any)
    0xFFFF, // ProductId (any)
    0x03,   // DeviceClass    = HID
    0x01,   // DeviceSubClass = boot interface
    0x01    // DeviceProtocol = keyboard
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE,
    { (UINT8)sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

//
// Persistence probe for the SPI-NOR variable store: a non-volatile counter
// that must go up by one on every boot. "BOOTCOUNT 1" every time means the
// store is RAM-only (EmuNvMode or SunxiNorFvbDxe degraded).
//
#define A733_CHURN_TEST   0   // 1 = reclaim/FTW stress (80 x 4000-byte overwrites); passed 2026-11-28
#if A733_CHURN_TEST
STATIC VOID ChurnTest (VOID);
#endif

STATIC EFI_GUID  mA733ProbeGuid = {
  0x6f3a7c21, 0x9b1e, 0x4d5a, { 0x8e, 0x2f, 0x41, 0x07, 0x33, 0xa7, 0x33, 0x01 }
};

STATIC
VOID
BootCounterTick (
  VOID
  )
{
  UINT32      Count;
  UINTN       Size;
  EFI_STATUS  Status;

  Size   = sizeof (Count);
  Status = gRT->GetVariable (L"A733BootCount", &mA733ProbeGuid, NULL, &Size, &Count);
  if (EFI_ERROR (Status)) {
    Count = 0;
  }
  Count++;
  Status = gRT->SetVariable (
                  L"A733BootCount",
                  &mA733ProbeGuid,
                  EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                  sizeof (Count),
                  &Count
                  );
  DEBUG ((DEBUG_ERROR, "BOOTCOUNT %u (SetVariable %r)\n", Count, Status));
#if A733_CHURN_TEST
  ChurnTest ();
#endif
}

//
// Reclaim / FTW stress for the SPI-NOR store (temporary test build): 80
// overwrites of a 4000-byte NV variable = ~320 KB into a 256 KB store, which
// forces at least one variable reclaim through FaultTolerantWriteDxe.
//
#if A733_CHURN_TEST
#define CHURN_WRITES      80
#define CHURN_SIZE        4000

STATIC
VOID
ShowNvSpace (
  IN CONST CHAR8  *When
  )
{
  UINT64  Max;
  UINT64  Remaining;
  UINT64  MaxVar;

  if (!EFI_ERROR (gRT->QueryVariableInfo (
                         EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                         &Max, &Remaining, &MaxVar)))
  {
    DEBUG ((DEBUG_ERROR, "NVSPACE %a: max %lu remaining %lu maxvar %lu\n", When, Max, Remaining, MaxVar));
  }
}

STATIC
VOID
ChurnTest (
  VOID
  )
{
  UINT8       *Buf;
  UINTN       I;
  UINTN       N;
  UINTN       Size;
  EFI_STATUS  Status;

  Buf = AllocatePool (CHURN_SIZE);
  if (Buf == NULL) {
    return;
  }
  ShowNvSpace ("before churn");
  for (N = 0; N < CHURN_WRITES; N++) {
    for (I = 0; I < CHURN_SIZE; I++) {
      Buf[I] = (UINT8)(I + N);
    }
    Status = gRT->SetVariable (L"A733Churn", &mA733ProbeGuid,
                               EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS,
                               CHURN_SIZE, Buf);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "CHURN write %u FAILED: %r\n", (UINT32)N, Status));
      ShowNvSpace ("at failure");
      FreePool (Buf);
      return;
    }
    if ((N % 10) == 9) {
      DEBUG ((DEBUG_ERROR, "CHURN %u writes ok\n", (UINT32)(N + 1)));
      ShowNvSpace ("progress");
    }
  }
  // Verify the last value survived every reclaim.
  SetMem (Buf, CHURN_SIZE, 0);
  Size   = CHURN_SIZE;
  Status = gRT->GetVariable (L"A733Churn", &mA733ProbeGuid, NULL, &Size, Buf);
  for (I = 0; !EFI_ERROR (Status) && (I < CHURN_SIZE); I++) {
    if (Buf[I] != (UINT8)(I + CHURN_WRITES - 1)) {
      Status = EFI_CRC_ERROR;
    }
  }
  DEBUG ((DEBUG_ERROR, "CHURN verify last value: %r\n", Status));
  // Leave the store clean.
  Status = gRT->SetVariable (L"A733Churn", &mA733ProbeGuid, 0, 0, NULL);
  DEBUG ((DEBUG_ERROR, "CHURN delete: %r\n", Status));
  ShowNvSpace ("after churn");
  FreePool (Buf);
}
#endif // A733_CHURN_TEST

//
// Inventory probe: every BlockIo after ConnectAll, NVMe ones marked, plus how
// many filesystems were mounted. Proof line for EDK2-side NVMe bring-up.
//
STATIC
VOID
ListBlockDevices (
  VOID
  )
{
  EFI_HANDLE                *Handles;
  UINTN                     Count;
  UINTN                     I;
  EFI_BLOCK_IO_PROTOCOL     *BlkIo;
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  EFI_DEVICE_PATH_PROTOCOL  *Node;
  BOOLEAN                   Nvme;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles))) {
    DEBUG ((DEBUG_ERROR, "BLKDEV: none\n"));
    return;
  }
  for (I = 0; I < Count; I++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&BlkIo))) {
      continue;
    }
    Nvme = FALSE;
    if (!EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiDevicePathProtocolGuid, (VOID **)&Dp))) {
      for (Node = Dp; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
        if ((DevicePathType (Node) == MESSAGING_DEVICE_PATH) && (DevicePathSubType (Node) == MSG_NVME_NAMESPACE_DP)) {
          Nvme = TRUE;
        }
      }
    }
    DEBUG ((DEBUG_ERROR, "BLKDEV %u: %a%a blocks=%lu x %u = %lu MB\n", (UINT32)I,
            Nvme ? "NVMe " : "", BlkIo->Media->LogicalPartition ? "partition" : "DISK",
            BlkIo->Media->LastBlock + 1, BlkIo->Media->BlockSize,
            MultU64x32 (BlkIo->Media->LastBlock + 1, BlkIo->Media->BlockSize) >> 20));
    if (!BlkIo->Media->LogicalPartition && !EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiDevicePathProtocolGuid, (VOID **)&Dp))) {
      CHAR16  *Txt = ConvertDevicePathToText (Dp, TRUE, TRUE);
      if (Txt != NULL) {
        DEBUG ((DEBUG_ERROR, "BLKDEV %u path: %s\n", (UINT32)I, Txt));
        FreePool (Txt);
      }
    }
  }
  FreePool (Handles);
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    DEBUG ((DEBUG_ERROR, "BLKDEV: %u filesystem(s) mounted\n", (UINT32)Count));
    FreePool (Handles);
  }
}

//
// USB 3.0 write probe (temporary test build): creates ONE new file
// \A733WRT.TXT (64 KiB known pattern) on the FAT volume that sits on the DWC3
// xHCI (device path holds the 0x06A00000 base and a USB node), flushes, reads
// it back and compares. Never opens any existing file for writing.
//
#define A733_USB_WRITE_TEST  0   // 1 = create \A733WRT.TXT on the xHCI volume (passed 2026-11-28)
#if A733_USB_WRITE_TEST
STATIC
VOID
UsbWriteProbe (
  VOID
  )
{
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            I;
  UINTN                            J;
  UINTN                            Size;
  EFI_DEVICE_PATH_PROTOCOL         *Dp;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *F;
  CHAR16                           *Txt;
  UINT8                            *Buf;
  EFI_STATUS                       Status;
  BOOLEAN                          Same;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    return;
  }
  for (I = 0; I < Count; I++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiDevicePathProtocolGuid, (VOID **)&Dp))) {
      continue;
    }
    Txt = ConvertDevicePathToText (Dp, TRUE, TRUE);
    if ((Txt == NULL) || (StrStr (Txt, L"0000A006") == NULL) || (StrStr (Txt, L"/USB(") == NULL)) {
      if (Txt != NULL) {
        FreePool (Txt);
      }
      continue;
    }
    DEBUG ((DEBUG_ERROR, "USBWRITE: volume %s\n", Txt));
    FreePool (Txt);
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root)))
    {
      continue;
    }
    Buf = AllocatePool (SIZE_64KB);
    if (Buf == NULL) {
      Root->Close (Root);
      break;
    }
    for (J = 0; J < SIZE_64KB; J++) {
      Buf[J] = (UINT8)(J ^ (J >> 8) ^ 0xA7);
    }
    Status = Root->Open (Root, &F, L"\\A733WRT.TXT", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
    if (!EFI_ERROR (Status)) {
      Size   = SIZE_64KB;
      Status = F->Write (F, &Size, Buf);
      if (!EFI_ERROR (Status)) {
        Status = F->Flush (F);
      }
      F->Close (F);
    }
    DEBUG ((DEBUG_ERROR, "USBWRITE: create+write 64 KiB: %r\n", Status));
    if (!EFI_ERROR (Status)) {
      SetMem (Buf, SIZE_64KB, 0);
      Same   = FALSE;
      Status = Root->Open (Root, &F, L"\\A733WRT.TXT", EFI_FILE_MODE_READ, 0);
      if (!EFI_ERROR (Status)) {
        Size   = SIZE_64KB;
        Status = F->Read (F, &Size, Buf);
        F->Close (F);
        Same = (Size == SIZE_64KB);
        for (J = 0; Same && (J < SIZE_64KB); J++) {
          Same = (Buf[J] == (UINT8)(J ^ (J >> 8) ^ 0xA7));
        }
      }
      DEBUG ((DEBUG_ERROR, "USBWRITE: readback %r, %a\n", Status, Same ? "MATCH" : "MISMATCH"));
    }
    FreePool (Buf);
    Root->Close (Root);
    break;
  }
  FreePool (Handles);
}
#endif

//
// Keyboard probe (temporary test build): lists every SimpleTextInputEx
// provider with its device path (shows which USB controller the keyboard is
// on) and logs keystrokes for 15 s.
//
#define A733_KEY_TEST  0   // 1 = list input devices + log keys for 60 s (passed 2026-11-28 via EHCI1 hub)
#if A733_KEY_TEST
STATIC
VOID
KeyboardProbe (
  VOID
  )
{
  EFI_HANDLE                *Handles;
  UINTN                     Count;
  UINTN                     I;
  UINTN                     T;
  UINTN                     Keys;
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  CHAR16                    *Txt;
  EFI_INPUT_KEY             Key;

  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleTextInputExProtocolGuid, NULL, &Count, &Handles))) {
    for (I = 0; I < Count; I++) {
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiDevicePathProtocolGuid, (VOID **)&Dp))) {
        Txt = ConvertDevicePathToText (Dp, TRUE, TRUE);
        DEBUG ((DEBUG_ERROR, "KEYTEST: input %u: %s\n", (UINT32)I, Txt != NULL ? Txt : L"?"));
        if (Txt != NULL) {
          FreePool (Txt);
        }
      }
    }
    FreePool (Handles);
  }
  DEBUG ((DEBUG_ERROR, "KEYTEST: press keys now (60 s)\n"));
  Print (L"\r\nKEYTEST: press keys on the USB keyboard now (60 s)...\r\n");
  Keys = 0;
  for (T = 0; T < 6000; T++) {
    while (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
      Keys++;
      DEBUG ((DEBUG_ERROR, "KEYTEST: key scan=%04x char=%04x '%c'\n", Key.ScanCode, Key.UnicodeChar,
              ((Key.UnicodeChar >= 0x20) && (Key.UnicodeChar < 0x7F)) ? Key.UnicodeChar : L'.'));
    }
    gBS->Stall (10000);
  }
  DEBUG ((DEBUG_ERROR, "KEYTEST: done, %u keys\n", (UINT32)Keys));
}
#endif

//
// Boot-menu names for our own devices. SunxiMmcDxe publishes the SD slot under
// a vendor hardware device path, which the generic BDS can only call
// "UEFI Misc Device". Name it "SD card (<size>)" instead.
//
STATIC CONST EFI_GUID  mSunxiMmcDpGuid = {
  0x7b9c3e1a, 0x2d4f, 0x4a6b, { 0x9c, 0x8e, 0x1f, 0x0a, 0x3b, 0x5c, 0x7d, 0x9e }
};

STATIC
BOOLEAN
IsSunxiMmcPath (
  IN EFI_DEVICE_PATH_PROTOCOL  *Dp
  )
{
  return (Dp != NULL) && (DevicePathType (Dp) == HARDWARE_DEVICE_PATH) &&
         (DevicePathSubType (Dp) == HW_VENDOR_DP) &&
         CompareGuid (&((VENDOR_DEVICE_PATH *)Dp)->Guid, &mSunxiMmcDpGuid);
}

// The SD-slot name handler lives in A733BootDescriptionLib (linked into BdsDxe, the F11 menu and Setup).

//
// Drop boot options created before the SD card had a proper name, so the
// refresh that follows recreates them as "SD card (...)".
//
STATIC
VOID
RenameStaleSdOptions (
  VOID
  )
{
  EFI_BOOT_MANAGER_LOAD_OPTION  *Opts;
  UINTN                         Count;
  UINTN                         I;

  Opts = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);
  for (I = 0; I < Count; I++) {
    if (IsSunxiMmcPath (Opts[I].FilePath) && (Opts[I].Description != NULL) &&
        (StrnCmp (Opts[I].Description, L"SD card", 7) != 0))
    {
      EfiBootManagerDeleteLoadOptionVariable (Opts[I].OptionNumber, LoadOptionTypeBoot);
    }
  }
  EfiBootManagerFreeLoadOptions (Opts, Count);
}

//
// Keep one EFI_HASH2_PROTOCOL instance alive for the whole boot.
// TcpDxe needs Hash2 (SHA-256) for its initial sequence numbers. If none exists when it binds to a network card, it
// creates one child of the Hash2 service binding and keeps it in a single global; it destroys that child as soon as
// it stops on ANY card. With two cards (a board's own Ethernet plus a USB dock's Ethernet, seen on the Orange Pi
// Zero 4 with a Realtek RTL8153 dock), TCP stopping on one card left TCP on the other without Hash2: the next
// connection asserted in TcpMisc.c (Hash2 Not Found). Creating our own child here, before ConnectAll binds the
// network stack, means TcpDxe always finds Hash2 and never creates or destroys one.
//
//
// The OS installer's boot option, if this build carries it (A733_INSTALLER): the countdown advertises its hot-key.
//
STATIC UINT16  mInstallOsOption = 0xFFFF;
STATIC UINT16  mMenuOption      = 0xFFFF;     // the graphical main menu (builds that carry ByaiMenu)

STATIC EFI_GUID  mByaiMenuGuid = { 0xa733e7e0, 0x6d2b, 0x4f5c, { 0x9a, 0x41, 0x0c, 0x0d, 0x00, 0x00, 0x00, 0x21 } };
STATIC EFI_GUID  mByaiFxGuid   = BYAI_FX_VARIABLE_GUID;

STATIC
VOID
HoldHash2Instance (
  VOID
  )
{
  EFI_SERVICE_BINDING_PROTOCOL  *Hash2Sb;
  EFI_HASH2_PROTOCOL            *Hash2;
  EFI_HANDLE                    Child;
  EFI_STATUS                    Status;

  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiHash2ProtocolGuid, NULL, (VOID **)&Hash2))) {
    return;
  }
  Status = gBS->LocateProtocol (&gEfiHash2ServiceBindingProtocolGuid, NULL, (VOID **)&Hash2Sb);
  if (EFI_ERROR (Status)) {
    return;                                      // no Hash2 driver on this platform: TCP is not built either
  }
  Child  = NULL;
  Status = Hash2Sb->CreateChild (Hash2Sb, &Child);
  DEBUG ((DEBUG_ERROR, "PlatformBds: Hash2 instance for TCP held for the whole boot: %r\n", Status));
}

VOID
EFIAPI
PlatformBootManagerBeforeConsole (
  VOID
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  EFI_STATUS                 Status;
  UINTN                      HandleCount;
  EFI_HANDLE                *Handles;
  UINTN                      Index;
  EFI_DEVICE_PATH_PROTOCOL  *GopDp;

  HoldHash2Instance ();

  //
  // Serial console is always present.
  //
  Dp = (EFI_DEVICE_PATH_PROTOCOL *)&mSerialConsole;
  EfiBootManagerUpdateConsoleVariable (ConOut, Dp, NULL);
  EfiBootManagerUpdateConsoleVariable (ConIn,  Dp, NULL);
  EfiBootManagerUpdateConsoleVariable (ErrOut, Dp, NULL);

  //
  // Wildcard USB-HID-keyboard ConIn entry. UsbBusDxe + UsbKbDxe will bind
  // to any USB keyboard, then ConPlatformDxe expands this entry against
  // every matching SimpleTextInputEx so keystrokes reach ConSplitter.
  //
  Dp = (EFI_DEVICE_PATH_PROTOCOL *)&mUsbKeyboard;
  EfiBootManagerUpdateConsoleVariable (ConIn, Dp, NULL);

  //
  // SunxiSimpleFbGopDxe installs GOP + DevicePath on a single handle
  // before BeforeConsole runs (DXE dispatch is complete). Add that
  // handle's DevicePath to ConOut/ErrOut so ConSplitter + GraphicsConsoleDxe
  // bind a text console on top of the panel.
  //
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiGraphicsOutputProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < HandleCount; Index++) {
      Status = gBS->HandleProtocol (
                      Handles[Index],
                      &gEfiDevicePathProtocolGuid,
                      (VOID **)&GopDp
                      );
      if (!EFI_ERROR (Status) && (GopDp != NULL)) {
        EfiBootManagerUpdateConsoleVariable (ConOut, GopDp, NULL);
        EfiBootManagerUpdateConsoleVariable (ErrOut, GopDp, NULL);
      }
    }
    FreePool (Handles);
  }
}

//
// Built-in (firmware-volume) boot options are identified by their FV file GUID.
// Their full device path embeds the FV's memory address, which moves between
// builds - so EfiBootManager's exact-path matching kept adding new copies, and
// with persistent variables they piled up (80 "Debian", 40 "UEFI Shell" seen
// 2026-11-28). Returns TRUE if an option with exactly FullDp already exists;
// deletes every other option pointing at the same FV file GUID.
//
STATIC
EFI_GUID *
FvFileGuidOf (
  IN EFI_DEVICE_PATH_PROTOCOL  *Dp
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Last = NULL;

  for ( ; !IsDevicePathEnd (Dp); Dp = NextDevicePathNode (Dp)) {
    Last = Dp;
  }
  if ((Last != NULL) && (DevicePathType (Last) == MEDIA_DEVICE_PATH) &&
      (DevicePathSubType (Last) == MEDIA_PIWG_FW_FILE_DP))
  {
    return &((MEDIA_FW_VOL_FILEPATH_DEVICE_PATH *)Last)->FvFileName;
  }
  return NULL;
}

STATIC
BOOLEAN
PruneFvBootOptions (
  IN EFI_GUID                  *FileGuid,
  IN EFI_DEVICE_PATH_PROTOCOL  *FullDp
  )
{
  EFI_BOOT_MANAGER_LOAD_OPTION  *Opts;
  UINTN                         Count;
  UINTN                         I;
  UINTN                         Removed = 0;
  BOOLEAN                       Exists  = FALSE;
  EFI_GUID                      *G;

  Opts = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);
  for (I = 0; I < Count; I++) {
    G = FvFileGuidOf (Opts[I].FilePath);
    if ((G == NULL) || !CompareGuid (G, FileGuid)) {
      continue;
    }
    if (!Exists && (GetDevicePathSize (Opts[I].FilePath) == GetDevicePathSize (FullDp)) &&
        (CompareMem (Opts[I].FilePath, FullDp, GetDevicePathSize (FullDp)) == 0))
    {
      Exists = TRUE;                     // keep exactly one current copy
      continue;
    }
    EfiBootManagerDeleteLoadOptionVariable (Opts[I].OptionNumber, LoadOptionTypeBoot);
    Removed++;
  }
  EfiBootManagerFreeLoadOptions (Opts, Count);
  if (Removed != 0) {
    DEBUG ((DEBUG_ERROR, "BootMgr: removed %u stale boot option(s) for %g\n", (UINT32)Removed, FileGuid));
  }
  return Exists;
}

/**
  Ready to boot: when what is about to start is on a drive (not one of the programs inside the firmware), play the
  boot transition once: the artwork, the bloom out of its chip to white, white down to black. The main menu sets
  ByaiBootFxDone when it has already faded the screen out itself.
**/
STATIC
VOID
EFIAPI
BootFxOnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  STATIC BOOLEAN                Played;
  EFI_BOOT_MANAGER_LOAD_OPTION  Option;
  CHAR16                        Name[12];
  UINT16                        Current;
  UINT8                         Done;
  UINTN                         Size;
  BOOLEAN                       InFirmware;

  if (Played) {
    return;
  }

  Size = sizeof (Done);
  if (!EFI_ERROR (gRT->GetVariable (BYAI_FX_DONE_NAME, &mByaiFxGuid, NULL, &Size, &Done))) {
    Played = TRUE;
    return;
  }

  Size = sizeof (Current);
  if (EFI_ERROR (gRT->GetVariable (L"BootCurrent", &gEfiGlobalVariableGuid, NULL, &Size, &Current))) {
    return;
  }

  UnicodeSPrint (Name, sizeof (Name), L"Boot%04x", (UINT32)Current);
  if (EFI_ERROR (EfiBootManagerVariableToLoadOption (Name, &Option))) {
    return;
  }

  InFirmware = (BOOLEAN)(FvFileGuidOf (Option.FilePath) != NULL);
  EfiBootManagerFreeLoadOption (&Option);
  if (InFirmware) {
    return;                                        // the menu, the settings pages, the Shell, the installer
  }

  Played = TRUE;
  ByaiGfxBootFx ();
}

STATIC
EFI_STATUS
RegisterFvBootOption (
  IN  EFI_GUID  *FileGuid,
  IN  CHAR16    *Description,
  IN  UINT32    Attributes,
  IN  UINTN     Position      // index in BootOrder; (UINTN)-1 = append
  )
{
  EFI_STATUS                         Status;
  UINTN                              HandleCount;
  EFI_HANDLE                         *Handles;
  UINTN                              Index;
  EFI_FIRMWARE_VOLUME2_PROTOCOL      *Fv;
  EFI_DEVICE_PATH_PROTOCOL           *FvDp;
  EFI_DEVICE_PATH_PROTOCOL           *FullDp;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  FileNode;
  EFI_BOOT_MANAGER_LOAD_OPTION       Option;
  UINTN                              Size;
  VOID                               *Buffer;
  UINT32                             AuthStatus;
  EFI_FV_FILETYPE                    FileType;
  EFI_FV_FILE_ATTRIBUTES             FvAttribs;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiFirmwareVolume2ProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (
                    Handles[Index],
                    &gEfiFirmwareVolume2ProtocolGuid,
                    (VOID **)&Fv
                    );
    if (EFI_ERROR (Status)) {
      continue;
    }
    Buffer    = NULL;
    Size      = 0;
    FileType  = EFI_FV_FILETYPE_APPLICATION;
    FvAttribs = 0;
    AuthStatus = 0;
    Status = Fv->ReadFile (Fv, FileGuid, &Buffer, &Size, &FileType, &FvAttribs, &AuthStatus);
    if (Buffer != NULL) {
      FreePool (Buffer);
    }
    if (EFI_ERROR (Status)) {
      continue;
    }

    Status = gBS->HandleProtocol (
                    Handles[Index],
                    &gEfiDevicePathProtocolGuid,
                    (VOID **)&FvDp
                    );
    if (EFI_ERROR (Status)) {
      continue;
    }

    EfiInitializeFwVolDevicepathNode (&FileNode, FileGuid);
    FullDp = AppendDevicePathNode (FvDp, (EFI_DEVICE_PATH_PROTOCOL *)&FileNode);
    if (FullDp == NULL) {
      continue;
    }

    if (PruneFvBootOptions (FileGuid, FullDp)) {
      FreePool (FullDp);
      FreePool (Handles);
      return EFI_SUCCESS;               // already registered with the current path
    }
    Status = EfiBootManagerInitializeLoadOption (
               &Option,
               LoadOptionNumberUnassigned,
               LoadOptionTypeBoot,
               Attributes,
               Description,
               FullDp,
               NULL,
               0
               );
    if (!EFI_ERROR (Status)) {
      EfiBootManagerAddLoadOptionVariable (&Option, Position);
      EfiBootManagerFreeLoadOption (&Option);
    }
    FreePool (FullDp);
    FreePool (Handles);
    return EFI_SUCCESS;
  }

  FreePool (Handles);
  return EFI_NOT_FOUND;
}

STATIC
VOID
DumpBootOptions (
  VOID
  )
{
  EFI_BOOT_MANAGER_LOAD_OPTION  *BootOptions;
  UINTN                          BootOptionCount;
  UINTN                          Index;
  CHAR16                        *DpStr;

  BootOptions = EfiBootManagerGetLoadOptions (&BootOptionCount, LoadOptionTypeBoot);
  DEBUG ((DEBUG_ERROR, "Discovered %u boot option(s):\n", (UINT32)BootOptionCount));
  for (Index = 0; Index < BootOptionCount; Index++) {
    DpStr = ConvertDevicePathToText (BootOptions[Index].FilePath, FALSE, FALSE);
    DEBUG ((
      DEBUG_ERROR,
      "  Boot%04x  %s  ->  %s\n",
      BootOptions[Index].OptionNumber,
      BootOptions[Index].Description != NULL ? BootOptions[Index].Description : L"<no name>",
      DpStr != NULL ? DpStr : L"<no path>"
      ));
    if (DpStr != NULL) {
      FreePool (DpStr);
    }
  }
  EfiBootManagerFreeLoadOptions (BootOptions, BootOptionCount);
}

STATIC UINTN  mBlockIoCount;

STATIC
UINTN
CountBlockIo (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles))) {
    return 0;
  }

  FreePool (Handles);
  return Count;
}

//
// Disks seen on the last boot. A USB drive behind a dock or hub can take a second or two to appear. If the boot
// options are refreshed before it does, its saved option is deleted as "gone" and made again later at the end of the
// list, so the user's boot order for it is lost on every boot (and the store is rewritten every boot). So remember how
// many block devices the last boot ended with, and give them up to 3 seconds to show up before the first refresh.
// The number is saved only when it changes.
//
#define KNOWN_DISKS_WAIT_MS  3000

STATIC
VOID
WaitForKnownDisks (
  VOID
  )
{
  UINT32  Known;
  UINTN   Size;
  UINTN   Ms;
  UINTN   Now;

  Size = sizeof (Known);
  if (EFI_ERROR (gRT->GetVariable (L"A733DiskCount", &mA733ProbeGuid, NULL, &Size, &Known)) || (Size != sizeof (Known))) {
    return;
  }

  Now = CountBlockIo ();
  for (Ms = 0; (Now < Known) && (Ms < KNOWN_DISKS_WAIT_MS); Ms += 100) {
    gBS->Stall (100000);
    Now = CountBlockIo ();
  }

  if (Ms != 0) {
    DEBUG ((DEBUG_ERROR, "PlatformBds: waited %u ms for the disks of the last boot (%u of %u block devices)\n",
            (UINT32)Ms, (UINT32)Now, Known));
  }
}

STATIC
VOID
SaveKnownDisks (
  IN UINTN  Count
  )
{
  UINT32  Known;
  UINT32  New;
  UINTN   Size;

  New  = (UINT32)Count;
  Size = sizeof (Known);
  if (!EFI_ERROR (gRT->GetVariable (L"A733DiskCount", &mA733ProbeGuid, NULL, &Size, &Known)) &&
      (Size == sizeof (Known)) && (Known == New))
  {
    return;
  }

  gRT->SetVariable (L"A733DiskCount", &mA733ProbeGuid, EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS,
         sizeof (New), &New);
}


//
// Signal gEfiEndOfDxeEventGroupGuid. Without this, MdeModulePkg's
// SecurityStubDxe Defer3rdPartyImageLoad() returns EFI_ACCESS_DENIED for every
// image loaded from outside the firmware volume — USB GRUB, the Linux kernel,
// even a stock Shell.efi — because its mEndOfDxe flag stays FALSE. FV images
// are exempt (FileFromFv), which is exactly why the built-in Shell/Setup ran
// but USB boot was denied. Signal it here in BDS, before connecting devices
// and running boot options, so 3rd-party (USB) images are allowed to load.
//
STATIC
VOID
EFIAPI
EmptyCallback (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
}

STATIC
VOID
SignalEndOfDxe (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   EndOfDxeEvent;

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  EmptyCallback,
                  NULL,
                  &gEfiEndOfDxeEventGroupGuid,
                  &EndOfDxeEvent
                  );
  if (!EFI_ERROR (Status)) {
    gBS->SignalEvent (EndOfDxeEvent);
    gBS->CloseEvent (EndOfDxeEvent);
    DEBUG ((DEBUG_ERROR, "PlatformBootManager: EndOfDxe signaled (USB/3rd-party image load enabled)\n"));
  }

  BootCounterTick ();
}

STATIC
VOID
PutBuiltInAppsLast (
  VOID
  );

VOID
EFIAPI
PlatformBootManagerAfterConsole (
  VOID
  )
{
  EFI_GUID  ShellGuid = { 0x7C04A583, 0x9E3E, 0x4f1c,
                          { 0xAD, 0x65, 0xE0, 0x52, 0x68, 0xD0, 0xB4, 0xD1 } };

  Print (L"\r\n");

  //
  // Enable loading of images from USB / other non-FV media (see note above).
  //
  SignalEndOfDxe ();

  //
  // Connect everything so block I/O, FAT, USB, NVMe etc. all attach;
  // RefreshAllBootOption will then auto-create boot entries for any
  // removable media containing \EFI\BOOT\BOOTAA64.EFI (the UEFI fallback path).
  //
  EfiBootManagerConnectAll ();
  //
  // USB-C DisplayPort (boards whose driver provides it, e.g. Orange Pi Zero 3W): now, with every controller bound
  // (the USB 3 controller shares the Type-C PHY) and before the boot screen, so the screen lands on DP.
  //
  {
    A733_TYPEC_DP_PROTOCOL  *TypecDp;

    if (!EFI_ERROR (gBS->LocateProtocol (&gA733TypecDpProtocolGuid, NULL, (VOID **)&TypecDp))) {
      DEBUG ((DEBUG_ERROR, "PlatformBds: USB-C DisplayPort: %r\n", TypecDp->Start ()));
    }
  }
  //
  // Splash AFTER ConnectAll: only now is the HDMI GraphicsConsole part of
  // ConOut, so the banner (and by-ai-for-ai.com) actually reaches the screen.
  //
  //
  // Boot screen. HDMI: the boot artwork (OrangePiLogoDxe, full screen) with
  // one line of key hints at the bottom. Serial: the text banner, as before.
  //
  DEBUG ((DEBUG_ERROR, "========================================================\n"));
  DEBUG ((DEBUG_ERROR, " %a UEFI  (Allwinner A733, ARMv8.2-A)\n", A733GetBoardDesc ()->Name));
  DEBUG ((DEBUG_ERROR, " Firmware: %s   Vendor: %s\n",
          (CHAR16 *)PcdGetPtr (PcdFirmwareVersionString), (CHAR16 *)PcdGetPtr (PcdFirmwareVendor)));
  DEBUG ((DEBUG_ERROR, " Built by AI, for AI  -  https://by-ai-for-ai.com\n"));
  DEBUG ((DEBUG_ERROR, " ESC/F2 Setup   F11/F7 Boot Menu\n"));
  DEBUG ((DEBUG_ERROR, "========================================================\n"));
  gST->ConOut->ClearScreen (gST->ConOut);
  gST->ConOut->EnableCursor (gST->ConOut, FALSE);
  {
    EFI_STATUS  LogoStatus;
    UINTN       Cols;
    UINTN       Rows;
    UINTN       Sec;

    LogoStatus = BootLogoEnableLogo ();
    DEBUG ((DEBUG_ERROR, "PlatformBds: boot artwork: %r\n", LogoStatus));
    if (EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Cols, &Rows))) {
      Rows = 25;
    }
    //
    // The "starting in N" line is drawn by PlatformBootManagerWaitCallback during the BDS timeout: that is
    // when the ESC/F2 and F7/F11 hot-keys (registered at the end of this function) actually work. A countdown
    // here, before they exist, showed keys that did nothing on boards without a persistent variable store.
    //
    (VOID)Sec;
    (VOID)Rows;
  }
  ListBlockDevices ();
#if A733_KEY_TEST
  KeyboardProbe ();
#endif
#if A733_USB_WRITE_TEST
  UsbWriteProbe ();
#endif
  RenameStaleSdOptions ();
  WaitForKnownDisks ();
  EfiBootManagerRefreshAllBootOption ();
  mBlockIoCount = CountBlockIo ();

  //
  // Always keep the embedded UEFI Shell available as a recovery option.
  // Also register UiApp explicitly so we can bind ESC/F2 directly to it
  // (EfiBootManagerGetBootManagerMenu returns the BootManagerMenuApp
  // boot picker on this build, which is bound to F11/F7 instead).
  //
  {
    EFI_GUID UiAppGuid = { 0x462CAA21, 0x7614, 0x4503,
                           { 0x83, 0x6E, 0x8A, 0xB6, 0xF4, 0x66, 0x23, 0x31 } };
    //
    // BootDebian: native EDK2 -> EFI-stub kernel hand-off from USB (retires
    // the GRUB scaffolding). FILE_GUID of Drivers/BootDebian/BootDebian.inf.
    //
    EFI_GUID BootDebianGuid = { 0x9E1D4A7B, 0x3C2F, 0x4B6E,
                                { 0xA8, 0xD1, 0x5F, 0x0C, 0x9B, 0x2E, 0x7A, 0x34 } };
    RegisterFvBootOption (&UiAppGuid, L"Enter Setup",        LOAD_OPTION_ACTIVE | LOAD_OPTION_HIDDEN, (UINTN)-1);
    // Debian first in BootOrder so EDK2 boots it by default after the timeout.
    // If the USB isn't present BootDebian returns and BDS falls through to the
    // remaining options (Shell / boot menu).
    RegisterFvBootOption (&BootDebianGuid, L"Debian (native EDK2 hand-off)", LOAD_OPTION_ACTIVE, 0);
    RegisterFvBootOption (&ShellGuid, L"UEFI Shell", LOAD_OPTION_ACTIVE, (UINTN)-1);
    //
    // OS installer (Silicon/Allwinner/A733Pkg/Application/InstallOs, FILE_GUID below). Only builds with
    // -D A733_INSTALLER=TRUE carry it; elsewhere RegisterFvBootOption finds no file and adds nothing.
    // CATEGORY_APP: shown in the boot menu, never started by BDS when it falls through the boot order.
    //
    {
      EFI_GUID  InstallOsGuid = { 0xa733e7e0, 0x6d2b, 0x4f5c, { 0x9a, 0x41, 0x0c, 0x0d, 0x00, 0x00, 0x00, 0x10 } };

      RegisterFvBootOption (&InstallOsGuid, L"Install an OS (network)", LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_APP, (UINTN)-1);
    }

    //
    // The graphical main menu (Silicon/Allwinner/A733Pkg/Application/ByaiMenu), in builds that carry it: hidden
    // from the boot list and never started by falling through the boot order; Esc and F2 open it (below).
    //
    RegisterFvBootOption (&mByaiMenuGuid, L"Main menu", LOAD_OPTION_ACTIVE | LOAD_OPTION_HIDDEN | LOAD_OPTION_CATEGORY_APP, (UINTN)-1);
  }

  PutBuiltInAppsLast ();

  //
  // Print what we found so the user can see USB/SD/NVMe detection over UART.
  //
  DumpBootOptions ();

  //
  // Register hot-keys:
  //   Enter        = CONTINUE (skip timeout, boot first option)
  //   ESC / F2     = Setup (UiApp Front Page)  -- our SMBIOS-populated UI
  //   F7  / F11    = Boot Manager Menu (BootManagerMenuApp picker)
  //
  {
    EFI_STATUS                    KeyStatus;
    EFI_INPUT_KEY                 Enter;
    EFI_INPUT_KEY                 F2;
    EFI_INPUT_KEY                 Esc;
    EFI_INPUT_KEY                 F7;
    EFI_INPUT_KEY                 F11;
    EFI_BOOT_MANAGER_LOAD_OPTION  BootMenu;
    EFI_BOOT_MANAGER_LOAD_OPTION *Options;
    UINTN                         OptionCount;
    UINTN                         Index;
    UINT16                        SetupOption;
    EFI_GUID                      UiAppGuid = { 0x462CAA21, 0x7614, 0x4503,
                                                { 0x83, 0x6E, 0x8A, 0xB6, 0xF4, 0x66, 0x23, 0x31 } };

    Enter.ScanCode    = SCAN_NULL;
    Enter.UnicodeChar = CHAR_CARRIAGE_RETURN;
    EfiBootManagerRegisterContinueKeyOption (0, &Enter, NULL);

    //
    // Find the UiApp boot option we just registered and bind ESC/F2 to it.
    //
    SetupOption = 0xFFFF;
    Options = EfiBootManagerGetLoadOptions (&OptionCount, LoadOptionTypeBoot);
    for (Index = 0; Index < OptionCount; Index++) {
      if ((Options[Index].Description != NULL) &&
          (StrCmp (Options[Index].Description, L"Enter Setup") == 0)) {
        SetupOption = (UINT16)Options[Index].OptionNumber;
        break;
      }
    }
    EfiBootManagerFreeLoadOptions (Options, OptionCount);

    //
    // I -> Install an OS (network), when this build carries the installer. The countdown line advertises it.
    //
    {
      EFI_GUID                      InstallOsGuid = { 0xa733e7e0, 0x6d2b, 0x4f5c, { 0x9a, 0x41, 0x0c, 0x0d, 0x00, 0x00, 0x00, 0x10 } };
      EFI_BOOT_MANAGER_LOAD_OPTION  *Opts;
      UINTN                         Count;
      UINTN                         I;
      EFI_GUID                      *G;
      EFI_INPUT_KEY                 KeyI;

      Opts = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);
      for (I = 0; I < Count; I++) {
        G = FvFileGuidOf (Opts[I].FilePath);
        if ((G != NULL) && CompareGuid (G, &InstallOsGuid)) {
          mInstallOsOption = (UINT16)Opts[I].OptionNumber;
          break;
        }
      }
      EfiBootManagerFreeLoadOptions (Opts, Count);

      if (mInstallOsOption != 0xFFFF) {
        KeyI.ScanCode    = SCAN_NULL;
        KeyI.UnicodeChar = L'i';
        EfiBootManagerAddKeyOptionVariable (NULL, mInstallOsOption, 0, &KeyI, NULL);
        KeyI.UnicodeChar = L'I';
        EfiBootManagerAddKeyOptionVariable (NULL, mInstallOsOption, 0, &KeyI, NULL);
        DEBUG ((DEBUG_ERROR, "BootMgr: I = Install an OS (Boot%04x)\n", (UINT32)mInstallOsOption));
      }
    }

    //
    // With the graphical main menu in the firmware, Esc and F2 open it (the settings pages are one of its rows).
    //
    {
      EFI_BOOT_MANAGER_LOAD_OPTION  *Opts;
      UINTN                         Count;
      UINTN                         I;
      EFI_GUID                      *G;

      Opts = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);
      for (I = 0; I < Count; I++) {
        G = FvFileGuidOf (Opts[I].FilePath);
        if ((G != NULL) && CompareGuid (G, &mByaiMenuGuid)) {
          mMenuOption = (UINT16)Opts[I].OptionNumber;
          SetupOption = mMenuOption;
          break;
        }
      }

      EfiBootManagerFreeLoadOptions (Opts, Count);
    }

    if (SetupOption != 0xFFFF) {
      Esc.ScanCode    = SCAN_ESC;
      Esc.UnicodeChar = CHAR_NULL;
      F2.ScanCode     = SCAN_F2;
      F2.UnicodeChar  = CHAR_NULL;
      //
      // Key options are saved settings now: an Esc or F2 that still points at another option (the settings pages,
      // from a firmware without the menu) has to go first, or the new one is refused as a duplicate.
      //
      {
        CHAR16          Name[12];
        EFI_KEY_OPTION  *KeyOption;
        EFI_INPUT_KEY   *K;
        UINTN           Size;
        UINTN           N;

        for (N = 0; N < 32; N++) {
          UnicodeSPrint (Name, sizeof (Name), L"Key%04x", (UINT32)N);
          KeyOption = NULL;
          if (EFI_ERROR (GetEfiGlobalVariable2 (Name, (VOID **)&KeyOption, &Size)) || (KeyOption == NULL)) {
            continue;
          }

          K = (EFI_INPUT_KEY *)(KeyOption + 1);
          if ((Size >= sizeof (*KeyOption) + sizeof (*K)) && (KeyOption->BootOption != SetupOption) &&
              ((K->ScanCode == SCAN_ESC) || (K->ScanCode == SCAN_F2)) && (K->UnicodeChar == CHAR_NULL))
          {
            DEBUG ((DEBUG_ERROR, "BootMgr: %s pointed at Boot%04x, moving it to Boot%04x\n", Name, (UINT32)KeyOption->BootOption, (UINT32)SetupOption));
            gRT->SetVariable (Name, &gEfiGlobalVariableGuid, 0, 0, NULL);
          }

          FreePool (KeyOption);
        }
      }

      EfiBootManagerAddKeyOptionVariable (NULL, SetupOption, 0, &Esc, NULL);
      EfiBootManagerAddKeyOptionVariable (NULL, SetupOption, 0, &F2,  NULL);
    }

    //
    // The boot transition for a boot that goes straight on to an operating system (builds with the main menu).
    //
    if (mMenuOption != 0xFFFF) {
      EFI_EVENT  Event;

      EfiCreateEventReadyToBootEx (TPL_CALLBACK, BootFxOnReadyToBoot, NULL, &Event);
    }

    //
    // F7 / F11 -> Boot Manager Menu picker
    //
    KeyStatus = EfiBootManagerGetBootManagerMenu (&BootMenu);
    if (!EFI_ERROR (KeyStatus)) {
      //
      // EfiBootManagerGetBootManagerMenu only recognises an option whose
      // MemoryMapped(FV) path still resolves, so every build (new FV
      // address) added another "BootManagerMenuApp". Keep the option it
      // just returned and drop every other copy of the same FV file.
      //
      EFI_GUID  *MenuGuid = FvFileGuidOf (BootMenu.FilePath);
      if (MenuGuid != NULL) {
        EFI_BOOT_MANAGER_LOAD_OPTION  *Opts;
        UINTN                         Count;
        UINTN                         I;
        UINTN                         Removed = 0;
        EFI_GUID                      *G;

        Opts = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);
        for (I = 0; I < Count; I++) {
          G = FvFileGuidOf (Opts[I].FilePath);
          if ((G != NULL) && CompareGuid (G, MenuGuid) &&
              (Opts[I].OptionNumber != BootMenu.OptionNumber))
          {
            EfiBootManagerDeleteLoadOptionVariable (Opts[I].OptionNumber, LoadOptionTypeBoot);
            Removed++;
          }
        }
        EfiBootManagerFreeLoadOptions (Opts, Count);
        DEBUG ((DEBUG_ERROR, "BootMgr: kept Boot%04x BootManagerMenuApp, removed %u stale copies\n",
                (UINT32)BootMenu.OptionNumber, (UINT32)Removed));
      }
      F7.ScanCode     = SCAN_F7;
      F7.UnicodeChar  = CHAR_NULL;
      F11.ScanCode    = SCAN_F11;
      F11.UnicodeChar = CHAR_NULL;
      EfiBootManagerAddKeyOptionVariable (
        NULL, (UINT16)BootMenu.OptionNumber, 0, &F7,  NULL);
      EfiBootManagerAddKeyOptionVariable (
        NULL, (UINT16)BootMenu.OptionNumber, 0, &F11, NULL);
      EfiBootManagerFreeLoadOption (&BootMenu);
    }
    (VOID)UiAppGuid;
  }
}

VOID
EFIAPI
PlatformBootManagerUnableToBoot (
  VOID
  )
{
  Print (L"Unable to boot. Dropping to UEFI shell.\r\n");
}

//
// Status bar for the boot countdown (see PlatformBootManagerWaitCallback).
//
#define BAR_HEIGHT   36
#define GLYPH_W      8                     // EFI narrow glyph
#define GLYPH_H      19

STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mBarBg    = { 0x20, 0x12, 0x0B, 0 };   // #0B1220
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mBarRed   = { 0x4A, 0x1A, 0xC5, 0 };   // #C51A4A, the installer's red
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mBarText  = { 0xE9, 0xDE, 0xD8, 0 };   // #D8DEE9
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mBarKey   = { 0xFF, 0xFF, 0xFF, 0 };
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mBarDim   = { 0xA6, 0x93, 0x8A, 0 };   // #8A93A6

STATIC
VOID
BarText (
  IN EFI_HII_FONT_PROTOCOL                *Font,
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL         *Gop,
  IN UINTN                                X,
  IN UINTN                                Y,
  IN CONST CHAR16                         *Text,
  IN CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Fg,
  IN CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Bg
  )
{
  EFI_FONT_DISPLAY_INFO  Info;
  EFI_IMAGE_OUTPUT       Screen;
  EFI_IMAGE_OUTPUT       *Out;

  ZeroMem (&Info, sizeof (Info));
  CopyMem (&Info.ForegroundColor, Fg, sizeof (*Fg));
  CopyMem (&Info.BackgroundColor, Bg, sizeof (*Bg));
  Info.FontInfoMask = EFI_FONT_INFO_ANY_FONT;

  Screen.Width        = (UINT16)Gop->Mode->Info->HorizontalResolution;
  Screen.Height       = (UINT16)Gop->Mode->Info->VerticalResolution;
  Screen.Image.Screen = Gop;
  Out                 = &Screen;
  Font->StringToImage (
          Font,
          EFI_HII_IGNORE_IF_NO_GLYPH | EFI_HII_DIRECT_TO_SCREEN | EFI_HII_IGNORE_LINE_BREAK,
          (EFI_STRING)Text,
          &Info,
          &Out,
          X,
          Y,
          NULL,
          NULL,
          NULL
          );
}

STATIC
VOID
DrawStatusBar (
  IN UINT16  TimeoutRemain
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop;
  EFI_HII_FONT_PROTOCOL         *Font;
  UINTN                         W;
  UINTN                         H;
  UINTN                         Y;
  UINTN                         X;
  UINTN                         Len;
  CHAR16                        Right[64];

  if (EFI_ERROR (gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&Gop)) &&
      EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)))
  {
    return;                                  // serial only
  }

  if (EFI_ERROR (gBS->LocateProtocol (&gEfiHiiFontProtocolGuid, NULL, (VOID **)&Font))) {
    return;
  }

  W = Gop->Mode->Info->HorizontalResolution;
  H = Gop->Mode->Info->VerticalResolution;
  if ((W < 640) || (H < 2 * BAR_HEIGHT)) {
    return;
  }

  Y = H - BAR_HEIGHT;
  Gop->Blt (Gop, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)&mBarBg, EfiBltVideoFill, 0, 0, 0, Y, W, BAR_HEIGHT, 0);
  Gop->Blt (Gop, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)&mBarRed, EfiBltVideoFill, 0, 0, 0, Y, W, 2, 0);
  Y += (BAR_HEIGHT - GLYPH_H) / 2 + 1;

  X = 24;
  BarText (Font, Gop, X, Y, L"ESC", &mBarKey, &mBarBg);
  BarText (Font, Gop, X + 4 * GLYPH_W, Y, (mMenuOption != 0xFFFF) ? L"Menu" : L"Setup", &mBarText, &mBarBg);
  X += 13 * GLYPH_W;
  BarText (Font, Gop, X, Y, L"F11", &mBarKey, &mBarBg);
  BarText (Font, Gop, X + 4 * GLYPH_W, Y, L"Boot menu", &mBarText, &mBarBg);
  X += 17 * GLYPH_W;
  if (mInstallOsOption != 0xFFFF) {
    Len = 18;                                // " I   Install an OS "
    Gop->Blt (Gop, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)&mBarRed, EfiBltVideoFill, 0, 0, X, Y - 4, Len * GLYPH_W + 8, GLYPH_H + 8, 0);
    BarText (Font, Gop, X + 4, Y, L" I   Install an OS", &mBarKey, &mBarRed);
  }

  UnicodeSPrint (
    Right,
    sizeof (Right),
    L"%s    starting in %u s",
    (CHAR16 *)PcdGetPtr (PcdFirmwareVersionString),
    (UINT32)TimeoutRemain
    );
  Len = StrLen (Right);
  if (W > 24 + Len * GLYPH_W + X) {
    BarText (Font, Gop, W - 24 - Len * GLYPH_W, Y, Right, &mBarDim, &mBarBg);
  }
}

//
// Disks that show up during the countdown. A USB drive behind a USB-C dock or hub can enumerate a second or two after
// the boot options were refreshed (the hub's port reset times out once, then succeeds), and then it had no boot
// option: BDS found nothing to boot and opened Setup instead of the installed system (Orange Pi Zero 4, reboot from
// Linux, 3 boots out of 4). The countdown runs for several seconds anyway: when the number of block devices changes,
// refresh the boot options again, and keep the UEFI Shell after the new disk so it is not started first.
//
//
// Keep the firmware's own fall-backs (Enter Setup, the UEFI Shell, Install an OS) at the end of BootOrder, in that
// order, behind every disk. A refresh appends new options to BootOrder, so a disk first seen after those entries were
// created would be tried after Setup: BDS would open Setup instead of starting the disk. That happens when a disk shows
// up late in one boot, and, now that BootOrder is saved on the card, whenever a disk is plugged in on a later day. The
// options themselves stay as they are (the hot keys point at their numbers) and the order among the disks is the user's.
// BootOrder is written only when it changes.
//
STATIC
VOID
PutBuiltInAppsLast (
  VOID
  )
{
  EFI_GUID                      ShellGuid = { 0x7C04A583, 0x9E3E, 0x4f1c, { 0xAD, 0x65, 0xE0, 0x52, 0x68, 0xD0, 0xB4, 0xD1 } };
  EFI_GUID                      UiAppGuid = { 0x462CAA21, 0x7614, 0x4503, { 0x83, 0x6E, 0x8A, 0xB6, 0xF4, 0x66, 0x23, 0x31 } };
  EFI_GUID                      InstGuid  = { 0xA733E7E0, 0x6D2B, 0x4F5C, { 0x9A, 0x41, 0x0C, 0x0D, 0x00, 0x00, 0x00, 0x10 } };
  EFI_GUID                      DebGuid   = { 0x9E1D4A7B, 0x3C2F, 0x4B6E, { 0xA8, 0xD1, 0x5F, 0x0C, 0x9B, 0x2E, 0x7A, 0x34 } };
  CONST EFI_GUID                *Apps[5];
  EFI_BOOT_MANAGER_LOAD_OPTION  *Opts;
  UINTN                         Count;
  UINTN                         I;
  UINTN                         J;
  UINTN                         K;
  UINTN                         A;
  EFI_GUID                      *G;
  UINT16                        *Order;
  UINT16                        *NewOrder;
  UINTN                         Size;
  UINTN                         N;
  UINT16                        Last[5];
  UINTN                         LastCount;

  // The old "Debian (native EDK2 hand-off)" entry is registered at the front of BootOrder, and registered again
  // after every firmware update (its device path holds the firmware volume's address). It only finds a kernel on a
  // USB volume with \Image, so it goes behind the disks too, as the first of the fall-backs.
  Apps[0]   = &DebGuid;
  Apps[1]   = &UiAppGuid;
  Apps[2]   = &ShellGuid;
  Apps[3]   = &InstGuid;
  Apps[4]   = &mByaiMenuGuid;
  LastCount = 0;
  Opts      = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);
  for (A = 0; A < 5; A++) {
    for (I = 0; I < Count; I++) {
      G = FvFileGuidOf (Opts[I].FilePath);
      if ((G != NULL) && CompareGuid (G, Apps[A])) {
        Last[LastCount++] = (UINT16)Opts[I].OptionNumber;
        break;
      }
    }
  }

  EfiBootManagerFreeLoadOptions (Opts, Count);
  Order = NULL;
  if (!EFI_ERROR (GetEfiGlobalVariable2 (L"BootOrder", (VOID **)&Order, &Size)) && (Order != NULL)) {
    N        = Size / sizeof (UINT16);
    NewOrder = AllocatePool (Size);
    if (NewOrder != NULL) {
      K = 0;
      for (I = 0; I < N; I++) {
        for (J = 0; (J < LastCount) && (Order[I] != Last[J]); J++) {
        }

        if (J == LastCount) {
          NewOrder[K++] = Order[I];
        }
      }

      for (J = 0; J < LastCount; J++) {
        for (I = 0; I < N; I++) {
          if (Order[I] == Last[J]) {
            NewOrder[K++] = Last[J];
            break;
          }
        }
      }

      if ((K != N) || (CompareMem (Order, NewOrder, Size) != 0)) {
        DEBUG ((DEBUG_ERROR, "PlatformBds: BootOrder: the built-in entries moved behind the disks\n"));
        gRT->SetVariable (
               L"BootOrder",
               &gEfiGlobalVariableGuid,
               EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
               K * sizeof (UINT16),
               NewOrder
               );
      }
      FreePool (NewOrder);
    }

    FreePool (Order);
  }
}

STATIC
VOID
RefreshForLateDisks (
  VOID
  )
{
  UINTN  Now;

  Now = CountBlockIo ();
  if (Now == mBlockIoCount) {
    return;
  }

  DEBUG ((DEBUG_ERROR, "\nPlatformBds: %u block devices now (was %u): refreshing the boot options\n",
          (UINT32)Now, (UINT32)mBlockIoCount));
  mBlockIoCount = Now;
  EfiBootManagerRefreshAllBootOption ();
  PutBuiltInAppsLast ();
  DumpBootOptions ();
}

VOID
EFIAPI
PlatformBootManagerWaitCallback (
  UINT16  TimeoutRemain
  )
{
  UINTN  Cols;
  UINTN  Rows;

  DEBUG ((DEBUG_ERROR, "."));
  RefreshForLateDisks ();
  if (TimeoutRemain == 0) {
    SaveKnownDisks (mBlockIoCount);       // what this boot ended with: the next boot waits for as many
  }
  //
  // BDS calls this once per second while it waits for the boot timeout, with the hot-keys live: show the key
  // hints and the countdown here, on the bottom line of the boot screen.
  //
  if (EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Cols, &Rows))) {
    Cols = 80;
    Rows = 25;
  }

  gST->ConOut->EnableCursor (gST->ConOut, FALSE);
  {
    //
    // The countdown and its hot-keys. On a screen they go in a status bar along the bottom edge, drawn on the
    // framebuffer: the text console is a centred 80x25 box, and its bottom rows landed on the boot artwork (Orange
    // Pi Zero 4, 1080p). The serial console gets the same line as plain text (the test harnesses match it).
    //
    CHAR8  Line[160];

    AsciiSPrint (
      Line,
      sizeof (Line),
      "\r  ESC/F2 %a    F11/F7 Boot Menu    %a%s    starting in %u ",
      (mMenuOption != 0xFFFF) ? "Menu " : "Setup",
      (mInstallOsOption != 0xFFFF) ? "I Install an OS    " : "",
      (CHAR16 *)PcdGetPtr (PcdFirmwareVersionString),
      (UINT32)TimeoutRemain
      );
    SerialPortWrite ((UINT8 *)Line, AsciiStrLen (Line));
    DrawStatusBar (TimeoutRemain);
  }

  if (TimeoutRemain == 0) {
    gST->ConOut->EnableCursor (gST->ConOut, TRUE);
  }
}
