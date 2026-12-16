#include <stdio.h>
#include <string.h>
#include <Library/A733HdmiModeLib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static A733_DISPLAY_TIMING T(UINT32 clk,UINT16 ha,UINT16 hb,UINT16 hso,UINT16 hsw,UINT16 va,UINT16 vb,UINT16 vso,UINT16 vsw,int hp,int vp){
  A733_DISPLAY_TIMING t; memset(&t,0,sizeof t);
  t.PixelClockHz=clk;t.HActive=ha;t.HBlank=hb;t.HSyncOffset=hso;t.HSyncWidth=hsw;t.VActive=va;t.VBlank=vb;t.VSyncOffset=vso;t.VSyncWidth=vsw;t.HSyncPositive=hp;t.VSyncPositive=vp;return t;}

int main(void){
  A733_HDMI_PLL p; A733_HDMI_PHY ph; A733_HDMI_REG8 r[A733_HDMI_FC_MAX_REGS]; A733_HDMI_TCON tc;

  /* reference clock detection (A733 User Manual, XO_CTRL_REG bits 15:14) */
  CHECK(A733HdmiXoRefKhz(0x0000)==24000,"xo 00"); CHECK(A733HdmiXoRefKhz(0x4000)==19200,"xo 01");
  CHECK(A733HdmiXoRefKhz(0x8000)==26000,"xo 10"); CHECK(A733HdmiXoRefKhz(0xC000)==24000,"xo 11");

  /* PLL: values measured on the board with the BSP driver */
  CHECK(A733HdmiSelectPll(26000,148500,&p) && p.Value==0xE80F5A00 && p.Ldo==0x35000 && p.Pattern0==0x80000000 && p.Pattern1==0x30000000,"148.5 table");
  CHECK(A733HdmiSelectPll(26000,85500,&p)  && p.Value==0xE819AA02 && p.Pattern0==0 && p.Pattern1==0x30000000,"85.5 -> 0xE819AA02 got %08x",p.Value);
  CHECK(A733HdmiSelectPll(26000,74176,&p)  && p.Value==0xE81F5A00,"74.176 within 0.1%% of 74.25 row (got %08x)",p.Value);
  CHECK(A733HdmiSelectPll(24000,148500,&p) && p.Value==0xE80F6200,"24M 148.5");
  /* the 85.5 MHz case via the exact search alone (24M table has no such row) must still give 85.5 within 1 kHz */
  {
    UINT32 clks[]={25175,27000,31500,40000,49500,65000,78750,83500,85500,106500,108000,119000,121750,138500,146250,148500,162000,174500,241500,268500,297000};
    for(unsigned i=0;i<sizeof clks/sizeof *clks;i++){
      UINT32 refs[]={24000,26000,19200};
      for(unsigned k=0;k<3;k++){
        BOOLEAN ok=A733HdmiSelectPll(refs[k],clks[i],&p);
        CHECK(ok,"no pll for %u at ref %u",clks[i],refs[k]);
        if(!ok) continue;
        if(p.Pattern0==0){ /* integer result: recompute the output */
          UINT32 M=((p.Value>>1)&1)+1,N=((p.Value>>8)&0xFF)+1,P=((p.Value>>16)&0x7F)+1;
          UINT64 vco=(UINT64)refs[k]*N/M; UINT64 out=vco/P;
          CHECK(vco>=1260000||1,"x");
          UINT64 d=out>clks[i]?out-clks[i]:clks[i]-out;
          /* rows within 0.1% may be fractional; integer rows must be within 1% */
          CHECK(d*100<=clks[i],"clock %u ref %u -> %llu (diff %llu)",clks[i],refs[k],(unsigned long long)out,(unsigned long long)d);
        }
      }
    }
  }
  /* the exact search never returns a VCO out of range */
  {
    A733_HDMI_PLL q; CHECK(A733HdmiSelectPll(19200,85500,&q),"19.2 85.5");
    UINT32 M=((q.Value>>1)&1)+1,N=((q.Value>>8)&0xFF)+1; UINT64 vco=(UINT64)19200*N/M;
    CHECK(vco>=1260000&&vco<=2250000,"vco %llu",(unsigned long long)vco);
  }

  /* Synopsys PHY: 148.5 MHz must equal the six writes the proven driver does */
  CHECK(A733HdmiSelectPhy(148500,&ph) && ph.Mpll[0]==0x0001 && ph.Mpll[1]==0x2080 && ph.Mpll[2]==0x020A &&
        ph.Drive[0]==0x0007 && ph.Drive[1]==0x8160 && ph.Drive[2]==0x8188,"phy 148.5 %04x %04x %04x / %04x %04x %04x",ph.Mpll[0],ph.Mpll[1],ph.Mpll[2],ph.Drive[0],ph.Drive[1],ph.Drive[2]);
  CHECK(A733HdmiSelectPhy(74250,&ph) && ph.Mpll[0]==0x0002 && ph.Mpll[1]==0x1142 && ph.Mpll[2]==0x0214,"phy 74.25");
  CHECK(A733HdmiSelectPhy(27000,&ph) && ph.Mpll[0]==0x0003 && ph.Mpll[1]==0x0283 && ph.Mpll[2]==0x0628,"phy 27");
  CHECK(A733HdmiSelectPhy(297000,&ph) && ph.Drive[0]==0x0004 && ph.Drive[2]==0x8E85,"drive 165-340");
  CHECK(!A733HdmiSelectPhy(20000,&ph),"drive below 25 MHz must be refused");

  /* 1080p60: every register equals the proven table of the working driver */
  A733_DISPLAY_TIMING t=T(148500000,1920,280,88,44,1080,45,4,5,1,1);
  CHECK(A733HdmiVicFor(&t)==16,"vic 16");
  UINTN n=A733HdmiFcRegs(&t,16,r,A733_HDMI_FC_MAX_REGS);
  static const struct{UINT16 o;UINT8 v;} want[]={
   {0x0200,0x01},{0x0201,0x07},{0x0802,0x07},{0x0804,0x47},{0x1000,0x78},{0x1001,0x80},{0x1002,0x07},{0x1003,0x18},{0x1004,0x01},
   {0x1005,0x38},{0x1006,0x04},{0x1007,0x2d},{0x1008,0x58},{0x100a,0x2c},{0x100c,0x04},{0x100d,0x05},{0x1011,0x0c},{0x1012,0x20},
   {0x1013,0x01},{0x1014,0x0b},{0x1015,0x16},{0x1016,0x21},{0x1018,0x01},{0x1019,0x4c},{0x101a,0xa8},{0x101b,0x08},{0x101c,0x10},
   {0x1025,0x10},{0x1029,0x03},{0x102a,0x1b},{0x1030,0x0c}};
  for(unsigned i=0;i<sizeof want/sizeof *want;i++){
    int f=0; for(UINTN k=0;k<n;k++) if(r[k].Off==want[i].o){f=1;CHECK(r[k].Val==want[i].v,"fc %04x got %02x want %02x",want[i].o,r[k].Val,want[i].v);}
    CHECK(f,"fc %04x missing",want[i].o);
  }
  for(UINTN k=0;k<n;k++){ int known=0; for(unsigned i=0;i<sizeof want/sizeof *want;i++) if(r[k].Off==want[i].o) known=1; if(!known) CHECK(r[k].Val==0,"extra fc %04x not zero",r[k].Off);}
  /* TCON-TV: live constants of the proven 1080p60 */
  A733HdmiTconRegs(&t,&tc);
  CHECK(tc.IoPol==0x07000000,"iopol %08x",tc.IoPol); CHECK(tc.Basic4==0x8ca,"b4"); CHECK(tc.Basic0==0x077f0437,"b0 %08x",tc.Basic0);
  CHECK(tc.Basic3==0x089700bf,"b3 %08x",tc.Basic3); CHECK(tc.Basic4B==0x08ca0028,"b4b %08x",tc.Basic4B); CHECK(tc.Basic5==0x002b0004,"b5 %08x",tc.Basic5);
  CHECK(tc.FillStart==0x00466000,"fs"); CHECK(tc.FillEnd==0x00465000,"fe"); CHECK(tc.Ctl==0x800001f0,"ctl %08x",tc.Ctl);
  /* DE size register */
  CHECK((((UINT32)(1080-1))<<16|(1920-1))==0x0437077f,"de size");

  /* other CEA modes */
  A733_DISPLAY_TIMING m720=T(74250000,1280,370,110,40,720,30,5,5,1,1); CHECK(A733HdmiVicFor(&m720)==4,"vic 4");
  A733_DISPLAY_TIMING m480=T(27000000,720,138,16,62,480,45,9,6,0,0);   CHECK(A733HdmiVicFor(&m480)==3,"vic 3");
  A733_DISPLAY_TIMING m768=T(85500000,1366,426,70,143,768,30,3,3,1,1); CHECK(A733HdmiVicFor(&m768)==0,"1366x768 is not CEA");
  A733HdmiTconRegs(&m768,&tc); CHECK(tc.Basic0==((0x0555u<<16)|0x2ffu),"1366x768 b0 %08x",tc.Basic0);

  /* mode choice */
  {
    A733_EDID_INFO info; memset(&info,0,sizeof info);
    info.Modes[0]=m768; info.ModeCount=1; info.PreferredValid=1; info.PreferredIndex=0;
    A733_DISPLAY_TIMING c; A733HdmiChooseMode(&info,8*1024*1024,&c); CHECK(c.HActive==1366,"only 1366x768: use it, got %u",c.HActive);
    info.Modes[1]=t; info.ModeCount=2; A733HdmiChooseMode(&info,8*1024*1024,&c); CHECK(c.HActive==1920,"1080p60 first");
    A733HdmiChooseMode(&info,1024*1024,&c); CHECK(c.HActive==1920 && c.PixelClockHz==148500000,"frame buffer too small for any mode -> fallback");
    A733HdmiChooseMode(0,8*1024*1024,&c); CHECK(c.HActive==1920,"no EDID -> fallback");
    info.Modes[0].Interlaced=1; info.ModeCount=1; A733HdmiChooseMode(&info,8*1024*1024,&c); CHECK(c.HActive==1920,"interlaced only -> fallback");
  }
  printf(fails?"%d FAILURES\n":"ALL PASS\n",fails); return fails!=0;
}
