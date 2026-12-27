/** @file
  ByaiGfxLib: display, surface and serial-only text for the graphical screens (see ByaiGfxLib.h).

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/ByaiGfxLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/PlatformLogo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/SimpleTextOut.h>
#include <Protocol/DevicePath.h>

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL  *mGop;
STATIC BYAI_SURFACE                  mSurface;
STATIC UINTN                         mPages;
STATIC UINT32                        *mBase;
STATIC UINT32                        *mArt;        // the boot artwork, kept until the opening transition has played
STATIC INT32                         mArtW;
STATIC INT32                         mArtH;
STATIC CHAR8                         mBoard[64];
STATIC CHAR8                         mVersion[40];

#define TERMINAL_MAX  4
STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *mTerm[TERMINAL_MAX];
STATIC UINTN                            mTermCount;
STATIC BOOLEAN                          mTermScanned;

/**
  The serial terminals: every text output that is neither the console multiplexer nor a display.
**/
STATIC
VOID
FindTerminals (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       I;
  VOID        *Any;

  if (mTermScanned) {
    return;
  }

  mTermScanned = TRUE;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleTextOutProtocolGuid, NULL, &Count, &Handles))) {
    return;
  }

  for (I = 0; (I < Count) && (mTermCount < TERMINAL_MAX); I++) {
    if ((Handles[I] == gST->ConsoleOutHandle) ||
        !EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiGraphicsOutputProtocolGuid, &Any)) ||
        EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiDevicePathProtocolGuid, &Any)))
    {
      continue;
    }

    if (!EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleTextOutProtocolGuid, (VOID **)&mTerm[mTermCount]))) {
      mTermCount++;
    }
  }

  FreePool (Handles);
}

VOID
EFIAPI
ByaiGfxSerialWrite (
  IN CONST CHAR16  *Text
  )
{
  UINTN  I;

  FindTerminals ();
  for (I = 0; I < mTermCount; I++) {
    mTerm[I]->OutputString (mTerm[I], (CHAR16 *)Text);
  }
}

VOID
EFIAPI
ByaiGfxSerialAttribute (
  IN UINTN  Attribute
  )
{
  UINTN  I;

  FindTerminals ();
  for (I = 0; I < mTermCount; I++) {
    mTerm[I]->SetAttribute (mTerm[I], Attribute);
  }
}

