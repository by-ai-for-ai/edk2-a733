// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  AIC8800D80: the USB transport (Radxa Cubie A7A: the chip sits behind the on-board hub).

  The chip shows up twice. In its boot ROM it is a69c:8d80 with one vendor interface (bulk OUT, bulk IN); that is
  where messages to read and write memory and to start the firmware go. Framing is the SDIO framing without the
  CRC byte and without padding. This file finds the device among the handles the USB bus driver has already made
  (the bus driver binds nothing to a vendor-class interface, so the endpoints are free), and moves frames with
  synchronous bulk transfers.

  Facts from Radxa's vendor image on this board (lsusb, driver log) and the vendor driver's behaviour; no code
  from the GPL driver.
**/

#include "Aic8800Dxe.h"
#include "AicTransport.h"
#include <Protocol/UsbIo.h>

#define AIC_USB_VENDOR       0xA69C
#define AIC_USB_ROM          0x8D80        // boot ROM
#define AIC_USB_RUNNING      0x8D81        // firmware running (three interfaces; Wi-Fi is the vendor-class one)
#define AIC_USB_RX_REQUEST   4096          // one bulk-IN request: a multiple of the 512-byte packet size
#define AIC_USB_RX_WAIT_MS   50            // the longest one poll blocks
#define AIC_USB_TX_WAIT_MS   1000

STATIC EFI_USB_IO_PROTOCOL  *mUsbIo;
STATIC UINT8                mEpOut;       // data out (boot ROM: the only OUT endpoint, messages too)
STATIC UINT8                mEpIn;        // data in  (boot ROM: the only IN endpoint)
STATIC UINT8                mEpMsgOut;    // running firmware: messages out, 0 in the boot ROM
STATIC UINT8                mEpMsgIn;     // running firmware: messages in
STATIC UINT64               mLastMsgPoll; // ns of the last look at the message endpoint
STATIC UINT8                *mRxPage;     // page-aligned receive buffer: see UsbRecv

//
// Development timing, printed every 2 s while transfers happen: where the time on the bus goes.
//
STATIC UINT64  mStatStart;
STATIC UINT64  mStatInOkNs, mStatInEmptyNs, mStatOutNs;
STATIC UINT32  mStatInOk, mStatInEmpty, mStatOut, mStatInBytes;

STATIC
VOID
UsbStat (
  VOID
  )
{
  UINT64  Now;

  Now = GetTimeInNanoSecond (GetPerformanceCounter ());
  if (mStatStart == 0) {
    mStatStart = Now;
  }

  if (Now - mStatStart >= 2000000000ULL) {
    if (mStatInOk + mStatOut > 20) {
      DEBUG ((DEBUG_INFO, "Aic8800 usb 2s: in ok %u (%u KB, %u us each), in empty %u (%u us each), out %u (%u us each)\n",
              mStatInOk, mStatInBytes / 1024, (UINT32)DivU64x32 (mStatInOkNs, MAX (mStatInOk, 1) * 1000),
              mStatInEmpty, (UINT32)DivU64x32 (mStatInEmptyNs, MAX (mStatInEmpty, 1) * 1000),
              mStatOut, (UINT32)DivU64x32 (mStatOutNs, MAX (mStatOut, 1) * 1000)));
    }

    mStatStart  = Now;
    mStatInOkNs = mStatInEmptyNs = mStatOutNs = 0;
    mStatInOk   = mStatInEmpty = mStatOut = mStatInBytes = 0;
  }
}
STATIC UINT16               mProduct;

