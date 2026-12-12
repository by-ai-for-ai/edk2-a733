/** @file
  InstallOs - "Install an OS" from the firmware: shared declarations.

  Milestone 3 of docs/ports/OS-INSTALLER-PLAN.md: bring up the network, fetch the
  signed manifest, verify its RSA-PSS signature against keys built into the
  firmware, list the OSes for this board, and log every step as one JSON line.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef INSTALL_OS_H_
#define INSTALL_OS_H_

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/ByaiGfxLib.h>

#include "ByaiJson.h"

//
// Every line the installer prints goes through UiPrint (InstallOsUi.c): to the console as before in text mode;
// in graphical mode to the serial terminals (unchanged text, so the test harnesses and a headless user see the
// same transcript) and into the on-screen log panel, never to the text console that would paint over the screen.
//
UINTN
EFIAPI
UiPrint (
  IN CONST CHAR16  *Format,
  ...
  );

#define Print  UiPrint

#define INSTALLOS_MANIFEST_MAX  (256 * 1024)   // manifest bytes accepted before verification
#define INSTALLOS_SIG_MAX       4096           // fetch buffer for the .sig (must then equal the modulus size)
#define INSTALLOS_URL_MAX       512

//
// Install log (one JSON object per line on the console/UART, prefixed "BYAI-LOG ", and kept in a RAM ring).
// Steps and error classes are fixed vocabularies (see the plan); free text only in ctx "msg".
//
typedef struct {
  CHAR8    Buf[768];
  UINTN    Used;
  BOOLEAN  First;
  BOOLEAN  Overflow;
} INSTALLOS_CTX;

VOID
LogInit (
  VOID
  );

VOID
CtxBegin (
  OUT INSTALLOS_CTX  *Ctx
  );

VOID
CtxStr (
  IN OUT INSTALLOS_CTX  *Ctx,
  IN     CONST CHAR8    *Key,
  IN     CONST CHAR8    *Value
  );

VOID
CtxU64 (
  IN OUT INSTALLOS_CTX  *Ctx,
  IN     CONST CHAR8    *Key,
  IN     UINT64         Value
  );

/**
  Emit one event. Err is one of the fixed classes or NULL for success. Ctx may be NULL.
**/
VOID
LogEvent (
  IN CONST CHAR8    *Step,
  IN CONST CHAR8    *Err,
  IN EFI_STATUS     Status,
  IN INSTALLOS_CTX  *Ctx  OPTIONAL
  );

UINT64
ElapsedMs (
  VOID
  );

//
// Network.
//
EFI_STATUS
NetBringUp (
  OUT EFI_HANDLE  *NicHandle
  );

//
// How the installer gets its address, and which link it uses (the Network screen sets both).
//
typedef struct {
  BOOLEAN    Manual;          // FALSE: ask the router (DHCP)
  UINT8      Address[4];
  UINT8      Netmask[4];
  UINT8      Router[4];
  UINT8      NameServer[4];
} NET_ADDRESSING;

#define NET_USE_ANY    0
#define NET_USE_CABLE  1
#define NET_USE_WIFI   2

VOID
NetChoose (
  IN UINTN                 Use,
  IN CONST NET_ADDRESSING  *Addressing
  );

BOOLEAN
NetWiredLinkUp (
  IN UINTN  WaitMs
  );

//
// InstallOsWifi.c: the Wi-Fi step on boards whose firmware has a Wi-Fi driver.
//
BOOLEAN
WifiAvailable (
  VOID
  );

/**
  Scan for networks: prints the numbered list (text side) and fills the rows for the graphical list.
  Returns the number of networks (0 also when the Wi-Fi did not start: *Status says why).
**/
UINTN
WifiScanList (
  OUT CONST BYAI_UI_ITEM  **Items,
  OUT EFI_STATUS          *Status
  );

/**
  Join network Number (1-based, from the last WifiScanList): asks for the password when one is needed.
  EFI_SUCCESS joined; EFI_ABORTED Esc at the password; EFI_UNSUPPORTED security the firmware cannot join; else the
  join failed (Why says so in one line).
**/
EFI_STATUS
WifiJoinNumber (
  IN  UINTN  Number,
  OUT CHAR8  *Why,
  IN  UINTN  WhySize
  );

EFI_STATUS
WifiJoinInteractive (
  VOID
  );