EFI_STATUS
EFIAPI
ByaiGfxOpen (
  OUT BYAI_SURFACE    **Surface,
  OUT BYAI_UI_CHROME  *Chrome
  )
{
  EDKII_PLATFORM_LOGO_PROTOCOL           *Logo;
  EDKII_PLATFORM_LOGO_DISPLAY_ATTRIBUTE  Attribute;
  EFI_IMAGE_INPUT                        Image;
  UINT32                                 Instance;
  INTN                                   OffX;
  INTN                                   OffY;
  CONST CHAR16                           *Vendor;
  CONST CHAR16                           *Version;
  UINTN                                  I;

  // The firmware uses the library's own header title and version word (callers pass a struct from the stack).
  Chrome->Title       = NULL;
  Chrome->VersionWord = NULL;

  if (mSurface.Px == NULL) {
    if (EFI_ERROR (gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&mGop)) &&
        EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&mGop)))
    {
      return EFI_UNSUPPORTED;
    }

    if ((mGop->Mode->Info->HorizontalResolution < 1280) || (mGop->Mode->Info->VerticalResolution < 720) ||
        (mGop->Mode->Info->HorizontalResolution > 4096) || (mGop->Mode->Info->VerticalResolution > 2400))
    {
      return EFI_UNSUPPORTED;
    }

    mSurface.W  = (INT32)mGop->Mode->Info->HorizontalResolution;
    mSurface.H  = (INT32)mGop->Mode->Info->VerticalResolution;
    mPages      = EFI_SIZE_TO_PAGES ((UINTN)mSurface.W * (UINTN)mSurface.H * sizeof (UINT32));
    mSurface.Px = AllocatePages (mPages);
    if (mSurface.Px == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }

    GfxDirtyReset (&mSurface);

    //
    // The boot artwork, straight from the firmware's logo driver (no second copy in this module).
    //
    ZeroMem (&Image, sizeof (Image));
    Instance = 0;
    if (!EFI_ERROR (gBS->LocateProtocol (&gEdkiiPlatformLogoProtocolGuid, NULL, (VOID **)&Logo)) &&
        !EFI_ERROR (Logo->GetImage (Logo, &Instance, &Image, &Attribute, &OffX, &OffY)) &&
        (Image.Bitmap != NULL))
    {
      Chrome->Art  = (UINT32 *)Image.Bitmap;
      Chrome->ArtW = Image.Width;
      Chrome->ArtH = Image.Height;
    } else {
      Chrome->Art = NULL;
    }

    //
    // The background every screen shares, made once: redraws copy it.
    //
    Chrome->Base = NULL;
    mBase        = AllocatePages (mPages);
    if (mBase != NULL) {
      BYAI_SURFACE  Tmp;

      Tmp    = mSurface;
      Tmp.Px = mBase;
      UiBuildBase (&Tmp, Chrome);
    }

    mArt  = (UINT32 *)Image.Bitmap;                // freed by ByaiGfxClose
    mArtW = Chrome->ArtW;
    mArtH = Chrome->ArtH;

    //
    // Board name: PcdFirmwareVendor is "<Board> EDK2 Port (by-ai-for-ai)".
    //
    Vendor = (CONST CHAR16 *)PcdGetPtr (PcdFirmwareVendor);
    for (I = 0; (Vendor != NULL) && (Vendor[I] != L'\0') && (I + 1 < sizeof (mBoard)); I++) {
      if (StrnCmp (&Vendor[I], L" EDK2", 5) == 0) {
        break;
      }

      mBoard[I] = ((Vendor[I] >= 0x20) && (Vendor[I] < 0x7F)) ? (CHAR8)Vendor[I] : '?';
    }

    mBoard[I] = '\0';
    Version   = (CONST CHAR16 *)PcdGetPtr (PcdFirmwareVersionString);
    for (I = 0; (Version != NULL) && (Version[I] != L'\0') && (I + 1 < sizeof (mVersion)); I++) {
      mVersion[I] = ((Version[I] >= 0x20) && (Version[I] < 0x7F)) ? (CHAR8)Version[I] : '?';
    }

    mVersion[I] = '\0';
  }

  Chrome->Board   = mBoard;
  Chrome->Version = mVersion;
  Chrome->Art     = NULL;
  Chrome->ArtW    = 0;
  Chrome->ArtH    = 0;
  Chrome->Base    = mBase;

  *Surface = &mSurface;
  return EFI_SUCCESS;
}

VOID
EFIAPI
ByaiGfxPresent (
  VOID
  )
{
  BYAI_SURFACE  *S;

  S = &mSurface;
  if ((S->Px == NULL) || (S->Dx1 <= S->Dx0) || (S->Dy1 <= S->Dy0)) {
    return;
  }

  mGop->Blt (
          mGop,
          (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)S->Px,
          EfiBltBufferToVideo,
          (UINTN)S->Dx0,
          (UINTN)S->Dy0,
          (UINTN)S->Dx0,
          (UINTN)S->Dy0,
          (UINTN)(S->Dx1 - S->Dx0),
          (UINTN)(S->Dy1 - S->Dy0),
          (UINTN)S->W * sizeof (UINT32)
          );
  GfxDirtyReset (S);
}

#define INTRO_OUT_FRAMES  16
#define INTRO_IN_FRAMES   10
#define INTRO_FRAME_US    28000

