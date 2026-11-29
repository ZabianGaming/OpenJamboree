/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* F2: settings that apply while the game runs (resolution scale and other graphics options). The panel is drawn
   into an image here, with the Hind font through stb_truetype, and the renderer puts it over the game image on a
   light dim, so it works the same in a window, in fullscreen and on every platform. The backends pass keys, the
   mouse and the controller while it is open. Changes go to the game's ini */
#include "settings_ui.h"
#include <math.h>
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb/stb_truetype.h"
#include "swkbd_font.h"   /* Hind Regular (SIL Open Font License 1.1) */

extern float g_opt_resf, g_opt_resmin; extern int g_opt_resdyn, g_opt_shadows, g_opt_docked, g_opt_fps, g_opt_aniso, g_opt_show_fps;
extern float gpu_gl_render_scale(void); extern void gpu_gl_res_info(float*, int*, int*);
extern void ini_set(const char*, const char*);

static volatile int g_ui_open, g_ui_dirty; static int g_ui_sel; static u64 g_ui_prev, g_ui_rep_t, g_ui_drawn_t;
static volatile int g_ui_px, g_ui_py, g_ui_pw, g_ui_ph; static volatile float g_ui_s=1;   /* where the panel is, for the mouse */

static const float ui_res[]={0.25f,0.5f,0.75f,1.0f,1.25f,1.5f,2.0f,2.5f,3.0f,4.0f};
#define UI_NRES ((int)(sizeof ui_res/sizeof ui_res[0]))
#define UI_NOPT 7
#define UI_W 660
#define UI_TOP 78
#define UI_ROW 50
#define UI_H (UI_TOP+UI_NOPT*UI_ROW+156)
static const char* const ui_names[UI_NOPT]={"Resolution scale","Dynamic resolution","Lowest dynamic scale","Texture filtering","Shadows","FPS limit","FPS counter"};
static const char* const ui_help[UI_NOPT]={
  "Renders the 3D scene at this size. Above 100% gives sharper edges and less shimmer, at a higher GPU and video memory cost.",
  "Lowers the scale automatically while the GPU can't keep up, then raises it back up to the resolution scale.",
  "The lowest scale dynamic resolution may use.",
  "Anisotropic filtering keeps roads and floors sharp at an angle. Game default uses the game's own setting. 16x costs little on most GPUs.",
  "Off skips shadow maps, which is faster on weak GPUs.",
  "60 matches the console. 30 draws every other frame while the game keeps its normal speed.",
  "Shows frames per second and frame time in the top-left corner. It isn't included in screenshots or recordings."};

/* ---------------------------------------------------------------- the options */
static int ui_gl(void){ return gpu_gl_render_scale()>0; }
static int ui_enabled(int i){ return i==2? ui_gl() && g_opt_resdyn : i<4? ui_gl() : 1; }
static float ui_vram_cap(void){ float m; int w,h; gpu_gl_res_info(&m,&w,&h); return m>1? m : 1; }   /* never below 100% */
static void ui_res_text(float f, char* o, size_t n){
  float m; int bw, bh; gpu_gl_res_info(&m,&bw,&bh);   /* the game's largest render target: its 3D scene */
  if(bw<=0 || bh<=0){ bw=g_opt_docked? 1920 : 1280; bh=g_opt_docked? 1080 : 720; }
  snprintf(o,n,"%d%%  (%d x %d)",(int)(f*100+0.5f),(int)(bw*f+0.5f),(int)(bh*f+0.5f)); }
static void ui_value(int i, char* o, size_t n){
  char v[64];
  switch(i){
    case 0: if(!ui_gl()){ snprintf(o,n,"OpenGL only"); return; } ui_res_text(g_opt_resf,v,sizeof v); break;
    case 1: snprintf(v,sizeof v,"%s",g_opt_resdyn? "On" : "Off"); break;
    case 2: snprintf(v,sizeof v,"%d%%",(int)(g_opt_resmin*100+0.5f)); break;
    case 3: if(g_opt_aniso>1) snprintf(v,sizeof v,"%dx",g_opt_aniso); else snprintf(v,sizeof v,"Game default"); break;
    case 4: snprintf(v,sizeof v,"%s",g_opt_shadows? "On" : "Off"); break;
    case 5: snprintf(v,sizeof v,"%s",g_opt_fps==0? "Unlimited" : g_opt_fps==30? "30" : "60"); break;
    default: snprintf(v,sizeof v,"%s",g_opt_show_fps? "On" : "Off"); }
  if(ui_enabled(i)) snprintf(o,n,"<   %s   >",v); else snprintf(o,n,"%s",v); }