/**
  HTTP GET Url into Buf (at most BufSize bytes). *Got = bytes received. Fails with EFI_BAD_BUFFER_SIZE if the
  body is larger than BufSize (the transfer is abandoned), EFI_NOT_FOUND for a non-200 status.
**/
EFI_STATUS
HttpGetToMemory (
  IN  CHAR16       *Url,
  IN  UINT64       RangeStart,
  IN  UINT64       RangeLength,       // 0 = whole resource (expects 200), else exactly this range (expects 206)
  OUT UINT8        *Buf,
  IN  UINTN        BufSize,
  OUT UINTN        *Got,
  IN  CONST CHAR8  *Step  OPTIONAL    // NULL: log failures only (as BLOCK_FETCH)
  );

//
// Manifest signature.
//
typedef struct {
  CONST UINT8    *N;
  UINTN          NSize;
  CONST UINT8    *E;
  UINTN          ESize;
  CONST UINT8    *Id;          // 8 bytes: SHA-256(DER public key)[0..7]
  CONST CHAR8    *Label;
} INSTALLOS_KEY;

/**
  Verify Sig over Manifest against every built-in key. On success *KeyUsed points at the key that verified.
**/
EFI_STATUS
ManifestVerify (
  IN  CONST UINT8          *Manifest,
  IN  UINTN                ManifestSize,
  IN  CONST UINT8          *Sig,
  IN  UINTN                SigSize,
  OUT CONST INSTALLOS_KEY  **KeyUsed
  );

UINTN
ManifestKeyCount (
  VOID
  );

//
// Image pipeline (InstallOsImage.c): fetch -> verify -> decode -> verify per .xz block, then hand each verified
// raw block to the sink. Without a sink it is the dry run: nothing is written anywhere. With one, every block is
// written, the sink is flushed, then every block is read back and checked against the manifest.
//
typedef
EFI_STATUS
(*IMAGE_WRITE_FN)(
  IN VOID        *Context,
  IN UINT64      Offset,
  IN CONST VOID  *Data,
  IN UINTN       Size
  );

typedef
EFI_STATUS
(*IMAGE_READ_FN)(
  IN  VOID    *Context,
  IN  UINT64  Offset,
  OUT VOID    *Data,
  IN  UINTN   Size
  );

typedef
EFI_STATUS
(*IMAGE_FLUSH_FN)(
  IN VOID  *Context
  );

typedef struct {
  IMAGE_WRITE_FN    Write;
  IMAGE_FLUSH_FN    Flush;
  IMAGE_READ_FN     Read;       // the read-back pass; Data is page aligned and as large as the block
  VOID              *Context;
} IMAGE_SINK;

/**
  raw_size and the disk layout facts of OS entry Os (validated). FALSE if the entry lacks them.
**/
BOOLEAN
ImageInfo (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tok,
  IN  INTN                   Count,
  IN  INTN                   Os,
  OUT UINT64                 *RawSize,
  OUT UINT64                 *FirstDataLba
  );

EFI_STATUS
ImageInstall (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tok,
  IN INTN                   Count,
  IN INTN                   Os,
  IN CONST IMAGE_SINK       *Sink    OPTIONAL
  );

//
// Install targets (InstallOsTarget.c): whole disks the image may be written to.
//
typedef enum {
  TargetUsb,
  TargetSd,
  TargetNvme
} TARGET_KIND;

#define TARGET_MAX  12

//
// Disk ID (MBR signature) of images that take their root from the disk GRUB booted from (build-ubuntu-image.sh).
// Only such an image gets a fresh random disk ID at commit; older images (0xa7330004) have their ID written into
// grub.cfg and keep it.
//
#define INSTALLOS_IMAGE_SIG_UNIQUE  0xA7330005u

typedef struct {
  EFI_HANDLE    Handle;
  TARGET_KIND   Kind;
  UINT64        Bytes;
  UINT32        BlockSize;
  UINT32        DiskSig;          // MBR disk signature now on the disk (0: none)
  BOOLEAN       HasPartTable;
  BOOLEAN       HasPartitions;    // at least one of the four MBR entries is in use
  BOOLEAN       HasFirmware;      // an Allwinner boot0 ("eGON.BT0") sits in the gap before the first partition
  BOOLEAN       Usable;
  CONST CHAR16  *Why;             // why it is not usable
  CHAR16        Name[64];
  CHAR16        *PathText;        // device path text, FreePool'd by TargetFreeList
} INSTALL_TARGET;

typedef struct {
  INSTALL_TARGET  *T;
  EFI_HANDLE      ImageHandle;
  VOID            *BlockIo;       // EFI_BLOCK_IO_PROTOCOL, opened exclusively
  UINT32          MediaId;
  UINT32          BlockSize;
  UINT64          RawSize;
  UINT64          GapEnd;         // first sector after the preserved firmware area (0: nothing preserved)
  UINT8           *Sector0;       // the image's sector 0: written last, by TargetCommit
  UINT8           *Sector0Held;   // what was written in its place (partition table zeroed)
  UINT8           *Bounce;
  UINT8           FwShaBefore[32];
  UINT32          NewDiskSig;     // written over the image's disk ID by TargetCommit (0: keep the image's)
  BOOLEAN         HaveSector0;
  BOOLEAN         Opened;
  BOOLEAN         Flushed;
  UINT64          WriteMs;
  UINT64          ReadMs;
  UINT64          WriteBytes;
  UINT64          ReadBytes;
} TARGET_WRITER;