BOOLEAN
EFIAPI
ByaiGfxIntroOut (
  IN UINTN  HoldMs
  )
{
  EFI_INPUT_KEY  Key;
  UINTN          Waited;
  BYAI_SURFACE   *S;
  INT32         Cx;
  INT32         Cy;
  INT32         Far;
  INT32         R;
  INT32         I;
  INT32         N;

  S = &mSurface;
  if ((S->Px == NULL) || (mArt == NULL)) {
    return FALSE;
  }

  //
  // Start from the artwork as the boot screen shows it, so the bloom grows out of the picture already there.
  //
  GfxBackdrop (S, mArt, mArtW, mArtH, 256);
  ByaiGfxPresent ();
  gBS->Stall (120000);
  for (Waited = 0; Waited < HoldMs; Waited += 50) {
    if (!EFI_ERROR (gBS->CheckEvent (gST->ConIn->WaitForKey))) {
      gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
      break;
    }

    gBS->Stall (50000);
  }

  //
  // The chip sits a little below the middle of the artwork. The radius grows slowly at first and then fast
  // (cubic), until it passes the farthest corner.
  //
  Cx  = S->W / 2;
  Cy  = S->H / 2 + mArtH * 23 / 1080;
  Far = S->W / 2 + S->H / 2 + 160;
  for (I = 1; I <= INTRO_OUT_FRAMES; I++) {
    N = I * I * I;
    R = 70 + (INT32)(((INT64)(Far - 70) * N) / (INTRO_OUT_FRAMES * INTRO_OUT_FRAMES * INTRO_OUT_FRAMES));
    GfxBloom (S, mArt, mArtW, mArtH, Cx, Cy, R, R / 2 + 30);
    ByaiGfxPresent ();
    gBS->Stall (INTRO_FRAME_US);
  }

  GfxFill (S, 0, 0, S->W, S->H, 0xFFFFFF, 255);
  ByaiGfxPresent ();
  return TRUE;
}

VOID
EFIAPI
ByaiGfxIntroIn (
  VOID
  )
{
  BYAI_SURFACE  *S;
  UINT32        *Final;
  INT32         I;

  S = &mSurface;
  if (S->Px == NULL) {
    return;
  }

  Final = AllocatePages (mPages);
  if (Final != NULL) {
    CopyMem (Final, S->Px, (UINTN)S->W * (UINTN)S->H * sizeof (UINT32));
    for (I = 1; I < INTRO_IN_FRAMES; I++) {
      GfxFade (S, NULL, Final, (UINT32)(I * 256 / INTRO_IN_FRAMES));
      ByaiGfxPresent ();
      gBS->Stall (INTRO_FRAME_US);
    }

    CopyMem (S->Px, Final, (UINTN)S->W * (UINTN)S->H * sizeof (UINT32));
    S->Dx0 = 0;
    S->Dy0 = 0;
    S->Dx1 = S->W;
    S->Dy1 = S->H;
    FreePages (Final, mPages);
  }

  ByaiGfxPresent ();
}

VOID
EFIAPI
ByaiGfxClose (
  IN BOOLEAN  Clear
  )
{
  if (mSurface.Px == NULL) {
    return;
  }

  FreePages (mSurface.Px, mPages);
  mSurface.Px = NULL;
  if (mBase != NULL) {
    FreePages (mBase, mPages);
    mBase = NULL;
  }

  if (mArt != NULL) {
    FreePool (mArt);
    mArt = NULL;
  }

  if (Clear) {
    gST->ConOut->ClearScreen (gST->ConOut);
  }
}

#define OUTRO_UP_FRAMES    8
#define OUTRO_DOWN_FRAMES  8

VOID
EFIAPI
ByaiGfxOutro (
  VOID
  )
{
  BYAI_SURFACE  *S;
  UINT32        *Start;
  INT32         I;
  INT32         N;
  INT32         K;

  S = &mSurface;
  if (S->Px == NULL) {
    return;
  }

  Start = AllocatePages (mPages);
  if (Start != NULL) {
    N = S->W * S->H;
    CopyMem (Start, S->Px, (UINTN)N * sizeof (UINT32));
    for (I = 1; I <= OUTRO_UP_FRAMES; I++) {
      for (K = 0; K < N; K++) {
        S->Px[K] = GfxMix (Start[K] & 0xFFFFFF, 0xFFFFFF, (UINT32)(I * 256 / OUTRO_UP_FRAMES));
      }

      S->Dx0 = 0;
      S->Dy0 = 0;
      S->Dx1 = S->W;
      S->Dy1 = S->H;
      ByaiGfxPresent ();
      gBS->Stall (INTRO_FRAME_US);
    }

    FreePages (Start, mPages);
  }

  for (I = 1; I <= OUTRO_DOWN_FRAMES; I++) {
    GfxFill (S, 0, 0, S->W, S->H, GfxMix (0xFFFFFF, 0x000000, (UINT32)(I * 256 / OUTRO_DOWN_FRAMES)), 255);
    ByaiGfxPresent ();
    gBS->Stall (INTRO_FRAME_US);
  }

  ByaiGfxClose (TRUE);
}