/**
  Find the chip among the USB devices. Returns its product ID through *Product.
**/
STATIC
EFI_STATUS
UsbFind (
  OUT EFI_USB_IO_PROTOCOL  **UsbIo,
  OUT UINT16               *Product
  )
{
  EFI_HANDLE                    *Handles;
  UINTN                         Count;
  UINTN                         I;
  EFI_USB_IO_PROTOCOL           *Io;
  EFI_USB_DEVICE_DESCRIPTOR     Dev;
  EFI_USB_INTERFACE_DESCRIPTOR  Intf;
  EFI_STATUS                    Status;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiUsbIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return EFI_NOT_FOUND;
  }

  Status = EFI_NOT_FOUND;
  for (I = 0; I < Count; I++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiUsbIoProtocolGuid, (VOID **)&Io)) ||
        EFI_ERROR (Io->UsbGetDeviceDescriptor (Io, &Dev)) ||
        (Dev.IdVendor != AIC_USB_VENDOR) ||
        ((Dev.IdProduct != AIC_USB_ROM) && (Dev.IdProduct != AIC_USB_RUNNING)) ||
        EFI_ERROR (Io->UsbGetInterfaceDescriptor (Io, &Intf)) ||
        (Intf.InterfaceClass != 0xFF))
    {
      continue;                 // on 8d81 the two Bluetooth interfaces are not vendor class: left alone
    }

    *UsbIo   = Io;
    *Product = Dev.IdProduct;
    Status   = EFI_SUCCESS;
    break;
  }

  FreePool (Handles);
  return Status;
}

//
// Wait until the chip is on the bus with the wanted product ID. The USB bus driver notices devices leaving and
// arriving from its own timer, so this only works below TPL_CALLBACK.
//
STATIC
EFI_STATUS
UsbWaitFor (
  IN UINT16  Want,
  IN UINTN   Ms
  )
{
  UINTN  T;

  for (T = 0; T < Ms; T += 20) {
    if (!EFI_ERROR (UsbFind (&mUsbIo, &mProduct)) && (mProduct == Want)) {
      return EFI_SUCCESS;
    }

    gBS->Stall (20000);
  }

  mUsbIo = NULL;
  return EFI_TIMEOUT;
}

//
// Take the bulk endpoints of the bound interface in descriptor order: the first OUT/IN pair carries data (and,
// in the boot ROM, everything); the running firmware has a second pair for messages.
//
STATIC
EFI_STATUS
UsbMapEndpoints (
  VOID
  )
{
  EFI_USB_INTERFACE_DESCRIPTOR  Intf;
  EFI_USB_ENDPOINT_DESCRIPTOR   Ep;
  UINT8                         I;
  EFI_STATUS                    Status;

  mEpOut    = 0;
  mEpIn     = 0;
  mEpMsgOut = 0;
  mEpMsgIn  = 0;
  Status    = mUsbIo->UsbGetInterfaceDescriptor (mUsbIo, &Intf);
  for (I = 0; !EFI_ERROR (Status) && (I < Intf.NumEndpoints); I++) {
    if (EFI_ERROR (mUsbIo->UsbGetEndpointDescriptor (mUsbIo, I, &Ep)) || ((Ep.Attributes & 3) != 2)) {
      continue;                 // bulk only
    }

    if ((Ep.EndpointAddress & 0x80) != 0) {
      if (mEpIn == 0) {
        mEpIn = Ep.EndpointAddress;
      } else if (mEpMsgIn == 0) {
        mEpMsgIn = Ep.EndpointAddress;
      }
    } else {
      if (mEpOut == 0) {
        mEpOut = Ep.EndpointAddress;
      } else if (mEpMsgOut == 0) {
        mEpMsgOut = Ep.EndpointAddress;
      }
    }
  }

  if ((mEpIn == 0) || (mEpOut == 0) || ((mProduct == AIC_USB_RUNNING) && ((mEpMsgIn == 0) || (mEpMsgOut == 0)))) {
    DEBUG ((DEBUG_ERROR, "Aic8800: USB endpoints not found (%r, %u endpoints)\n", Status, Intf.NumEndpoints));
    mUsbIo = NULL;
    return EFI_DEVICE_ERROR;
  }

  DEBUG ((DEBUG_ERROR, "Aic8800: USB a69c:%04x, data out %02x in %02x, messages out %02x in %02x\n",
          mProduct, mEpOut, mEpIn, mEpMsgOut, mEpMsgIn));
  return EFI_SUCCESS;
}

STATIC VOID UsbReset (VOID);