static void ui_change(int i, int dir){
  char v[16];
  if(!ui_enabled(i)) return;
  if(i==0){ int k=0; for(int j=0;j<UI_NRES;j++) if(fabsf(ui_res[j]-g_opt_resf)<fabsf(ui_res[k]-g_opt_resf)) k=j;
    if(fabsf(ui_res[k]-g_opt_resf)<0.01f || (dir>0)==(ui_res[k]<g_opt_resf)) k+=dir;   /* a custom ini value steps to its neighbor */
    if(k<0) k=0; if(k>=UI_NRES) k=UI_NRES-1;
    if(ui_res[k]>g_opt_resf && ui_res[k]>ui_vram_cap()+0.001f){ LOG("settings: %.0f%% does not fit in the free video memory\n",ui_res[k]*100); return; }
    g_opt_resf=ui_res[k]; snprintf(v,sizeof v,"%g",g_opt_resf); ini_set("resolution",v); }
  else if(i==1){ g_opt_resdyn=!g_opt_resdyn; snprintf(v,sizeof v,"%d",g_opt_resdyn); ini_set("dynamic_resolution",v); }
  else if(i==2){ float m=g_opt_resmin+dir*0.05f; if(m<0.25f) m=0.25f; if(m>1) m=1; g_opt_resmin=m;
    snprintf(v,sizeof v,"%.2f",m); ini_set("dynamic_resolution_min",v); }
  else if(i==3){ static const int seq[5]={0,2,4,8,16}; int k=0; for(int j=0;j<5;j++) if(seq[j]==g_opt_aniso) k=j;
    k+=dir; if(k<0) k=0; if(k>4) k=4; g_opt_aniso=seq[k]; snprintf(v,sizeof v,"%d",g_opt_aniso); ini_set("anisotropic_filtering",v); }
  else if(i==4){ g_opt_shadows=!g_opt_shadows; snprintf(v,sizeof v,"%d",g_opt_shadows); ini_set("shadows",v); }
  else if(i==5){ static const int seq[3]={1,30,0}; int k= g_opt_fps==30? 1 : g_opt_fps==0? 2 : 0; k=(k+(dir<0? 2 : 1))%3;
    g_opt_fps=seq[k]; snprintf(v,sizeof v,"%d",g_opt_fps); ini_set("fps_limit",v); }
  else { g_opt_show_fps=!g_opt_show_fps; snprintf(v,sizeof v,"%d",g_opt_show_fps); ini_set("show_fps",v); }
  LOG("settings: %s set to %s (F2)\n",ui_names[i],v); }

/* ---------------------------------------------------------------- input */
int ui_settings_open(void){ return g_ui_open; }
void ui_settings_close(void){ if(!g_ui_open) return; g_ui_open=0; backend_ui_changed(0); LOG("settings: F2 panel closed\n"); }
void ui_settings_toggle(void){
  if(g_ui_open){ ui_settings_close(); return; }
  g_ui_prev=~0ull; g_ui_dirty=1; g_ui_open=1; backend_ui_changed(1); LOG("settings: F2 panel opened\n"); }   /* buttons held at open don't count */
static void ui_input(int dy, int dx, int ok){
  if(dy) g_ui_sel=(g_ui_sel+dy+UI_NOPT)%UI_NOPT;
  if(dx) ui_change(g_ui_sel,dx); else if(ok) ui_change(g_ui_sel,+1);
  g_ui_dirty=1; }
void ui_settings_key(int k, int repeat){
  if(!g_ui_open) return;
  switch(k){
    case UI_KEY_BACK: if(!repeat) ui_settings_close(); break;
    case UI_KEY_UP: ui_input(-1,0,0); break;
    case UI_KEY_DOWN: ui_input(+1,0,0); break;
    case UI_KEY_LEFT: ui_input(0,-1,0); break;
    case UI_KEY_RIGHT: ui_input(0,+1,0); break;
    case UI_KEY_OK: if(!repeat) ui_input(0,0,1); break; } }
