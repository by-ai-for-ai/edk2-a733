// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  SunxiHdmiDxe - Allwinner A733 HDMI bring-up, stage 1: a solid colour from the
  DesignWare HDMI 2.0 TX "force video" generator, at CEA 1920x1080p60.

  No Display Engine, no framebuffer: this proves clocks, TCON-TOP1 routing,
  the top-PHY PLL (pixel clock), the Synopsys PHY and TCON-TV timing.

  Every value is either (a) a live register value captured from the vendor
  Linux driving the same monitor at 1080p60 (scripts/disp_dump*.py), or (b) a
  register/value fact from the vendor BSP (sunxi_hdmi.c, phy_top.c [26 MHz
  DCXO table], phy_snps.c [sun60i 148.5 MHz rows], dw_phy.c), or (c) an
  upstream A733 CCU register name. No vendor (GPL) code is copied.
  All waits are bounded; failures are logged and the driver returns.
**/
#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/PcdLib.h>
#include <Guid/EventGroup.h>

#define CCU          0x02002000UL
#define RTC_CCU      0x07090000UL
#define PCK          0x07060000UL
#define SYSCFG       0x03000000UL
#define TCON_TOP1    0x05510000UL
#define TCON_TV      0x05730000UL
#define DWH          0x05520000UL     // DesignWare HDMI TX (byte registers)
#define TPHY         0x05600000UL     // Allwinner top PHY (DWH + 0xE0000)

// DW HDMI registers (byte-wide, vendor dw_*.h names)
#define FC_DBGFORCE       0x1200
#define FC_DBGTMDS0       0x1219
#define FC_DBGTMDS1       0x121A
#define FC_DBGTMDS2       0x121B
#define IH_I2CMPHY_STAT0  0x0108
#define PHY_CONF0         0x3000      // b0 SELDIPIF b1 SELDATAENPOL b2 ENHPDRXSENSE b3 TXPWRON b4 PDDQ b5 SVSRET
#define PHY_STAT0         0x3004      // b0 TX_PHY_LOCK b1 HPD b7:4 RXSENSE
#define PHY_I2CM_SLAVE    0x3020
#define PHY_I2CM_ADDRESS  0x3021
#define PHY_I2CM_DATAO_1  0x3022
#define PHY_I2CM_DATAO_0  0x3023
#define PHY_I2CM_OPERATION 0x3026     // b4 write
#define JTAG_PHY_CONFIG   0x3034      // b4 I2C (not JTAG)
#define MC_CLKDIS         0x4001
#define MC_SWRSTZREQ      0x4002
#define MC_FLOWCTRL       0x4004
#define MC_PHYRSTZ        0x4005      // b0 = PHY reset asserted

STATIC
UINT8
Rd8 (
  IN UINTN  Off
  )
{
  return MmioRead8 (DWH + Off);
}

STATIC
VOID
Wr8 (
  IN UINTN  Off,
  IN UINT8  V
  )
{
  MmioWrite8 (DWH + Off, V);
}

STATIC
VOID
Wr8Mask (
  IN UINTN  Off,
  IN UINT8  Mask,
  IN BOOLEAN On
  )
{
  Wr8 (Off, (UINT8)((Rd8 (Off) & ~Mask) | (On ? Mask : 0)));
}

STATIC
BOOLEAN
Wait32 (
  IN UINTN   Reg,
  IN UINT32  Mask,
  IN UINT32  Want,
  IN UINTN   Tries,
  IN UINTN   UsEach
  )
{
  while (Tries-- > 0) {
    if ((MmioRead32 (Reg) & Mask) == Want) {
      return TRUE;
    }
    gBS->Stall (UsEach);
  }
  return FALSE;
}

//
// Live Linux 1080p60 values of the DW frame composer / video path that are
// non-zero (byte offset, value); every other FC timing byte is zero.
//
typedef struct {
  UINT16  Off;
  UINT8   Val;
} DW_BYTE;

