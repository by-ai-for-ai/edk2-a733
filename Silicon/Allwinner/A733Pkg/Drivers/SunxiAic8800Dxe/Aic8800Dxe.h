// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  AIC8800D80 Wi-Fi over SDIO for the Allwinner A733 (Orange Pi Zero 3W): internal definitions.

  One chip per board, so the driver keeps its state in module globals. Every entry point (protocol calls, SNP, the
  poll timer) runs at TPL_CALLBACK, which serialises them; the receive dispatcher only latches state and queues
  frames, and anything that needs a command/confirm round trip is done by its caller after the dispatch.

  Protocol facts come from research/wifi/aic8800d80-sdio-protocol.md (with citations) and the Apache-2.0 aic8800
  crate; this file holds no vendor code.
**/

#ifndef AIC8800_DXE_H_
#define AIC8800_DXE_H_

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/BaseCryptLib.h>
#include <Library/A733BoardLib.h>
#include <Protocol/SimpleNetwork.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/Rng.h>
#include <Protocol/A733Wifi.h>
#include <Guid/FileInfo.h>

#include "AicTransport.h"

//
// SDIO transport (function 1, V3 register map)
//
#define AIC_BLOCK            512
#define AIC_F1_INT_ENABLE    0x00
#define AIC_F1_SLEEP         0x01      // bit 4: interface ready
#define AIC_F1_WAKEUP        0x02
#define AIC_F1_FLOW          0x03      // command/data credits, non-zero = room
#define AIC_F1_MISC_INT      0x04      // receive length / other interrupt
#define AIC_F1_BYTE_LEN      0x05
#define AIC_F1_BYTE_EN       0x07
#define AIC_F1_RD_FIFO       0x0F
#define AIC_F1_WR_FIFO       0x10
#define AIC_WAKEUP_VALUE     0x11
#define AIC_INTS_ENABLED     0x07

#define AIC_TYPE_DATA        0x00
#define AIC_TYPE_DATA_TX     0x01
#define AIC_TYPE_CMD_RSP     0x11
#define AIC_TYPE_DATA_CFM    0x12
#define AIC_TYPE_PRINT       0x13

//
// Messages: ID = task << 10 | index; the confirm is ID + 1.
//
#define AIC_TASK_MM          0
#define AIC_TASK_DBG         1
#define AIC_TASK_SCANU       4
#define AIC_TASK_ME          5
#define AIC_TASK_SM          6
#define AIC_TASK_DRV         100

#define AIC_MM_RESET            0x0000
#define AIC_MM_START            0x0002
#define AIC_MM_ADD_IF           0x0006
#define AIC_MM_KEY_ADD          0x0024
#define AIC_MM_SET_RF_CALIB     0x0069
#define AIC_MM_GET_MAC          0x0073
#define AIC_MM_TXPWR_LVL        0x0077
#define AIC_MM_STACK_START      0x007B
#define AIC_MM_FW_VERSION       0x0080
#define AIC_DBG_MEM_READ        0x0400
#define AIC_DBG_MEM_WRITE       0x0402
#define AIC_DBG_BLOCK_WRITE     0x040B
#define AIC_DBG_START_APP       0x040D
#define AIC_SCANU_START         0x1000
#define AIC_SCANU_DONE          0x1001
#define AIC_SCANU_RESULT_IND    0x1004
#define AIC_SCANU_STARTED       0x1009
#define AIC_ME_CONFIG           0x1400
#define AIC_ME_CHAN_CONFIG      0x1402
#define AIC_ME_SET_CTRL_PORT    0x1404
#define AIC_ME_SET_PS_MODE      0x1413     // {ps_state}: 0 off, 1 on, 2 dynamic
//
// HT capability info advertised in ME_CONFIG: bit 0 LDPC, bit 1 40 MHz channels, bit 5 short GI 20, bit 6 short
// GI 40. 0x0001 (LDPC only, the aic8800 crate's value) capped the link at HT20 (~3.2 MB/s TCP on 5 GHz).
//
#ifndef AIC_VHT
#define AIC_VHT                 1
#endif
#ifndef AIC_HT_CAPA
#define AIC_HT_CAPA             0x0063
#endif
#define AIC_SM_CONNECT          0x1800
#define AIC_SM_CONNECT_IND      0x1802
#define AIC_SM_DISCONNECT       0x1803
#define AIC_SM_DISCONNECT_IND   0x1805
#define AIC_WAIT_ANY            0xFFFF

#define AIC_FW_ADDR          0x00120000
#define AIC_CHIP_REV_ADDR    0x40500000
#define AIC_DBG_BLOCK_DATA   1024

#define AIC_MAX_NETWORKS     48
#define AIC_RXQ_DEPTH        512      // one 112-block read can carry hundreds of small frames
#define AIC_TXQ_DEPTH        32
#define AIC_FRAME_MAX        1600