STATIC
EFI_STATUS
UsbUp (
  IN UINTN  Speed
  )
{
  EFI_STATUS  Status;

  mUsbIo = NULL;
  Status = UsbFind (&mUsbIo, &mProduct);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: no a69c:8d80 device on USB (is the module powered?)\n"));
    return EFI_NOT_FOUND;
  }

  if (mProduct != AIC_USB_ROM) {
    //
    // The firmware is still running from before a warm restart: pulse chip-enable and wait for the boot ROM.
    //
    DEBUG ((DEBUG_ERROR, "Aic8800: USB chip is running its firmware (a69c:%04x): back to the boot ROM\n", mProduct));
    UsbReset ();
    gBS->Stall (300000);
    Status = UsbWaitFor (AIC_USB_ROM, 5000);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "Aic8800: the chip did not return in its boot ROM\n"));
      return EFI_DEVICE_ERROR;
    }
  }

  return UsbMapEndpoints ();
}

//
// The firmware was just told to start: the chip leaves the bus (about 0.2 s later) and comes back as a69c:8d81
// (about 1.2 s after that).
//
STATIC
EFI_STATUS
UsbStarted (
  VOID
  )
{
  EFI_STATUS  Status;

  mUsbIo = NULL;
  gBS->Stall (300000);
  Status = UsbWaitFor (AIC_USB_RUNNING, 8000);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: the chip did not come back as a69c:8d81 after its firmware was started\n"));
    return EFI_DEVICE_ERROR;
  }

  gBS->Stall (100000);
  return UsbMapEndpoints ();
}

STATIC
BOOLEAN
UsbRoom (
  VOID
  )
{
  return (BOOLEAN)(mUsbIo != NULL);
}