STATIC CONST DW_BYTE  mDwVideo[] = {
  // TX video sampler, video packetizer
  { 0x0200, 0x01 }, { 0x0201, 0x07 }, { 0x0802, 0x07 }, { 0x0804, 0x47 },
  // FC: INVIDCONF (HDMI mode, +sync, DE high), active/blank/front/sync (1080p)
  { 0x1000, 0x78 }, { 0x1001, 0x80 }, { 0x1002, 0x07 }, { 0x1003, 0x18 }, { 0x1004, 0x01 },
  { 0x1005, 0x38 }, { 0x1006, 0x04 }, { 0x1007, 0x2d }, { 0x1008, 0x58 }, { 0x100a, 0x2c },
  { 0x100c, 0x04 }, { 0x100d, 0x05 }, { 0x1011, 0x0c }, { 0x1012, 0x20 }, { 0x1013, 0x01 },
  { 0x1014, 0x0b }, { 0x1015, 0x16 }, { 0x1016, 0x21 },
  // FC: AVI infoframe (VIC 16) and packet scheduling as live
  { 0x1018, 0x01 }, { 0x1019, 0x4c }, { 0x101a, 0xa8 }, { 0x101b, 0x08 }, { 0x101c, 0x10 },
  { 0x1025, 0x10 }, { 0x1029, 0x03 }, { 0x102a, 0x1b }, { 0x1030, 0x0c },
};

STATIC
BOOLEAN
PhyI2cWrite (
  IN UINT8   Addr,
  IN UINT16  Data
  )
{
  UINTN  T;
  UINT8  St;

  Wr8 (IH_I2CMPHY_STAT0, 0x03);                  // clear done/error
  Wr8 (PHY_I2CM_ADDRESS, Addr);
  Wr8 (PHY_I2CM_DATAO_1, (UINT8)(Data >> 8));
  Wr8 (PHY_I2CM_DATAO_0, (UINT8)Data);
  Wr8 (PHY_I2CM_OPERATION, 0x10);
  for (T = 0; T < 1000; T++) {
    gBS->Stall (10);
    St = Rd8 (IH_I2CMPHY_STAT0);
    if (St != 0) {
      Wr8 (IH_I2CMPHY_STAT0, St);
      if ((St & 0x01) != 0) {
        DEBUG ((DEBUG_ERROR, "HDMI: PHY I2C write %02x ERROR\n", Addr));
        return FALSE;
      }
      return TRUE;
    }
  }
  DEBUG ((DEBUG_ERROR, "HDMI: PHY I2C write %02x TIMEOUT\n", Addr));
  return FALSE;
}

STATIC
VOID
PpuOn (
  IN UINTN  Domain
  )
{
  UINTN  Ppu = PCK + Domain * 0x1000;

  if ((MmioRead32 (Ppu + 8) & 0xF) != 8) {
    MmioWrite32 (Ppu, 8);
    Wait32 (Ppu + 8, 0xF, 8, 1000, 10);
  }
}

//
// Stage 2: Display Engine 3.5.2 scanning a framebuffer out to TCON-TV.
// Register values = live vendor Linux at 1080p60 (desktop on VCH0, XRGB8888),
// framebuffer address replaced by ours. DE = 0x05000000.
//
#define DE            0x05000000UL
#define DE_TOP        (DE + 0x8000)
#define DE_VCH0       (DE + 0x101000)
#define DE_BLD        (DE + 0x281000)
#define DE_FMT        (DE + 0x285000)
#define FB_W          1920
#define FB_H          1080
#define FB_PITCH      (FB_W * 4)

EFI_PHYSICAL_ADDRESS  mFb;