void ui_settings_pointer(int x, int y, int button){
  if(!g_ui_open) return;
  float s=g_ui_s; int px=g_ui_px, py=g_ui_py, pw=g_ui_pw, ph=g_ui_ph;
  if(x<px || y<py || x>=px+pw || y>=py+ph){ if(button) ui_settings_close(); return; }   /* a click beside the panel closes it */
  int ly=y-py, i=(int)((ly/s-UI_TOP)/UI_ROW), in= ly>=(int)(UI_TOP*s) && i>=0 && i<UI_NOPT;
  if(in && i!=g_ui_sel){ g_ui_sel=i; g_ui_dirty=1; }
  if(!button) return;
  if(in) ui_input(0, button==2 || x-px<pw/2? -1 : +1, 0);   /* left half lowers, right half raises */
  else if(ly>ph-(int)(52*s)) ui_settings_close(); }
/* the controller: A changes, B closes, D-pad or left stick moves (held: repeats after 0.4 s) */
void ui_settings_pad(u64 b, i32 lx, i32 ly){
  if(!g_ui_open) return;
  b&=0xFFFFull; if(ly>16000) b|=1ull<<13; if(ly<-16000) b|=1ull<<15; if(lx<-16000) b|=1ull<<12; if(lx>16000) b|=1ull<<14;
  u64 dirs=b&(0xFull<<12), now=plat_ns(), pressed=b&~g_ui_prev;
  if(dirs && !(pressed&dirs) && now>=g_ui_rep_t){ pressed|=dirs; g_ui_rep_t=now+120000000ull; }
  if(pressed&dirs&~g_ui_prev) g_ui_rep_t=now+400000000ull;
  g_ui_prev=b;
  if(pressed&(1ull<<1)){ ui_settings_close(); return; }
  int dy=(pressed>>13&1)? -1 : (pressed>>15&1)? 1 : 0, dx=(pressed>>12&1)? -1 : (pressed>>14&1)? 1 : 0;
  if(dy || dx || (pressed&1)) ui_input(dy,dx,(int)(pressed&1)); }

/* ---------------------------------------------------------------- drawing (premultiplied RGBA) */
typedef struct { u8* p; int w, h; } Img;
static void px_blend(Img* m, int x, int y, u32 rgb, float a){
  if(x<0 || y<0 || x>=m->w || y>=m->h || a<=0) return; if(a>1) a=1;
  u8* d=m->p+((size_t)y*m->w+x)*4; float ia=1-a;
  d[0]=(u8)(d[0]*ia+((rgb>>16)&255)*a+0.5f); d[1]=(u8)(d[1]*ia+((rgb>>8)&255)*a+0.5f); d[2]=(u8)(d[2]*ia+(rgb&255)*a+0.5f); d[3]=(u8)(d[3]*ia+255*a+0.5f); }
/* how much of pixel (px,py) a rounded rectangle covers, antialiased over one pixel */
static float rr_cover(float px, float py, float x, float y, float w, float h, float r){
  float cx=px+0.5f, cy=py+0.5f;
  float dx= cx<x+r? x+r-cx : cx>x+w-r? cx-(x+w-r) : 0, dy= cy<y+r? y+r-cy : cy>y+h-r? cy-(y+h-r) : 0;
  float d= (dx>0 && dy>0)? sqrtf(dx*dx+dy*dy)-r : fmaxf(fmaxf(x-cx,cx-(x+w)),fmaxf(y-cy,cy-(y+h)));
  float c=0.5f-d; return c<0? 0 : c>1? 1 : c; }
static void fill_rr(Img* m, float x, float y, float w, float h, float r, u32 rgb){
  for(int py=(int)y-1;py<=(int)(y+h)+1;py++) for(int px=(int)x-1;px<=(int)(x+w)+1;px++) px_blend(m,px,py,rgb,rr_cover((float)px,(float)py,x,y,w,h,r)); }
