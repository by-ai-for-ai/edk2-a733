// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  AIC8800D80: the line between the chip layer (messages, firmware start, scan, join, data) and the bus the chip
  sits on. The chip speaks the same messages over SDIO and over USB; what differs is how a frame gets to it, how
  frames come back, how "room to send" is known, and a few framing details. Each bus provides one AIC_TRANSPORT.
**/

#ifndef AIC_TRANSPORT_H_
#define AIC_TRANSPORT_H_

typedef enum {
  AicRecvNothing,     ///< nothing waiting: the caller may wait a little and poll again
  AicRecvData,        ///< *Bytes of frames are in the buffer
  AicRecvError        ///< the bus failed or reported nonsense: give up this wait
} AIC_RECV_RESULT;

typedef struct {
  CONST CHAR8        *Name;
  CONST CHAR16       *FwDir;           ///< folder on a FAT volume that holds this bus's chip firmware files
  //
  // Framing. BlockFramed (SDIO): a CRC-8 in header byte 3, frames padded to 4 bytes and then to whole 512-byte
  // blocks. Otherwise (USB): byte 3 is zero and nothing is padded. RxDataAligned: received data packets are
  // rounded up to 4 bytes inside a read.
  //
  BOOLEAN            BlockFramed;
  BOOLEAN            RxDataAligned;
  UINTN              PollGapUs;        ///< how long to wait after AicRecvNothing
  UINT64             IdleGapNs;        ///< background polls: at least this long between two polls that find nothing

  /** Bring the bus and the chip's interface up, ready for the first message. Speed is a bus-specific hint. **/
  EFI_STATUS         (*Up)(IN UINTN Speed);

  /** The chip's firmware was just started: redo whatever interface setup the running firmware needs. **/
  EFI_STATUS         (*Started)(VOID);

  /** TRUE if a command can be sent now. **/
  BOOLEAN            (*CommandRoom)(VOID);

  /** TRUE if a data frame can be sent now (commands keep a reserve). **/
  BOOLEAN            (*DataRoom)(VOID);

  /** Send one finished frame. Frame is 4-byte aligned and Len is what the framing rules produced. **/
  EFI_STATUS         (*Send)(IN UINT8 *Frame, IN UINT32 Len, IN BOOLEAN Command);

  /**
    One poll for received frames into Buffer (Max bytes). WaitMs is how long the caller can afford to block in
    this poll (0: as short as the bus allows); ForMessage says the caller is waiting for a message reply, not data.
    A bus that does not block (SDIO) ignores both.
  **/
  AIC_RECV_RESULT    (*Recv)(OUT UINT32 *Buffer, IN UINT32 Max, OUT UINT32 *Bytes, IN UINTN WaitMs, IN BOOLEAN ForMessage);

  /** Put the chip back into its boot ROM state (after a failed bring-up, and before an OS takes over). **/
  VOID               (*Reset)(VOID);
} AIC_TRANSPORT;

extern CONST AIC_TRANSPORT  *gAicBus;          ///< the bus in use (AicDxe.c sets it before anything else runs)
extern CONST AIC_TRANSPORT  gAicSdioBus;       ///< AicSdioBus.c
extern CONST AIC_TRANSPORT  gAicUsbBus;        ///< AicUsbBus.c

#endif