UINTN
TargetScan (
  IN  EFI_HANDLE      ImageHandle,
  IN  UINT64          MinBytes,
  IN  BOOLEAN         AllowFirmwareCard,
  OUT INSTALL_TARGET  *List,
  IN  UINTN           Max
  );

VOID
TargetFreeList (
  IN INSTALL_TARGET  *List,
  IN UINTN           Count
  );

CONST CHAR16 *
TargetKindName (
  IN TARGET_KIND  Kind
  );

EFI_STATUS
TargetBegin (
  IN  INSTALL_TARGET  *T,
  IN  EFI_HANDLE      ImageHandle,
  IN  UINT64          RawSize,
  IN  UINT64          FirstDataLba,
  OUT TARGET_WRITER   *W
  );

EFI_STATUS
TargetWrite (
  IN VOID        *Context,
  IN UINT64      Offset,
  IN CONST VOID  *Data,
  IN UINTN       Size
  );

EFI_STATUS
TargetFlush (
  IN VOID  *Context
  );

EFI_STATUS
TargetRead (
  IN  VOID    *Context,
  IN  UINT64  Offset,
  OUT VOID    *Data,
  IN  UINTN   Size
  );

EFI_STATUS
TargetCommit (
  IN TARGET_WRITER  *W
  );

VOID
TargetEnd (
  IN TARGET_WRITER  *W
  );

/**
  Save the install log as \EFI\byai\install-<sid>.jsonl on the first FAT volume of disk T (best effort).
**/
EFI_STATUS
TargetSaveLog (
  IN INSTALL_TARGET  *T
  );

/**
  Copy \aic8800d80 (the Wi-Fi chip firmware the card maker puts on the firmware card) from another disk's FAT volume
  to the ESP of disk T, so the installed system can install it without a network. EFI_NOT_FOUND = no source folder.
**/
EFI_STATUS
TargetCopyWifiFirmware (
  IN  INSTALL_TARGET  *T,
  OUT UINTN           *FilesCopied
  );

//
// Log ring access (InstallOsLog.c).
//
CONST CHAR8 *
LogRing (
  OUT UINTN  *Size
  );

CONST CHAR8 *
LogSid (
  VOID
  );

//
// InstallOsUi.c: the installer's screens. Graphical (ByaiGfxLib) when the board has a display, and always the
// plain coloured text on the serial port.
//
typedef enum {
  UiNormal,
  UiTitle,
  UiStrong,
  UiGood,
  UiWarn,
  UiBad,
  UiDim,
  UiAccent
} UI_KIND;

typedef enum {
  UiPickChosen,     // *Number = 1-based number among the rows that can be chosen
  UiPickEsc,
  UiPickRescan,     // "R", or Enter on a list with nothing to choose
  UiPickInvalid     // typed something that is not a number on the list
} UI_PICK;

VOID
UiColor (
  IN UI_KIND  Kind
  );

VOID
UiBanner (
  VOID
  );

UINTN
UiCols (
  VOID
  );

VOID
UiHeading (
  IN CONST CHAR16  *Text
  );

VOID
UiBar (
  IN UINT64  Done,
  IN UINT64  Total,
  IN UINTN   Width
  );

/**
  Text mode only for this run (Shell option --text), and screenshots of every screen to the volume the installer
  was started from (Shell option --shots; for checking the screens on a board nobody is looking at).
**/
VOID
UiOptions (
  IN EFI_HANDLE  ImageHandle,
  IN BOOLEAN     TextOnly,
  IN BOOLEAN     Shots
  );

BOOLEAN
UiGraphical (
  VOID
  );

/**
  Graphical mode: show the log panel again (while something slow runs and prints what it is doing).
**/
VOID
UiShowLog (
  VOID
  );

VOID
UiStep (
  IN UINTN  Step
  );

/**
  Read one line (echoed, Backspace edits). FALSE if Esc was pressed. Shows the log panel in graphical mode.
**/
BOOLEAN
UiReadLine (
  OUT CHAR16  *Buf,
  IN  UINTN   Max
  );

VOID
UiWaitKey (
  IN UINTN  Seconds
  );