static void frame_rr(Img* m, float x, float y, float w, float h, float r, float th, u32 rgb){
  for(int py=(int)y-1;py<=(int)(y+h)+1;py++) for(int px=(int)x-1;px<=(int)(x+w)+1;px++){
    float c=rr_cover((float)px,(float)py,x,y,w,h,r)-rr_cover((float)px,(float)py,x+th,y+th,w-2*th,h-2*th,r>th? r-th : 0);
    px_blend(m,px,py,rgb,c); } }

/* text: Hind rasterized per size, ASCII only */
static stbtt_fontinfo g_font; static int g_font_ok=-1;
typedef struct { u8* bm; int w, h, xo, yo; float adv; } Glyph;
typedef struct { int px; float scale, asc, desc; Glyph g[95]; } Face;
static Face g_face[3];
static Face* face(int slot, int px){
  if(g_font_ok<0) g_font_ok=stbtt_InitFont(&g_font,g_hind_ttf,stbtt_GetFontOffsetForIndex(g_hind_ttf,0))? 1 : 0;
  Face* f=&g_face[slot]; if(!g_font_ok) return NULL;
  if(f->px==px) return f;
  for(int i=0;i<95;i++){ if(f->g[i].bm) stbtt_FreeBitmap(f->g[i].bm,NULL); memset(&f->g[i],0,sizeof f->g[i]); }
  f->px=px; f->scale=stbtt_ScaleForMappingEmToPixels(&g_font,(float)px);
  int a,d,l; stbtt_GetFontVMetrics(&g_font,&a,&d,&l); f->asc=a*f->scale; f->desc=d*f->scale;
  for(int i=0;i<95;i++){ Glyph* g=&f->g[i]; int adv,lsb; stbtt_GetCodepointHMetrics(&g_font,32+i,&adv,&lsb); g->adv=adv*f->scale;
    g->bm=stbtt_GetCodepointBitmap(&g_font,0,f->scale,32+i,&g->w,&g->h,&g->xo,&g->yo); }
  return f; }
static float text_w(Face* f, const char* s, int n){
  float w=0; for(int i=0;i<n && s[i];i++){ int c=(unsigned char)s[i]; if(c<32 || c>126) c='?'; w+=f->g[c-32].adv; } return w; }
/* draws s in a box: align 0 left, 1 center, 2 right; vertically centered */
static void text_box(Img* m, Face* f, const char* s, float x, float y, float w, float h, int align, u32 rgb){
  if(!f) return; int n=(int)strlen(s); float tw=text_w(f,s,n);
  float pen= align==1? x+(w-tw)/2 : align==2? x+w-tw : x, base=y+(h-(f->asc-f->desc))/2+f->asc;
  for(int i=0;i<n;i++){ int c=(unsigned char)s[i]; if(c<32 || c>126) c='?'; Glyph* g=&f->g[c-32];
    int gx=(int)floorf(pen+0.5f)+g->xo, gy=(int)floorf(base+0.5f)+g->yo;
    for(int yy=0;yy<g->h;yy++) for(int xx=0;xx<g->w;xx++){ u8 a=g->bm[yy*g->w+xx]; if(a) px_blend(m,gx+xx,gy+yy,rgb,a/255.0f); }
    pen+=g->adv; } }
/* word-wrapped paragraph from the top of the box */
static void text_wrap(Img* m, Face* f, const char* s, float x, float y, float w, float line, u32 rgb){
  if(!f) return; char ln[256]; int n=0; const char* p=s;
  while(*p){ const char* e=p; while(*e && *e!=' ') e++; int wl=(int)(e-p);
    char t[256]; int tn= n? snprintf(t,sizeof t,"%.*s %.*s",n,ln,wl,p) : snprintf(t,sizeof t,"%.*s",wl,p);
    if(n && text_w(f,t,tn)>w){ ln[n]=0; text_box(m,f,ln,x,y,w,line,0,rgb); y+=line; n=snprintf(ln,sizeof ln,"%.*s",wl,p); }
    else { memcpy(ln,t,(size_t)tn); n=tn; }
    p= *e? e+1 : e; }
  if(n){ ln[n]=0; text_box(m,f,ln,x,y,w,line,0,rgb); } }