typedef struct {
  A733_WIFI_NETWORK  Net;
  UINT8              Rsn[64];      // the access point's RSN IE (empty for open networks)
  UINT8              RsnLen;
  BOOLEAN            Privacy;      // capability bit 4
} AIC_BSS;

//
// Driver state (AicDxe.c)
//
extern BOOLEAN                       gAicChipUp;
extern UINT8                         gAicMac[6];
extern UINT8                         gAicVif;
extern UINT8                         gAicStaIdx;
extern UINT8                         gAicApMac[6];
extern BOOLEAN                       gAicLinkUp;          // keys in place, port open
extern EFI_HANDLE                    gAicNicHandle;
extern EFI_SIMPLE_NETWORK_PROTOCOL   gAicSnp;
extern EFI_SIMPLE_NETWORK_MODE       gAicSnpMode;
extern CONST A733_BOARD_DESC         *gAicBoard;

//
// Events latched by the receive dispatcher (AicChip.c)
//
extern BOOLEAN   gAicConnIndSeen;
extern UINT8     gAicConnInd[852];
extern UINT16    gAicConnIndLen;
extern BOOLEAN   gAicDiscSeen;
extern UINT16    gAicDiscReason;
extern UINTN     gAicTxCfmCount;
extern AIC_BSS   gAicBss[AIC_MAX_NETWORKS];
extern UINTN     gAicBssCount;

//
// AicSdio.c: the SMHC1 host and SDIO card bring-up
//
EFI_STATUS  AicSdioInit (VOID);
UINTN       AicSdioSetSpeed (IN UINTN Speed);
EFI_STATUS  AicCmd52 (IN UINT8 Func, IN UINT32 Addr, IN BOOLEAN Write, IN UINT8 In, OUT UINT8 *Out OPTIONAL);
UINT8       AicRd52 (IN UINT8 Func, IN UINT32 Addr);
EFI_STATUS  AicCmd53 (IN UINT8 Func, IN UINT32 Addr, IN BOOLEAN Write, IN OUT UINT32 *Buf, IN UINT32 Bytes);
VOID        AicChipResetPulse (VOID);

//
// AicChip.c: messages, receive dispatch, firmware bring-up, scan, connect
//
UINT8       AicCrc8 (IN CONST UINT8 *Data, IN UINTN Len);
BOOLEAN     AicRecvFor (IN UINT16 Want, IN UINTN TimeoutMs, OUT VOID *Param OPTIONAL, IN UINT16 ParamMax, OUT UINT16 *ParamLen OPTIONAL);
EFI_STATUS  AicCall (IN UINT16 Id, IN UINT16 Dest, IN CONST VOID *In OPTIONAL, IN UINT16 InLen, IN UINT16 Cfm, OUT VOID *Out OPTIONAL, IN UINT16 OutMax, OUT UINT16 *OutLen OPTIONAL, IN UINTN TimeoutMs);
EFI_STATUS  AicSendEthernet (IN CONST UINT8 *Eth, IN UINTN Len);
EFI_STATUS  AicChipBringUp (VOID);
EFI_STATUS  AicScan (VOID);
EFI_STATUS  AicJoin (IN CONST AIC_BSS *Bss, IN CONST UINT8 *Pmk OPTIONAL);
EFI_STATUS  AicLeave (VOID);
VOID        AicPoll (VOID);
VOID        AicPsWake (VOID);
BOOLEAN     AicRxDequeue (OUT UINT8 *Buf, IN OUT UINTN *Len);
BOOLEAN     AicRxPending (VOID);

//
// AicWpa.c: crypto and the WPA2 handshakes
//
BOOLEAN     AicCryptoInit (VOID);
VOID        AicWpaStart (IN CONST UINT8 *Pmk);
VOID        AicWpaOnEapol (IN CONST UINT8 *Src, IN UINT8 *Pdu, IN UINTN Len);
UINTN       AicWpaState (VOID);                 // 0 waiting for M1, 1 sent M2, 2 keys ready, 9 failed
VOID        AicWpaKeys (OUT UINT8 *Tk, OUT UINT8 *Gtk, OUT UINT8 *GtkLen, OUT UINT8 *GtkIdx);
BOOLEAN     AicWpaTakeRekey (OUT UINT8 *Gtk, OUT UINT8 *GtkLen, OUT UINT8 *GtkIdx);
VOID        AicWpaClear (VOID);
BOOLEAN     AicDerivePmk (IN CONST CHAR8 *Passphrase, IN CONST CHAR8 *Ssid, OUT UINT8 *Pmk);

//
// AicSnp.c
//
VOID        AicSnpInitMode (VOID);

#endif
