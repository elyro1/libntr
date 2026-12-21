// Run with: python3 libraries/sim/tests/test_field_sprites.py /path/to/build_linux
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
extern "C" {
extern volatile uint32_t s_reg_GX_DISPCNT;
extern volatile uint16_t s_reg_GX_POWCNT;
extern volatile uint16_t s_reg_G2_BG0CNT, s_reg_G2_BG1CNT, s_reg_G2_BG2CNT, s_reg_G2_BG3CNT;
int MIi_HBlankDmaWritesTo(const volatile void *) { return 0; }
extern volatile uint16_t s_reg_G2_MOSAIC;
extern unsigned char s_HW_OBJ_VRAM[];
extern unsigned char s_HW_OAM[];
void SIM_SetFieldWideSpriteRange(uint32_t,uint32_t,int);
void SIM_SetFieldTiledSpriteRange(uint32_t,uint32_t,int);
void SIM_handleAssertionFailure(const char *,unsigned,const char *) { std::abort(); }
}
extern uint32_t s_FieldSpriteLine[];
uint32_t OBJLine[2][256];
unsigned char OBJWindow[2][256];
unsigned char s_SIM_DBG_OAMenable=1,s_SIM_DBG_OAMSenable=1;
unsigned char s_mosaicTable[16][256];
int s_SIM_GXSubBgExtPltt=0,s_SIM_GXBgExtPltt=0;
void G2SIM_DrawOBJ(uint32_t,uint8_t,int,int);
uint32_t G2SIM_ObjPriorities(int);
void G2SIM_CaptureScanline(uint32_t);
const uint16_t *G2SIM_GetScanlineBlend(int);
const uint8_t *G2SIM_GetWindowMasks(int);
int G2SIM_HasFieldSprites();
static void check(bool ok,const char *message) { if(!ok){std::fprintf(stderr,"FAIL: %s\n",message);std::exit(1);} }
static void sprite(int x,bool affine) {
 auto *oam=reinterpret_cast<uint16_t *>(s_HW_OAM);
 for(int i=0;i<128;i++) {oam[i*4]=0x200;oam[i*4+1]=0;oam[i*4+2]=0;}
 oam[0]=affine?0x300:0;
 oam[1]=0xc000|(x&511);
 oam[2]=32; // 64x64, tile data at byte 1024, native priority zero.
 oam[3]=256; oam[7]=0; oam[11]=0; oam[15]=256;
 std::memset(s_HW_OBJ_VRAM+1024,0x11,2048);
 std::memset(OBJLine,0,sizeof OBJLine);
 std::memset(s_FieldSpriteLine,0,448*4);
}
int main(){
 // Exercise every priority combination, including ties and changes between lines.
 s_reg_GX_POWCNT=0x8000;
 for(unsigned bits=0;bits<256;bits++) {
  s_reg_G2_BG0CNT=bits;
  s_reg_G2_BG1CNT=bits>>2;
  s_reg_G2_BG2CNT=bits>>4;
  s_reg_G2_BG3CNT=bits>>6;
  unsigned line=bits%192, row=383-line;
  G2SIM_CaptureScanline(line);
  unsigned order=G2SIM_GetScanlineBlend(0)[row*4+3];
  for(int priority=3;priority>=0;priority--) {
   for(int bg=3;bg>=0;bg--) {
    if(int((bits>>(2*bg))&3)!=priority) continue;
    check(int(order&15)==4*priority+bg,"back-to-front scanline order");
    order>>=4;
   }
  }
  const auto *mask=G2SIM_GetWindowMasks(0)+row*448*2;
  check(mask[0]==63 && mask[447*2]==63,"no-window mask across both edges");
 }
 sprite(0,false);
 check(G2SIM_ObjPriorities(0)==0,"disabled OBJ engine");
 s_reg_GX_DISPCNT=0x1010;
 check(G2SIM_ObjPriorities(0)==1,"one active priority");
 auto *entries=reinterpret_cast<uint16_t *>(s_HW_OAM);
 entries[0]=0x200;
 entries[4]=0x300;
 entries[6]=3<<10;
 check(G2SIM_ObjPriorities(0)==8,"hidden sprite and double-size affine sprite");
 entries[4]=0x200;
 check(G2SIM_ObjPriorities(0)==0,"last sprite hidden");
 SIM_SetFieldWideSpriteRange(1024,2048,1);
 check(G2SIM_HasFieldSprites(),"registration");
 sprite(240,false);
 G2SIM_DrawOBJ(16,0,0,0);
 check((OBJLine[0][255]&255)==1,"native sprite unchanged");
 G2SIM_DrawOBJ(16,0,0,1);
 check((s_FieldSpriteLine[96+255]&255)==1,"native right boundary");
 check((s_FieldSpriteLine[96+256]&255)==1,"continuation past right edge");
 check((s_FieldSpriteLine[96+303]&255)==1,"full right sprite");
 check(s_FieldSpriteLine[96+304]==0,"right sprite extent");
 sprite(288,false);G2SIM_DrawOBJ(16,0,0,1);
 check((s_FieldSpriteLine[96+310]&255)==1,"OAM-wrapped right cloud");
 sprite(-16,false);G2SIM_DrawOBJ(16,0,0,1);
 check((s_FieldSpriteLine[96-16]&255)==1,"continuation left of native edge");
 check((s_FieldSpriteLine[96]&255)==1,"left boundary continuity");
 sprite(240,true);G2SIM_DrawOBJ(48,0,0,1);
 check((s_FieldSpriteLine[96+280]&255)==1,"affine sprite continues past native edge");
 check(s_FieldSpriteLine[96+271]==0,"affine transform preserved");
 // Normal UI tiles are not registered, so they never reach the side buffer.
 SIM_SetFieldWideSpriteRange(1024,0,0);
 sprite(240,false);G2SIM_DrawOBJ(16,0,0,1);
 check(s_FieldSpriteLine[96+260]==0,"unregistered UI excluded");
 // Existing snow-style repeats remain at exactly 256-pixel intervals.
 SIM_SetFieldTiledSpriteRange(1024,2048,1);
 sprite(8,false);G2SIM_DrawOBJ(16,0,0,1);
 check((s_FieldSpriteLine[96+8+256]&255)==1,"weather repeat retained");
 check(s_FieldSpriteLine[96+7+256]==0,"weather repeat position");
 SIM_SetFieldTiledSpriteRange(1024,0,0);
 check(!G2SIM_HasFieldSprites(),"cleanup on scene exit");
 // Galactic boss logo cells enable mosaic even before its size increases.
 // Give every source row a different color to catch repeated/wrong scanlines.
 for(bool affine : {false, true}) {
  sprite(80,affine);
  auto *oam=reinterpret_cast<uint16_t *>(s_HW_OAM);
  oam[0] |= 0x1000;
  for(int y=0;y<64;y++) {
   for(int tile=0;tile<8;tile++) {
    int color=y%15+1;
    std::memset(s_HW_OBJ_VRAM+1024+(y/8)*256+tile*32+(y%8)*4,color*17,4);
   }
  }
  for(int mosaicHeight=1;mosaicHeight<=16;mosaicHeight++) {
   s_reg_G2_MOSAIC=(mosaicHeight-1)<<12;
   for(int line=48;line<64;line++) {
    std::memset(OBJLine,0,sizeof OBJLine);
    G2SIM_DrawOBJ(line,0,0,0);
    int sourceY=line-line%mosaicHeight-(affine?32:0);
    check((OBJLine[0][affine?112:80]&255)==unsigned(sourceY%15+1),
          "mosaic samples initialized scanline for normal and affine sprites");
   }
  }
 }
 s_reg_G2_MOSAIC=0;
 puts("PASS: cloud continuation, affine sprites, native rendering, UI exclusion, snow repetition, cleanup and OBJ mosaic scanlines");
}