STATIC
EFI_STATUS
DeStage2 (
  VOID
  )
{
  BOOLEAN     Lock;

  // Framebuffer: the GOP's (PcdSunxiFramebuffer*), reserved by SunxiSimpleFbGopDxe.
  mFb = PcdGet64 (PcdSunxiFramebufferBase);

  // DE clocks: PLL_DE 600 MHz (live 0xfd113100), DE clock + bus gate/reset.
  // Program the factors explicitly: with vendor U-Boot they were already set,
  // but booted straight from boot0/ATF the PLL sits at its reset factors
  // (seen 0xF1125600: N=0x56, output gate b27 off) and the DE never clocks.
  // Order: factors with the output gate off -> enable/LDO/lock-enable ->
  // wait for lock (b28, RO) -> output gate on.
  MmioWrite32 (CCU + 0x02e0, (0xFD113100 & ~(UINT32)(BIT28 | BIT27)));
  Lock = Wait32 (CCU + 0x02e0, BIT28, BIT28, 1000, 10);
  MmioOr32 (CCU + 0x02e0, BIT27);
  MmioWrite32 (CCU + 0x0a00, 0x80000000);
  MmioOr32 (CCU + 0x0a04, 0x00010001);
  // RST_BUS_DE_SY (DE "system" block, DT rst_bus_de_sys): U-Boot released it;
  // held in reset, the first DE_TOP access hangs the bus.
  MmioOr32 (CCU + 0x0a74, BIT16);
  DEBUG ((DEBUG_ERROR, "HDMI: DE PLL lock=%u pll=%08x de=%08x bgr=%08x fb=%lx\n",
          Lock, MmioRead32 (CCU + 0x2e0), MmioRead32 (CCU + 0xa00), MmioRead32 (CCU + 0xa04), mFb));

  // DE top: live config registers (version/RCQ/status registers skipped).
  MmioWrite32 (DE_TOP + 0x004, 0x00010001);
  MmioWrite32 (DE_TOP + 0x000, 0x00010001);
  MmioWrite32 (DE_TOP + 0x008, 0x00000011);
  MmioWrite32 (DE_TOP + 0x010, 0x0000fff4);
  MmioWrite32 (DE_TOP + 0x030, 0x00a98210);
  MmioWrite32 (DE_TOP + 0x050, 0x00002000);
  MmioWrite32 (DE_TOP + 0x054, 0x00000800);
  MmioWrite32 (DE_TOP + 0x058, 0x00000800);
  MmioWrite32 (DE_TOP + 0x05c, 0x00000800);
  MmioWrite32 (DE_TOP + 0x060, 0x01000100);
  MmioWrite32 (DE_TOP + 0x064, 0x01000100);
  MmioWrite32 (DE_TOP + 0x068, 0x01000100);
  MmioWrite32 (DE_TOP + 0x070, 0x01000100);
  MmioWrite32 (DE_TOP + 0x074, 0x01000100);
  MmioWrite32 (DE_TOP + 0x078, 0x01000100);
  MmioWrite32 (DE_TOP + 0x080, 0x0800ffff);
  MmioWrite32 (DE_TOP + 0x084, 0x0000ffff);
  MmioWrite32 (DE_TOP + 0x088, 0x0000ffff);
  MmioWrite32 (DE_TOP + 0x08c, 0x0000ffff);
  MmioWrite32 (DE_TOP + 0x090, 0x01000100);
  MmioWrite32 (DE_TOP + 0x094, 0x01000008);
  MmioWrite32 (DE_TOP + 0x0e0, 0x00000010);
  MmioWrite32 (DE_TOP + 0x108, 0x0437077f);
  MmioWrite32 (DE_TOP + 0x100, 0x00000001);
  MmioWrite32 (DE_TOP + 0x10c, 0x00000001);
  // VCH0 overlay layer 0: XRGB8888 1920x1080, pitch 7680, our framebuffer.
  MmioWrite32 (DE_VCH0 + 0x04, 0x0437077f);
  MmioWrite32 (DE_VCH0 + 0x0c, FB_PITCH);
  MmioWrite32 (DE_VCH0 + 0x18, (UINT32)mFb);
  MmioWrite32 (DE_VCH0 + 0xe8, 0x0437077f);
  MmioWrite32 (DE_VCH0 + 0x00, 0xff008405);
  // Blender: pipe 0 from channel 0, black background, 1920x1080; formatter as live.
  MmioWrite32 (DE_BLD + 0x04, 0xff000000);
  MmioWrite32 (DE_BLD + 0x08, 0x0437077f);
  MmioWrite32 (DE_BLD + 0x8c, 0x0437077f);
  MmioWrite32 (DE_BLD + 0x90, 0x03010301);
  MmioWrite32 (DE_BLD + 0x00, 0x00000101);
  MmioWrite32 (DE_FMT + 0x18, 0x00000005);
  MmioWrite32 (DE_FMT + 0x1c, 0x00300100);
  DEBUG ((DEBUG_ERROR, "HDMI: DE top+104=%08x vch0+00=%08x +18=%08x bld+00=%08x\n",
          MmioRead32 (DE_TOP + 0x104), MmioRead32 (DE_VCH0), MmioRead32 (DE_VCH0 + 0x18), MmioRead32 (DE_BLD)));
  return EFI_SUCCESS;
}