STATIC
EFI_STATUS
UsbSend (
  IN UINT8    *Frame,
  IN UINT32   Len,
  IN BOOLEAN  Command
  )
{
  UINTN       N;
  UINT32      UsbStatus;
  EFI_STATUS  Status;

  if (mUsbIo == NULL) {
    return EFI_NOT_READY;
  }

  //
  // A transfer that is a whole number of 512-byte packets must end with an empty packet, and the firmware's xHCI
  // driver cannot send one. Four zero bytes after the frame end the transfer instead: the chip reads them as a
  // frame of length 0, which is "nothing more". Both callers' buffers have the room.
  //
  if ((Len % 512) == 0) {
    ZeroMem (Frame + Len, 4);
    Len += 4;
  }

  N      = Len;
  mStatOutNs -= GetTimeInNanoSecond (GetPerformanceCounter ());
  Status = mUsbIo->UsbBulkTransfer (mUsbIo, (Command && (mEpMsgOut != 0)) ? mEpMsgOut : mEpOut, Frame, &N, AIC_USB_TX_WAIT_MS, &UsbStatus);
  mStatOutNs += GetTimeInNanoSecond (GetPerformanceCounter ());
  mStatOut++;
  if (EFI_ERROR (Status) || (N != Len)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: USB send %u bytes: %r, sent %u, usb status %x\n", Len, Status, (UINT32)N, UsbStatus));
    return EFI_ERROR (Status) ? Status : EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

//
// One poll: the message endpoint and the data endpoint take turns going first, so neither starves the other.
//
STATIC
AIC_RECV_RESULT
UsbRecv (
  OUT UINT32  *Buffer,
  IN  UINT32  Max,
  OUT UINT32  *Bytes,
  IN  UINTN   WaitMs,
  IN  BOOLEAN ForMessage
  )
{
  UINTN       N;
  UINT32      UsbStatus;
  EFI_STATUS  Status;
  UINT8       Ep[2];
  UINTN       Wait[2];
  UINT64      T0;
  UINT64      Now;
  UINTN       I;
  UINTN       Count;

  if (mUsbIo == NULL) {
    return AicRecvError;
  }

  //
  // The USB host controller does not keep caches coherent: a receive buffer that is not aligned to the cache line
  // makes the DMA layer bounce every transfer through freshly allocated uncached pages (page-table changes each
  // time, a few hundred microseconds). One page-aligned page, copied out of, avoids that.
  //
  if ((mRxPage == NULL) && (AIC_USB_RX_REQUEST <= EFI_PAGE_SIZE)) {
    mRxPage = AllocatePages (1);
  }

  //
  // How long each endpoint may block. A transfer that times out costs the controller a stop-endpoint round trip,
  // so background polls (WaitMs 0) use the shortest timeout there is. Never 0: that waits forever.
  //
  UsbStat ();
  WaitMs     = MIN (MAX (WaitMs, 1), AIC_USB_RX_WAIT_MS);
  Now        = GetTimeInNanoSecond (GetPerformanceCounter ());
  if (mEpMsgIn == 0) {
    Ep[0]   = mEpIn;
    Wait[0] = WaitMs;
    Count   = 1;
  } else if (ForMessage) {
    Ep[0]   = mEpMsgIn;
    Wait[0] = WaitMs;
    Ep[1]   = mEpIn;
    Wait[1] = 1;
    Count   = 2;
  } else {
    //
    // Not waiting for a reply: this is where downloads happen. The chip hands over one frame per transfer, so the
    // data endpoint goes first and may block for WaitMs; the message endpoint is only looked at now and then (an
    // empty look costs a timed-out transfer). Every 200 ms it goes first, so a busy data endpoint cannot starve it.
    //
    if (Now - mLastMsgPoll >= 200000000ULL) {
      Ep[0]   = mEpMsgIn;
      Wait[0] = 1;
      Ep[1]   = mEpIn;
      Wait[1] = WaitMs;
      Count   = 2;
    } else {
      Ep[0]   = mEpIn;
      Wait[0] = WaitMs;
      Ep[1]   = mEpMsgIn;
      Wait[1] = 1;
      Count   = (Now - mLastMsgPoll >= 50000000ULL) ? 2 : 1;
    }
  }

  for (I = 0; I < Count; I++) {
    if (Ep[I] == mEpMsgIn) {
      mLastMsgPoll = Now;
    }

    N      = MIN (Max, AIC_USB_RX_REQUEST);
    T0     = GetTimeInNanoSecond (GetPerformanceCounter ());
    Status = mUsbIo->UsbBulkTransfer (mUsbIo, Ep[I], (mRxPage != NULL) ? mRxPage : (UINT8 *)Buffer, &N, Wait[I], &UsbStatus);
    if ((mRxPage != NULL) && (N != 0) && !EFI_ERROR (Status)) {
      CopyMem (Buffer, mRxPage, N);
    }

    T0     = GetTimeInNanoSecond (GetPerformanceCounter ()) - T0;
    if (Status == EFI_TIMEOUT) {
      mStatInEmptyNs += T0;
      mStatInEmpty++;
      continue;
    }

    mStatInOkNs += T0;
    mStatInOk++;
    mStatInBytes += (UINT32)N;

    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "Aic8800: USB receive on %02x: %r, usb status %x\n", Ep[I], Status, UsbStatus));
      return AicRecvError;
    }

    if (N != 0) {
      *Bytes = (UINT32)N;
      return AicRecvData;
    }
  }

  return AicRecvNothing;
}

//
// Drop and raise the module's chip-enable: the chip leaves the bus and comes back in its boot ROM.
//
STATIC
VOID
UsbReset (
  VOID
  )
{
  mUsbIo    = NULL;
  mEpMsgOut = 0;
  mEpMsgIn  = 0;
  if (gAicBoard->UsbWifiEnable.Present) {
    A733GpioSetOutput (&gAicBoard->UsbWifiEnable, (UINT8)!gAicBoard->UsbWifiEnable.Level);
    MicroSecondDelay (50000);
    A733GpioSetLevel (&gAicBoard->UsbWifiEnable, gAicBoard->UsbWifiEnable.Level);
  }
}

CONST AIC_TRANSPORT  gAicUsbBus = {
  "USB",
  L"aic8800d80-usb",  // FwDir: the USB build of the chip firmware (same file names as the SDIO set, different files)
  FALSE,              // BlockFramed
  FALSE,              // RxDataAligned
  0,                  // PollGapUs: a poll that finds nothing has already waited inside the transfer
  20000000,           // IdleGapNs: an empty poll costs two timed-out transfers, so at most 50 a second
  UsbUp,
  UsbStarted,
  UsbRoom,
  UsbRoom,
  UsbSend,
  UsbRecv,
  UsbReset
};