VOID
EFIAPI
ByaiGfxBootFx (
  VOID
  )
{
  BYAI_SURFACE    *S;
  BYAI_UI_CHROME  Chrome;

  if (EFI_ERROR (ByaiGfxOpen (&S, &Chrome))) {
    return;
  }

  if (ByaiGfxIntroOut (0)) {
    ByaiGfxOutro ();
  } else {
    ByaiGfxClose (FALSE);
  }
}

#pragma pack(1)
typedef struct {
  UINT16    Type;
  UINT32    FileSize;
  UINT32    Reserved;
  UINT32    DataOffset;
  UINT32    HeaderSize;
  INT32     Width;
  INT32     Height;
  UINT16    Planes;
  UINT16    Bpp;
  UINT32    Compression;
  UINT32    ImageSize;
  UINT32    Ppm[2];
  UINT32    Colors[2];
} SHOT_BMP_HEADER;
#pragma pack()

EFI_STATUS
EFIAPI
ByaiGfxScreenshot (
  IN EFI_HANDLE    ImageHandle,
  IN CONST CHAR16  *Name
  )
{
  EFI_STATUS                       Status;
  EFI_LOADED_IMAGE_PROTOCOL        *Li;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL    *Row;
  UINT8                            *Out;
  SHOT_BMP_HEADER                  *Hdr;
  UINTN                            W;
  UINTN                            H;
  UINTN                            X;
  UINTN                            Y;
  UINTN                            Size;
  UINT8                            *P;

  if (mSurface.Px == NULL) {
    return EFI_NOT_READY;
  }

  if (EFI_ERROR (gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Li)) ||
      (Li->DeviceHandle == NULL) ||
      EFI_ERROR (gBS->HandleProtocol (Li->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
      EFI_ERROR (Fs->OpenVolume (Fs, &Root)))
  {
    return EFI_NOT_FOUND;
  }

  W    = (UINTN)mSurface.W;
  H    = (UINTN)mSurface.H;
  Size = sizeof (*Hdr) + W * H * 3;
  Out  = AllocatePool (Size);
  Row  = AllocatePool (W * sizeof (*Row));
  if ((Out == NULL) || (Row == NULL)) {
    Root->Close (Root);
    return EFI_OUT_OF_RESOURCES;
  }

  Hdr = (SHOT_BMP_HEADER *)Out;
  ZeroMem (Hdr, sizeof (*Hdr));
  Hdr->Type       = 0x4D42;
  Hdr->FileSize   = (UINT32)Size;
  Hdr->DataOffset = sizeof (*Hdr);
  Hdr->HeaderSize = 40;
  Hdr->Width      = (INT32)W;
  Hdr->Height     = (INT32)H;
  Hdr->Planes     = 1;
  Hdr->Bpp        = 24;
  Hdr->ImageSize  = (UINT32)(W * H * 3);

  //
  // Read the display itself (not the surface), row by row, bottom row first as BMP wants. W is a multiple of 4
  // on every mode we accept in practice; rows are padded to 4 bytes otherwise, which W*3 already is for those.
  //
  P = Out + sizeof (*Hdr);
  for (Y = 0; Y < H; Y++) {
    mGop->Blt (mGop, Row, EfiBltVideoToBltBuffer, 0, H - 1 - Y, 0, 0, W, 1, 0);
    for (X = 0; X < W; X++) {
      *P++ = Row[X].Blue;
      *P++ = Row[X].Green;
      *P++ = Row[X].Red;
    }
  }

  Status = Root->Open (Root, &File, (CHAR16 *)Name, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
  if (!EFI_ERROR (Status)) {
    Status = File->Write (File, &Size, Out);
    File->Close (File);
  }

  Root->Close (Root);
  FreePool (Out);
  FreePool (Row);
  return Status;
}
