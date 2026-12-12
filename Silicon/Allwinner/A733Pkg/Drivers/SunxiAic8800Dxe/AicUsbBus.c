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
#define AIC_USB_RX_WAIT_MS   20            // a poll that finds nothing costs this long
#define AIC_USB_TX_WAIT_MS   1000

STATIC EFI_USB_IO_PROTOCOL  *mUsbIo;
STATIC UINT8                mEpOut;
STATIC UINT8                mEpIn;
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

STATIC
EFI_STATUS
UsbUp (
  IN UINTN  Speed
  )
{
  EFI_USB_INTERFACE_DESCRIPTOR  Intf;
  EFI_USB_ENDPOINT_DESCRIPTOR   Ep;
  UINT8                         I;
  EFI_STATUS                    Status;

  mUsbIo = NULL;
  Status = UsbFind (&mUsbIo, &mProduct);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: no a69c:8d80 device on USB (is the module powered?)\n"));
    return EFI_NOT_FOUND;
  }

  if (mProduct != AIC_USB_ROM) {
    //
    // The firmware is already running (left over from before a warm restart). Sending it back to its boot ROM
    // comes with the firmware-start stage.
    //
    DEBUG ((DEBUG_ERROR, "Aic8800: USB chip is already running its firmware (a69c:%04x)\n", mProduct));
    mUsbIo = NULL;
    return EFI_NOT_READY;
  }

  mEpOut = 0;
  mEpIn  = 0;
  Status = mUsbIo->UsbGetInterfaceDescriptor (mUsbIo, &Intf);
  for (I = 0; !EFI_ERROR (Status) && (I < Intf.NumEndpoints); I++) {
    if (EFI_ERROR (mUsbIo->UsbGetEndpointDescriptor (mUsbIo, I, &Ep)) || ((Ep.Attributes & 3) != 2)) {
      continue;                 // bulk only
    }

    if (((Ep.EndpointAddress & 0x80) != 0) && (mEpIn == 0)) {
      mEpIn = Ep.EndpointAddress;
    } else if (((Ep.EndpointAddress & 0x80) == 0) && (mEpOut == 0)) {
      mEpOut = Ep.EndpointAddress;
    }
  }

  if ((mEpIn == 0) || (mEpOut == 0)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: USB endpoints not found (%r, %u endpoints)\n", Status, Intf.NumEndpoints));
    mUsbIo = NULL;
    return EFI_DEVICE_ERROR;
  }

  DEBUG ((DEBUG_ERROR, "Aic8800: USB a69c:%04x, bulk out %02x, bulk in %02x\n", mProduct, mEpOut, mEpIn));
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
UsbStarted (
  VOID
  )
{
  return EFI_UNSUPPORTED;       // the 8d80 -> 8d81 re-appearance: next stage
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

  N      = Len;
  Status = mUsbIo->UsbBulkTransfer (mUsbIo, mEpOut, Frame, &N, AIC_USB_TX_WAIT_MS, &UsbStatus);
  if (EFI_ERROR (Status) || (N != Len)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: USB send %u bytes: %r, sent %u, usb status %x\n", Len, Status, (UINT32)N, UsbStatus));
    return EFI_ERROR (Status) ? Status : EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
AIC_RECV_RESULT
UsbRecv (
  OUT UINT32  *Buffer,
  IN  UINT32  Max,
  OUT UINT32  *Bytes
  )
{
  UINTN       N;
  UINT32      UsbStatus;
  EFI_STATUS  Status;

  if (mUsbIo == NULL) {
    return AicRecvError;
  }

  N      = MIN (Max, AIC_USB_RX_REQUEST);
  Status = mUsbIo->UsbBulkTransfer (mUsbIo, mEpIn, Buffer, &N, AIC_USB_RX_WAIT_MS, &UsbStatus);    // never 0: 0 waits forever
  if (Status == EFI_TIMEOUT) {
    return AicRecvNothing;
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: USB receive: %r, usb status %x\n", Status, UsbStatus));
    return AicRecvError;
  }

  if (N == 0) {
    return AicRecvNothing;
  }

  *Bytes = (UINT32)N;
  return AicRecvData;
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
  mUsbIo = NULL;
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
  0,                  // PollGapUs: a poll that finds nothing already waited AIC_USB_RX_WAIT_MS
  UsbUp,
  UsbStarted,
  UsbRoom,
  UsbRoom,
  UsbSend,
  UsbRecv,
  UsbReset
};
