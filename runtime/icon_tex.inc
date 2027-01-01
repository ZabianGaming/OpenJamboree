// OpenJamboree - see LICENSE.txt and NOTICE.txt. Included by both renderers (nvn/vk/vk_tex.c, gpu_gl.c)
/* ---- button icons for Xbox pads (docs/JAMBOREE_PORT.md, bug 11)
   The game draws its button prompts with picture fonts (Parts.lyt/Font/bqfont_{small,middle,large}_extension.ffnt):
   glyphs 6-9 are the A, B, X, Y buttons and glyphs 2-5 the face-button diamond with one button filled in, at the
   Switch positions: 2 right (A), 3 left (Y), 4 top (X), 5 bottom (B). With the pad mapped by label (pad_buttons=0,
   Xbox A presses A) the letters are right but the diamonds point at the wrong button: Xbox A is at the bottom, B on
   the right, X on the left, Y on top. So those sheets are decoded on the cpu (BC7 -> RGBA8) and the diamond cells
   swapped: right <-> bottom, left <-> top. The sheets are found by a sampled hash of their guest memory; cells are
   (cw+1) x (ch+1) apart from (1,1), rows stored bottom-up. Nothing of the game's art ships: the cells are moved.
   Icons the game draws as layout panes instead are turned in kernel.c (jamboree_button_icon). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct { uint64_t fp; uint32_t w, cw, ch, cols; } IconSheet;
static const IconSheet k_icon_sheets[]={
  {0x555ab61b7a6d52bcull,512,72,73,7},     /* small */
  {0xa88538fc384ff424ull,512,96,95,5},     /* middle */
  {0x86ef3a21bec9d05full,1024,180,177,5}}; /* large (2 layers, the diamonds are in layer 0) */
static int icon_size(uint32_t w, uint32_t h){ return h==1024 && (w==512 || w==1024); }
/* which sheet a BC7 texture of icon_size is, from its first w*h bytes of guest memory (one byte a texel), or -1 */
static int icon_sheet(const uint8_t* b, uint32_t w, uint32_t h){
  if(getenv("SWR_NO_ICON_SWAP")) return -1;
  uint64_t n=(uint64_t)w*h, hh=0xcbf29ce484222325ull, v; for(uint64_t i=0;i<n/8;i+=97){ memcpy(&v,b+i*8,8); hh=(hh^v)*0x100000001b3ull; }
  for(int k=0;k<(int)(sizeof k_icon_sheets/sizeof *k_icon_sheets);k++) if(k_icon_sheets[k].fp==hh && k_icon_sheets[k].w==w) return k;
  return -1; }
static void icon_cells_swap(uint8_t* px, uint32_t W, uint32_t H, const IconSheet* s, int a, int b){
  uint32_t ax=1+(a%s->cols)*(s->cw+1), ay=H-(1+(a/s->cols)*(s->ch+1))-s->ch, bx=1+(b%s->cols)*(s->cw+1), by=H-(1+(b/s->cols)*(s->ch+1))-s->ch;
  if(ax+s->cw>W || bx+s->cw>W || ay+s->ch>H || by+s->ch>H) return;
  uint8_t tmp[1024*4]; for(uint32_t y=0;y<s->ch;y++){ uint8_t* p=px+((size_t)(ay+y)*W+ax)*4; uint8_t* q=px+((size_t)(by+y)*W+bx)*4;
    memcpy(tmp,p,s->cw*4); memcpy(p,q,s->cw*4); memcpy(q,tmp,s->cw*4); } }
/* the first layer of sheet k, decoded to RGBA8: the diamonds as an Xbox pad has them */
static void icon_sheet_xbox(uint8_t* px, uint32_t w, uint32_t h, int k){ icon_cells_swap(px,w,h,&k_icon_sheets[k],2,5); icon_cells_swap(px,w,h,&k_icon_sheets[k],3,4); }