static Img g_img; static int g_img_ww, g_img_wh;
static void ui_draw(float s){
  #define S(v) ((v)*s)
  Img* m=&g_img; memset(m->p,0,(size_t)m->w*m->h*4); float W=(float)m->w, H=(float)m->h;
  const u32 white=0xFFFFFF, dim=0xA5A5A5, off=0x737373, cyan=0x00C8E1, line=0x5A5A5A;
  Face* fh=face(0,(int)(28*s)); Face* fb=face(1,(int)(21*s)); Face* fs=face(2,(int)(17*s));
  fill_rr(m,0,0,W,H,S(6),0x3E3E3E);
  text_box(m,fh,"Settings",S(32),S(14),S(300),S(48),0,white);
  text_box(m,fs,"Changes apply right away",W-S(332),S(14),S(300),S(48),2,dim);
  fill_rr(m,S(24),S(66),W-S(48),fmaxf(1,S(1)),0,line);
  for(int i=0;i<UI_NOPT;i++){ float y=S(UI_TOP+i*UI_ROW); int en=ui_enabled(i); char v[64]; ui_value(i,v,sizeof v);
    text_box(m,fb,ui_names[i],S(44),y,S(300),S(UI_ROW),0,en? white : off);
    text_box(m,fb,v,W-S(364),y,S(320),S(UI_ROW),2,en? cyan : off); }
  frame_rr(m,S(26),S(UI_TOP+g_ui_sel*UI_ROW),W-S(52),S(UI_ROW),S(5),fmaxf(2,S(3)),cyan);   /* the selected row */
  float y0=S(UI_TOP+UI_NOPT*UI_ROW+14);
  text_wrap(m,fs,ui_help[g_ui_sel],S(44),y0,W-S(88),S(24),dim);
  { float cur=gpu_gl_render_scale(), cap=ui_vram_cap(); char t[128], r[48];
    if(cur>0){ ui_res_text(cur,r,sizeof r);
      if(g_opt_resf>cur+0.01f && !g_opt_resdyn) snprintf(t,sizeof t,"Rendering now at %s, limited by free video memory",r);
      else if(cap<4.0f) snprintf(t,sizeof t,"Rendering now at %s. Video memory allows up to %d%%",r,(int)(cap*100+0.5f));
      else snprintf(t,sizeof t,"Rendering now at %s",r); }
    else snprintf(t,sizeof t,"Resolution scale needs the OpenGL renderer (renderer=opengl)");
    text_box(m,fs,t,S(44),y0+S(52),W-S(88),S(28),0,cur>0? white : dim); }
  fill_rr(m,S(24),H-S(52),W-S(48),fmaxf(1,S(1)),0,line);
  text_box(m,fs,"Up / Down select     Left / Right or A change     F2, Esc or B close",S(32),H-S(50),W-S(64),S(48),1,dim);
  #undef S
}
int ui_settings_frame(int ww, int wh, const u8** px, int* x, int* y, int* w, int* h, int* changed){
  *changed=0; if(!g_ui_open) return 0;
  float s=wh/720.0f; if(s<0.75f) s=0.75f; if(s>3) s=3;
  int pw=(int)(UI_W*s), ph=(int)(UI_H*s); if(pw>ww) pw=ww; if(ph>wh) ph=wh;
  u64 now=plat_ns();
  if(!g_img.p || ww!=g_img_ww || wh!=g_img_wh || g_ui_dirty || now-g_ui_drawn_t>500000000ull){   /* the status line follows the renderer */
    if(g_img.w!=pw || g_img.h!=ph){ free(g_img.p); g_img.p=malloc((size_t)pw*ph*4); g_img.w=pw; g_img.h=ph; if(!g_img.p){ g_img.w=g_img.h=0; return 0; } }
    g_img_ww=ww; g_img_wh=wh; g_ui_dirty=0; g_ui_drawn_t=now; ui_draw(s); *changed=1; }
  g_ui_s=s; g_ui_pw=pw; g_ui_ph=ph; g_ui_px=(ww-pw)/2; g_ui_py=(wh-ph)/2;
  *px=g_img.p; *x=g_ui_px; *y=g_ui_py; *w=pw; *h=ph; return 1; }