/**
  Let the user choose one row. Text mode: reads a line, as the installer always did. Graphical mode: a list with
  a details pane; arrows and Enter, or a number and Enter (what a serial user or a test harness types).
**/
UI_PICK
UiPick (
  IN  UINTN               Step,
  IN  CONST CHAR8         *Heading,
  IN  CONST CHAR8         *Sub,
  IN  CONST BYAI_UI_ITEM  *Items,
  IN  UINTN               Count,
  IN  BOOLEAN             Rescan,
  IN  CONST CHAR8         *Notice   OPTIONAL,
  OUT UINTN               *Number
  );

//
// One tab of the operating system catalogue: a family name and its rows. A row's Number is what the user types
// for it (the number on the serial list); rows with Disabled set are placeholders.
//
typedef struct {
  CONST CHAR8           *Name;
  CONST BYAI_UI_ITEM    *Items;
  UINTN                 Count;
} UI_TAB;

/**
  Choose an operating system from a catalogue with one tab per family. Text mode and the serial port: a number,
  as before. Graphical mode adds Left/Right for the family and Up/Down for the row. Total is the highest number.
**/
UI_PICK
UiPickCatalog (
  IN     UINTN         Step,
  IN     CONST CHAR8   *Heading,
  IN     CONST CHAR8   *Sub,
  IN     CONST UI_TAB  *Tabs,
  IN     UINTN         TabCount,
  IN     UINTN         Total,
  IN     CONST CHAR8   *Notice      OPTIONAL,
  IN     BOOLEAN       Rescan,
  IN OUT UINTN         *Tab         OPTIONAL,
  IN     UINTN         AutoSeconds,
  IN     UINTN         AutoNumber,
  OUT    UINTN         *Number
  );

//
// What the side pane says while a field of a form is highlighted: a short explanation and up to three
// label/value lines (examples, the usual value).
//
typedef struct {
  CONST CHAR8     *Help;
  BYAI_UI_FACT    Fact[3];
  UINTN           FactCount;
} UI_FIELD_HELP;

/**
  Graphical mode only: edit a column of short text fields (addresses). Field 0 is a two-way switch (Left/Right)
  between Choice[0] and Choice[1]; while *Second is FALSE the other fields are shown but cannot be edited.
  TRUE: Enter (apply); FALSE: Esc.
**/
BOOLEAN
UiEditFields (
  IN     CONST CHAR8         *Heading,
  IN     CONST CHAR8         *Sub,
  IN     CONST CHAR8 *CONST  *Labels,
  IN OUT CHAR8               (*Values)[20],
  IN     UINTN               Count,
  IN     CONST CHAR8 *CONST  *Choice,
  IN OUT BOOLEAN             *Second,
  IN     CONST UI_FIELD_HELP *Help
  );

/**
  Ask for a secret (the Wi-Fi password): printable ASCII, shown as '*' (Tab shows or hides it on the display),
  Backspace edits. FALSE if Esc was pressed. Status is a line under the box (why the last try failed), StatusBad
  colours it as an error. In graphical mode the box stays up, saying Busy, while the caller acts on the answer.
**/
BOOLEAN
UiAskSecret (
  IN  CONST CHAR8         *Heading,
  IN  CONST CHAR8         *Sub,
  IN  CONST CHAR8         *Status     OPTIONAL,
  IN  BOOLEAN             StatusBad,
  IN  CONST CHAR8         *Busy,
  IN  CONST BYAI_UI_ITEM  *About,
  OUT CHAR8               *Buf,
  IN  UINTN               Max
  );

/**
  The "type ERASE" confirmation. TRUE only if exactly ERASE was typed and Enter pressed.
**/
BOOLEAN
UiConfirmErase (
  IN CONST CHAR8  *Drive,
  IN CONST CHAR8  *DriveDetail,
  IN CONST CHAR8  *Os,
  IN CONST CHAR8  *Note   OPTIONAL
  );

VOID
UiProgressTitle (
  IN CONST CHAR8  *Title
  );

VOID
UiProgress (
  IN CONST CHAR16  *What,
  IN UINTN         Block,
  IN UINTN         Blocks,
  IN UINT64        Done,
  IN UINT64        Total,
  IN UINT64        Ms
  );

/**
  Graphical mode: the closing screen (the chip, a title, up to four lines). Text mode: nothing (already printed).
**/
VOID
UiResult (
  IN BOOLEAN       Good,
  IN CONST CHAR16  *Title,
  IN CONST CHAR16  *Line1   OPTIONAL,
  IN CONST CHAR16  *Line2   OPTIONAL,
  IN CONST CHAR16  *Line3   OPTIONAL,
  IN CONST CHAR8   *KeyHint
  );

VOID
UiEnd (
  VOID
  );

#endif