//
// OS hand-off: stop the Display Engine reading our framebuffer the moment the
// OS takes over. The vendor kernel turns on the sunxi IOMMU before its DRM
// driver re-inits the DE; a DE still scanning EDK2's buffer then faults
// ("Bug is in DE0 module, invalid address") - the v0.4 reason the display had
// to be disabled in the vendor DTB. No allocation/prints here (EBS context).
//
STATIC EFI_EVENT  mExitBsEvent;

STATIC
VOID
EFIAPI
HdmiOnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  MmioAnd32 (DE_VCH0 + 0x00, ~(UINT32)BIT0);       // layer off: no more framebuffer reads
  MmioWrite32 (DE_BLD + 0x00, 0x00000000);          // blender pipes off
}

EFI_STATUS
EFIAPI
SunxiHdmiDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  UINTN    I;
  BOOLEAN  Lock;

  // 1. Power domains: DE (pd1) and HDMI/VO1 (pd10).
  PpuOn (1);
  PpuOn (10);
  // 2. Clocks/resets that differ from live Linux with HDMI on.
  MmioWrite32 (CCU + 0x1680, 0x80000000);          // hdmi-cec
  MmioOr32 (CCU + 0x168c, BIT0 | BIT16 | BIT17 | BIT18); // bus-hdmi-tv + MAIN/SUB/HDCP resets released
  MmioWrite32 (CCU + 0x1694, 0x80000000);          // hdcp-esm
  MmioOr32 (CCU + 0x1604, BIT0 | BIT16);           // bus-tcon-tv0 + reset
  //
  // TCON-TOP1 ("vo1@5510000") bus clock and resets. Vendor U-Boot always left
  // these on, so the driver worked without them - until EDK2 booted straight
  // from boot0/ATF (SPI release): TCON_TOP1 writes were then ignored and the
  // next access hung the bus. From the DT node: clocks CLK_DPSS_TOP1 (0x16CC
  // bit0) + CLK_VID_OUT1_AHB_GATE (0x05C0 bit4, already set by SunxiUsbDxe),
  // resets RST_BUS_DPSS_TOP1 (0x16CC bit16) + RST_BUS_VIDEO_OUT1 (0x16EC bit16).
  //
  MmioOr32 (CCU + 0x16CC, BIT0 | BIT16);           // dpss-top1 gate + reset released
  MmioOr32 (CCU + 0x16EC, BIT16);                  // video-out1 reset released
  MmioOr32 (CCU + 0x16E4, BIT16);                  // video-out0 reset released (vendor path: 0x00010000)
  // hdmi-sfr: the DesignWare controller's register-interface clock ("clk_hdmi_24M",
  // parent sys24M). Without it the first DW register access hangs the bus.
  MmioWrite32 (CCU + 0x1690, 0x80000000);
  MmioOr32 (RTC_CCU + 0x14, BIT17);                // live: set only while display is on
  // 3. HDMI resistor calibration source (hdmi_resistor_select = 1).
  MmioOr32 (SYSCFG + 0x160, BIT12);
  MmioAnd32 (SYSCFG + 0x164, ~(UINT32)0xFF000000);
  // 4. TCON-TOP1: TV0 clock gate + TV0 -> HDMI gate (live 0x10100000).
  MmioAnd32 (TCON_TOP1 + 0x00, ~(UINT32)BIT3);     // tv0 clock from the HDMI PHY
  MmioOr32 (TCON_TOP1 + 0x20, BIT20 | BIT28);
  DEBUG ((DEBUG_ERROR, "HDMI: PWSR pd1=%x pd10=%x  ccu168c=%08x  top1+20=%08x\n",
          MmioRead32 (PCK + 0x1008), MmioRead32 (PCK + 0xA008), MmioRead32 (CCU + 0x168c),
          MmioRead32 (TCON_TOP1 + 0x20)));

  // 5. DW: PHY standby, then video path config (live values).
  Wr8Mask (MC_PHYRSTZ, BIT0, TRUE);
  Wr8Mask (PHY_CONF0, BIT4, TRUE);                 // PDDQ
  Wr8Mask (PHY_CONF0, BIT3, FALSE);                // TXPWRON off
  for (I = 0; I < ARRAY_SIZE (mDwVideo); I++) {
    Wr8 (mDwVideo[I].Off, mDwVideo[I].Val);
  }
  Wr8 (MC_FLOWCTRL, 0x00);                         // CSC bypass
  Wr8 (MC_CLKDIS, 0x40);                           // live: all clocks on except HDCP
  Wr8Mask (MC_SWRSTZREQ, 0x02, FALSE);             // TMDS soft reset request (self-clearing)

  // 6. Top PHY: power on, PLL = 148.5 MHz from the 26 MHz DCXO (live 0xE80F5A00).
  MmioWrite32 (TPHY + 0x00, MmioRead32 (TPHY + 0x00) | 0x17);
  MmioAnd32 (TPHY + 0x20, ~(UINT32)BIT27);         // output gate off
  MmioAnd32 (TPHY + 0x24, ~(UINT32)BIT8);          // pixel clock from PHY PLL
  MmioAndThenOr32 (TPHY + 0x20, ~(UINT32)(0x7FFFE2), (0x0FU << 16) | (0x5AU << 8));
  MmioWrite32 (TPHY + 0x28, 0x00035000);
  MmioWrite32 (TPHY + 0x2C, 0x80000000);
  MmioWrite32 (TPHY + 0x30, 0x30000000);
  MmioOr32 (TPHY + 0x20, BIT31 | BIT30);           // PLL + LDO enable
  MmioOr32 (TPHY + 0x24, BIT7);                    // level shifter gate
  MmioOr32 (TPHY + 0x20, BIT29);                   // lock detect enable
  Lock = Wait32 (TPHY + 0x40, BIT0, BIT0, 200, 100);   // vendor: 20 ms
  gBS->Stall (20);
  MmioOr32 (TPHY + 0x20, BIT27);                   // output gate on
  DEBUG ((DEBUG_ERROR, "HDMI: TOPPHY lock=%u r00=%08x r20=%08x r24=%08x (live 00000017/E80F5A00/00000080)\n",
          Lock, MmioRead32 (TPHY), MmioRead32 (TPHY + 0x20), MmioRead32 (TPHY + 0x24)));
  if (!Lock) {
    return EFI_DEVICE_ERROR;
  }

  // 7. Synopsys PHY over the DW PHY I2C master (sun60i, 148.5 MHz, 8-bit).
  Wr8Mask (MC_PHYRSTZ, BIT0, TRUE);
  Wr8Mask (PHY_CONF0, BIT4, TRUE);
  Wr8Mask (PHY_CONF0, BIT3, FALSE);
  Wr8Mask (PHY_CONF0, BIT5, FALSE);                // SVSRET 0 -> 1
  gBS->Stall (5);
  Wr8Mask (PHY_CONF0, BIT5, TRUE);
  Wr8Mask (MC_PHYRSTZ, BIT0, FALSE);
  Wr8 (JTAG_PHY_CONFIG, 0x10);                     // I2C interface
  Wr8 (PHY_I2CM_SLAVE, 0x69);
  if (!(PhyI2cWrite (0x06, 0x0001) && PhyI2cWrite (0x10, 0x2080) && PhyI2cWrite (0x11, 0x020A) &&
        PhyI2cWrite (0x19, 0x0007) && PhyI2cWrite (0x0E, 0x8160) && PhyI2cWrite (0x09, 0x8188)))
  {
    return EFI_DEVICE_ERROR;
  }
  Wr8Mask (PHY_CONF0, BIT2 | BIT1, TRUE);          // ENHPDRXSENSE, SELDATAENPOL (live 0x2e)
  Wr8Mask (PHY_CONF0, BIT4, FALSE);                // PDDQ off
  Wr8Mask (PHY_CONF0, BIT3, TRUE);                 // TXPWRON
  Lock = Wait32 (DWH + PHY_STAT0, 0x01, 0x01, 500, 5) || ((Rd8 (PHY_STAT0) & 1) != 0);
  gBS->Stall (50000);
  DEBUG ((DEBUG_ERROR, "HDMI: SNPS PHY lock=%u PHY_CONF0=%02x PHY_STAT0=%02x (b1=HPD, b7:4=RXSENSE)\n",
          Lock, Rd8 (PHY_CONF0), Rd8 (PHY_STAT0)));

  // 8. TCON-TV: CEA 1080p60 timing, live values; enable last.
  MmioWrite32 (TCON_TV + 0x000, 0x80000000);
  MmioWrite32 (TCON_TV + 0x088, 0x07000000);
  MmioWrite32 (TCON_TV + 0x08c, 0x0fffffff);
  MmioWrite32 (TCON_TV + 0x098, 0x000008ca);
  MmioWrite32 (TCON_TV + 0x09c, 0x077f0437);       // 1920 x 1080
  MmioWrite32 (TCON_TV + 0x0a0, 0x089700bf);       // HT 2200, HBP+HS 192
  MmioWrite32 (TCON_TV + 0x0a4, 0x08ca0028);       // VT 1125, VBP+VS 41
  MmioWrite32 (TCON_TV + 0x0a8, 0x002b0004);       // HS 44, VS 5
  MmioWrite32 (TCON_TV + 0x304, 0x00466000);
  MmioWrite32 (TCON_TV + 0x308, 0x00465000);
  MmioWrite32 (TCON_TV + 0x338, 0x00000000);       // IO tri-state OFF: outputs enabled (reset = all tri-stated!)
  MmioWrite32 (TCON_TV + 0x33c, 0x00000000);
  MmioWrite32 (TCON_TV + 0x090, 0x800001f0);       // enable, start delay
  DEBUG ((DEBUG_ERROR, "HDMI: TCON-TV +90=%08x +9c=%08x io_tri=%08x/%08x\n",
          MmioRead32 (TCON_TV + 0x90), MmioRead32 (TCON_TV + 0x9c), MmioRead32 (TCON_TV + 0x338), MmioRead32 (TCON_TV + 0x33c)));

  // 9. Force a solid colour from the frame composer (by-ai purple).
  Wr8 (FC_DBGTMDS2, 0x80);                         // R
  Wr8 (FC_DBGTMDS1, 0x20);                         // G
  Wr8 (FC_DBGTMDS0, 0xFF);                         // B
  Wr8Mask (FC_DBGFORCE, BIT0, TRUE);
  Wr8 (0x1000, Rd8 (0x1000));                       // vendor dw_fc_iteration_process
  if (DeStage2 () == EFI_SUCCESS) {
    Wr8Mask (FC_DBGFORCE, BIT0, FALSE);            // stop forcing; show the DE / framebuffer
    MmioAndThenOr32 (TCON_TV + 0x90, ~(UINT32)0x3, 0x0);   // TCON source = DE
    DEBUG ((DEBUG_ERROR, "HDMI: up - 1920x1080p60, framebuffer %lx via DE352 VCH0\n", mFb));
    gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, HdmiOnExitBootServices, NULL,
                        &gEfiEventExitBootServicesGuid, &mExitBsEvent);
  }
  return EFI_SUCCESS;
}
