/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* F1: the settings panel, one menu with tabs: Controls (mouse and audio options, the key list), Hotkeys (the function
   keys, which can be changed) and Graphics (resolution scale and the other options that apply while the game runs). It opens on the tab used last. The panel is drawn into an image here,
   with the Hind font through stb_truetype, and the renderer puts it over the game image on a light dim, so it works
   the same in a window, in fullscreen and on every platform. The backends pass keys, the mouse and the controller
   while it is open, and supply their own options (the mouse on Windows). Changes go to the game's ini */
#include "settings_ui.h"
#include <math.h>
#include <ctype.h>
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb/stb_truetype.h"
#include "swkbd_font.h"   /* Hind Regular (SIL Open Font License 1.1) */

extern float g_opt_resf, g_opt_resmin; extern int g_opt_resdyn, g_opt_shadows, g_opt_docked, g_opt_fps, g_opt_aniso, g_opt_show_fps;
extern int g_opt_audio_slowdown;
extern float gpu_gl_render_scale(void); extern void gpu_gl_res_info(float*, int*, int*);
extern void ini_set(const char*, const char*);

static volatile int g_ui_open, g_ui_dirty, g_ui_tab, g_ui_bind; static int g_ui_sel[UI_NTABS]; static const char* g_ui_note; static u64 g_ui_prev, g_ui_rep_t, g_ui_drawn_t;
static volatile int g_ui_px, g_ui_py, g_ui_pw, g_ui_ph; static volatile float g_ui_s=1;   /* where the panel is, for the mouse */
static volatile int g_ui_tabx[UI_NTABS+1];   /* tab label edges in panel pixels, for the mouse */

#define UI_W 680
#define UI_TOP 78
#define UI_ROW 50
#define UI_H 668
#define UI_NG 9

/* ---------------------------------------------------------------- Graphics tab */
static const float ui_res[]={0.25f,0.5f,0.75f,1.0f,1.25f,1.5f,2.0f,2.5f,3.0f,4.0f};
#define UI_NRES ((int)(sizeof ui_res/sizeof ui_res[0]))
static const char* const g_names[UI_NG]={"Resolution scale","Aspect ratio","Widescreen HUD","Dynamic resolution","Lowest dynamic scale","Texture filtering","Shadows","FPS limit","FPS counter"};
static const char* const g_help[UI_NG]={
  "Renders the 3D scene at this size. Above 100% gives sharper edges and less shimmer, at a higher GPU and video memory cost.",
  "The picture's shape. 21:9 and 32:9 show more of the scene at the sides for ultrawide screens. Window fills the window. Raise the resolution scale for sharper wide pictures.",
  "With a wide aspect ratio, keeps the HUD and menus at their normal shape, centred. Off stretches them to the screen.",
  "Lowers the scale automatically while the GPU can't keep up, then raises it back up to the resolution scale.",
  "The lowest scale dynamic resolution may use.",
  "Anisotropic filtering keeps roads and floors sharp at an angle. Game default uses the game's own setting. 16x costs little on most GPUs.",
  "Off skips shadow maps, which is faster on weak GPUs.",
  "60 matches the console. 30 shows every other image while the game keeps its normal speed.",
  "Shows frames per second and frame time in the top-left corner. It isn't included in screenshots or recordings."};
/* aspect ratio steps (aspect_ratio= in the ini, main.c); 0 = the window's shape */
extern float g_opt_aspect; extern int g_opt_wide_hud;
static const float ui_ar[]={16.0f/10.0f,16.0f/9.0f,21.0f/9.0f,32.0f/9.0f,0};
static const char* const ui_ar_ini[]={"16:10","16:9","21:9","32:9","window"};
static const char* const ui_ar_name[]={"16:10","16:9 (console)","21:9","32:9","Window"};
#define UI_NAR ((int)(sizeof ui_ar/sizeof ui_ar[0]))
static void ui_aspect_text(char* o, size_t n){ int k=-1; for(int j=0;j<UI_NAR;j++) if(fabsf(ui_ar[j]-g_opt_aspect)<0.01f) k=j;
  if(k>=0) snprintf(o,n,"%s",ui_ar_name[k]); else snprintf(o,n,"%.2f:1",g_opt_aspect); }
static int ui_wide(void){ return g_opt_aspect==0 || g_opt_aspect>1.79f; }
static int ui_gl(void){ return gpu_gl_render_scale()>0; }
/* rows only OpenGL has: Vulkan (runtime/nvn) reads none of these settings yet */
extern int g_gpu_nvn; extern float nvn_res_info(float*, int*, int*);
static int ui_gl_only(int i){ return g_gpu_nvn && i==6; }
/* the resolution scale in use (0: this renderer has none), the largest that fits, and the size of the 3D scene */
static float ui_res_info(float* cap, int* w, int* h){ if(g_gpu_nvn) return nvn_res_info(cap,w,h); gpu_gl_res_info(cap,w,h); return gpu_gl_render_scale(); }
static float ui_res_scale(void){ float m; int w,h; return ui_res_info(&m,&w,&h); }
static float ui_vram_cap(void){ float m; int w,h; ui_res_info(&m,&w,&h); return m>1? m : 1; }   /* never below 100% */
static void ui_res_text(float f, char* o, size_t n){
  float m; int bw, bh; ui_res_info(&m,&bw,&bh);   /* the game's largest render target: its 3D scene */
  if(bw<=0 || bh<=0){ bw=g_opt_docked? 1920 : 1280; bh=g_opt_docked? 1080 : 720; }
  snprintf(o,n,"%d%%  (%d x %d)",(int)(f*100+0.5f),(int)(bw*f+0.5f),(int)(bh*f+0.5f)); }

/* ---------------------------------------------------------------- Hotkeys tab ([Hotkeys] key_* in the ini) */
static const char* const hk_codes[HK_NCODES]={"none","F1","F2","F3","F4","F5","F6","F7","F8","F9","F10","F11","F12",
  "Insert","Delete","Home","End","Page Up","Page Down","Pause","Scroll Lock"};
static const char* const hk_keys[ACT_N]={"key_screenshot","key_fps_limit","key_trace","key_record","key_capture",
  "key_fast_forward","key_normal_speed","key_controller_mode","key_fullscreen"};
static int g_hk[ACT_N]={HK_F3,HK_F4,HK_F5,HK_F6,HK_F7,HK_F8,HK_F10,HK_F9,HK_F11};   /* defaults, the ini's [Hotkeys] too */
static const char* const hk_names[ACT_N]={"Screenshot","FPS limit on / off","Diagnostic trace","Record video",
  "Full resolution capture","Fast-forward","Normal speed (1x)","Pro Controller / one Joy-Con","Fullscreen"};
static const char* const hk_help[ACT_N]={
  "Saves a screenshot of the game in the captures folder.",
  "Switches between the 60 FPS limit and unlimited.",
  "Writes a trace of the current frame and the game's threads to the captures folder, for bug reports.",
#ifdef _WIN32
  "Starts or stops a video recording (saved in the recordings folder, OpenGL renderer). The game stays at 1x while recording.",
#else
  "Video recording is only available on Windows.",
#endif
  "Saves the game image at its full render resolution (PNG in the captures folder).",
  "Steps the game speed 1x, 2x, 4x and back to 1x (OpenGL renderer). The title bar shows the speed.",
  "Goes straight back to normal speed after fast-forward.",
  "Player 1 as a Pro Controller or one Joy-Con held sideways, which motion minigames ask for.",
  "Switches fullscreen on and off. Alt+Enter works too."};
const char* hk_name(int code){ return code>HK_NONE && code<HK_NCODES? hk_codes[code] : "none"; }
int hk_key(int act){ return act>=0 && act<ACT_N? g_hk[act] : HK_NONE; }
int hk_action(int code){
  if(code<=HK_NONE || code==HK_F1) return -1;
  for(int a=0;a<ACT_N;a++) if(g_hk[a]==code) return a;
  return -1; }
static int hk_parse(const char* v){   /* case and spaces don't matter: "page up", "PageUp" */
  for(int c=0;c<HK_NCODES;c++){ const char *a=v, *b=hk_codes[c];
    for(;;){ while(*a==' ') a++; while(*b==' ') b++;
      if(!*a || !*b) break;
      if(tolower((unsigned char)*a)!=tolower((unsigned char)*b)) break; a++; b++; }
    if(!*a && !*b) return c; }
  return !*v? HK_NONE : -1; }
void hk_ini(const char* k, const char* v){
  for(int a=0;a<ACT_N;a++) if(!strcmp(k,hk_keys[a])){ int c=hk_parse(v);
    if(c<0 || c==HK_F1) LOG("settings: %s=%s is not a key the hotkeys can use, keeping %s\n",k,v,hk_name(g_hk[a]));
    else g_hk[a]=c; } }
/* a key already used by another action moves over to this action's old key, so nothing is lost */
static void hk_set(int a, int code){
  if(code==HK_F1) return;
  int old=g_hk[a];
  if(code) for(int b=0;b<ACT_N;b++) if(b!=a && g_hk[b]==code){ g_hk[b]=old; ini_set(hk_keys[b],hk_name(old));
    LOG("settings: %s moved to %s\n",hk_names[b],hk_name(old)); }
  g_hk[a]=code; ini_set(hk_keys[a],hk_name(code));
  LOG("settings: %s set to %s\n",hk_names[a],hk_name(code)); }

/* ---------------------------------------------------------------- the rows of each tab */
static int rows(int tab){ return tab==UI_TAB_GRAPHICS? UI_NG : tab==UI_TAB_HOTKEYS? ACT_N : backend_opt_count()+1; }
static const char* row_name(int tab, int i){
  if(tab==UI_TAB_GRAPHICS) return g_names[i];
  if(tab==UI_TAB_HOTKEYS) return hk_names[i];
  return i<backend_opt_count()? backend_opt_name(i) : "Smooth audio slowdown"; }
static const char* row_help(int tab, int i){
  if(tab==UI_TAB_GRAPHICS) return g_help[i];
  if(tab==UI_TAB_HOTKEYS) return hk_help[i];
  return i<backend_opt_count()? backend_opt_help(i) : "When the PC can't keep up, live audio slows down smoothly instead of crackling. Every queued sample still plays."; }
static int row_enabled(int tab, int i){
  if(tab!=UI_TAB_GRAPHICS) return 1;
  if(ui_gl_only(i)) return 0;
  return i==4? ui_res_scale()>0 && g_opt_resdyn : i==2? ui_wide() : (i==0 || i==3)? ui_res_scale()>0 : i==5? ui_gl() || g_gpu_nvn : 1; }
static void row_value(int tab, int i, char* o, size_t n){
  char v[64];
  if(tab==UI_TAB_HOTKEYS){
    if(g_ui_bind==i+1) snprintf(o,n,"Press a key...");
    else snprintf(o,n,"<   %s   >",g_hk[i]? hk_name(g_hk[i]) : "No key");
    return; }
  if(tab!=UI_TAB_GRAPHICS){ if(i<backend_opt_count()) backend_opt_value(i,v,sizeof v); else snprintf(v,sizeof v,"%s",g_opt_audio_slowdown? "On" : "Off"); }
  else if(ui_gl_only(i)){ snprintf(o,n,"OpenGL only"); return; }
  else switch(i){
    case 0: if(!(ui_res_scale()>0)){ snprintf(o,n,"OpenGL only"); return; } ui_res_text(g_opt_resf,v,sizeof v); break;
    case 1: ui_aspect_text(v,sizeof v); break;
    case 2: snprintf(v,sizeof v,"%s",!ui_wide()? "Off (16:9)" : g_opt_wide_hud? "On" : "Off"); break;
    case 3: snprintf(v,sizeof v,"%s",g_opt_resdyn? "On" : "Off"); break;
    case 4: snprintf(v,sizeof v,"%d%%",(int)(g_opt_resmin*100+0.5f)); break;
    case 5: if(g_opt_aniso>1) snprintf(v,sizeof v,"%dx",g_opt_aniso); else snprintf(v,sizeof v,"Game default"); break;
    case 6: snprintf(v,sizeof v,"%s",g_opt_shadows? "On" : "Off"); break;
    case 7: if(g_opt_fps==0) snprintf(v,sizeof v,"Unlimited"); else snprintf(v,sizeof v,"%d",g_opt_fps<30? 60 : g_opt_fps); break;
    default: snprintf(v,sizeof v,"%s",g_opt_show_fps? "On" : "Off"); }
  if(row_enabled(tab,i)) snprintf(o,n,"<   %s   >",v); else snprintf(o,n,"%s",v); }
static void row_change(int tab, int i, int dir){
  char v[64];
  if(!row_enabled(tab,i)) return;
  if(tab==UI_TAB_HOTKEYS){ int c=g_hk[i];   /* Left / Right step through the keys (F1 stays the menu's) */
    do c=(c+dir+HK_NCODES)%HK_NCODES; while(c==HK_F1);
    hk_set(i,c); return; }
  if(tab!=UI_TAB_GRAPHICS){
    if(i<backend_opt_count()) backend_opt_change(i,dir);
    else { g_opt_audio_slowdown=!g_opt_audio_slowdown; ini_set("audio_slowdown",g_opt_audio_slowdown? "1" : "0"); }
    if(i<backend_opt_count()) backend_opt_value(i,v,sizeof v); else snprintf(v,sizeof v,"%s",g_opt_audio_slowdown? "On" : "Off");
    LOG("settings: %s set to %s\n",row_name(tab,i),v); return; }
  if(i==0){ int k=0; for(int j=0;j<UI_NRES;j++) if(fabsf(ui_res[j]-g_opt_resf)<fabsf(ui_res[k]-g_opt_resf)) k=j;
    if(fabsf(ui_res[k]-g_opt_resf)<0.01f || (dir>0)==(ui_res[k]<g_opt_resf)) k+=dir;   /* a custom ini value steps to its neighbor */
    if(k<0) k=0; if(k>=UI_NRES) k=UI_NRES-1;
    if(ui_res[k]>g_opt_resf && ui_res[k]>ui_vram_cap()+0.001f){ LOG("settings: %.0f%% does not fit in the free video memory\n",ui_res[k]*100); return; }
    g_opt_resf=ui_res[k]; snprintf(v,sizeof v,"%g",g_opt_resf); ini_set("resolution",v); }
  else if(i==1){ int k=0; for(int j=0;j<UI_NAR;j++) if(fabsf(ui_ar[j]-g_opt_aspect)<fabsf(ui_ar[k]-g_opt_aspect)) k=j;
    k+=dir; if(k<0) k=0; if(k>=UI_NAR) k=UI_NAR-1; g_opt_aspect=ui_ar[k]; ui_aspect_text(v,sizeof v);
    ini_set("aspect_ratio",ui_ar_ini[k]); }
  else if(i==2){ g_opt_wide_hud=!g_opt_wide_hud; snprintf(v,sizeof v,"%d",g_opt_wide_hud); ini_set("wide_hud",v); }
  else if(i==3){ g_opt_resdyn=!g_opt_resdyn; snprintf(v,sizeof v,"%d",g_opt_resdyn); ini_set("dynamic_resolution",v); }
  else if(i==4){ float m=g_opt_resmin+dir*0.05f; if(m<0.25f) m=0.25f; if(m>1) m=1; g_opt_resmin=m;
    snprintf(v,sizeof v,"%.2f",m); ini_set("dynamic_resolution_min",v); }
  else if(i==5){ static const int seq[5]={0,2,4,8,16}; int k=0; for(int j=0;j<5;j++) if(seq[j]==g_opt_aniso) k=j;
    k+=dir; if(k<0) k=0; if(k>4) k=4; g_opt_aniso=seq[k]; snprintf(v,sizeof v,"%d",g_opt_aniso); ini_set("anisotropic_filtering",v); }
  else if(i==6){ g_opt_shadows=!g_opt_shadows; snprintf(v,sizeof v,"%d",g_opt_shadows); ini_set("shadows",v); }
  else if(i==7){ static const int seq[5]={30,60,90,120,0};   /* in menu order; a custom ini value steps from its nearest */
    int k= g_opt_fps==0? 4 : g_opt_fps<45? 0 : g_opt_fps<75? 1 : g_opt_fps<105? 2 : 3;
    k+=dir; if(k<0) k=0; if(k>4) k=4; g_opt_fps=seq[k]; snprintf(v,sizeof v,"%d",g_opt_fps); ini_set("fps_limit",v);
    if(!g_opt_fps) snprintf(v,sizeof v,"unlimited"); }
  else { g_opt_show_fps=!g_opt_show_fps; snprintf(v,sizeof v,"%d",g_opt_show_fps); ini_set("show_fps",v); }
  LOG("settings: %s set to %s\n",g_names[i],v); }

/* the key list on the Controls tab */
static const char* const ui_keys[][2]={
  {"D-Pad","Arrows"}, {"Left stick","W A S D"}, {"Right stick","I J K L (or the mouse)"}, {"A  B  X  Y","X/Space  Z  C  V"},
  {"L  R  ZL  ZR","Q  E  1  3"}, {"+  -","Enter  Backspace"}, {"Stick clicks","U  O"}, {"Controller","Xbox / Switch Pro"}};
#ifdef _WIN32
#define UI_ESC "Hold Esc 1.5 s to quit"
#else
#define UI_ESC "Esc quits"
#endif

/* ---------------------------------------------------------------- input */
int ui_settings_open(void){ return g_ui_open; }
void ui_settings_close(void){ if(!g_ui_open) return; g_ui_open=0; g_ui_bind=0; g_ui_note=NULL; backend_ui_changed(0); LOG("settings: panel closed\n"); }
void ui_settings_toggle(void){
  if(g_ui_open){ ui_settings_close(); return; }
  g_ui_prev=~0ull; g_ui_dirty=1; g_ui_open=1; backend_ui_changed(1);   /* buttons held at open don't count */
  static const char* const tn[UI_NTABS]={"Controls","Hotkeys","Graphics"};
  LOG("settings: panel opened on %s\n",tn[g_ui_tab]); }
int ui_settings_binding(void){ return g_ui_open && g_ui_bind; }
void ui_settings_bind(int code){
  int a=g_ui_bind-1; if(a<0) return;
  if(code==0){ g_ui_note="That key can't be used. Pick F2 to F12, Insert, Delete, Home, End, Page Up, Page Down, Pause or Scroll Lock."; g_ui_dirty=1; return; }
  if(code==HK_F1){ g_ui_note="F1 always opens this menu. Pick another key."; g_ui_dirty=1; return; }
  if(code>0) hk_set(a,code); else if(code==-2) hk_set(a,HK_NONE);
  g_ui_bind=0; g_ui_note=NULL; g_ui_dirty=1; }
static void ui_input(int dy, int dx, int ok){
  int t=g_ui_tab, n=rows(t);
  if(g_ui_sel[t]>=n) g_ui_sel[t]=n-1;
  if(dy) g_ui_sel[t]=(g_ui_sel[t]+dy+n)%n;
  if(dx) row_change(t,g_ui_sel[t],dx);
  else if(ok && t==UI_TAB_HOTKEYS){ g_ui_bind=g_ui_sel[t]+1; g_ui_note=NULL; }   /* the next key pressed becomes its key */
  else if(ok) row_change(t,g_ui_sel[t],+1);
  g_ui_dirty=1; }
static void ui_tab(int d){ g_ui_bind=0; g_ui_note=NULL; g_ui_tab=(g_ui_tab+d+UI_NTABS)%UI_NTABS; g_ui_dirty=1; }
void ui_settings_key(int k, int repeat){
  if(!g_ui_open) return;
  switch(k){
    case UI_KEY_BACK: if(!repeat) ui_settings_close(); break;
    case UI_KEY_UP: ui_input(-1,0,0); break;
    case UI_KEY_DOWN: ui_input(+1,0,0); break;
    case UI_KEY_LEFT: ui_input(0,-1,0); break;
    case UI_KEY_RIGHT: ui_input(0,+1,0); break;
    case UI_KEY_OK: if(!repeat) ui_input(0,0,1); break;
    case UI_KEY_PREV_TAB: if(!repeat) ui_tab(-1); break;
    case UI_KEY_NEXT_TAB: if(!repeat) ui_tab(+1); break; } }
void ui_settings_pointer(int x, int y, int button){
  if(!g_ui_open) return;
  float s=g_ui_s; int px=g_ui_px, py=g_ui_py, pw=g_ui_pw, ph=g_ui_ph;
  if(x<px || y<py || x>=px+pw || y>=py+ph){ if(button) ui_settings_close(); return; }   /* a click beside the panel closes it */
  if(g_ui_bind){ if(button){ g_ui_bind=0; g_ui_note=NULL; g_ui_dirty=1; } return; }   /* a click stops waiting for a key */
  int lx=x-px, ly=y-py, t=g_ui_tab, n=rows(t);
  if(ly<(int)(66*s)){   /* the tab labels */
    if(button==1){ int nt=-1; for(int k=0;k<UI_NTABS;k++) if(lx>=g_ui_tabx[k] && lx<g_ui_tabx[k+1]) nt=k;
      if(nt>=0 && nt!=t){ ui_tab(nt-t); } }
    return; }
  int i=(int)((ly/s-UI_TOP)/UI_ROW), in= ly>=(int)(UI_TOP*s) && i>=0 && i<n;
  if(in && i!=g_ui_sel[t]){ g_ui_sel[t]=i; g_ui_dirty=1; }
  if(!button) return;
  if(in) ui_input(0, button==2 || lx<pw/2? -1 : +1, 0);   /* left half lowers, right half raises */
  else if(ly>ph-(int)(52*s)) ui_settings_close(); }
/* the controller: A changes, B closes, L/R switch tabs, D-pad or left stick moves (held: repeats after 0.4 s) */
void ui_settings_pad(u64 b, i32 lx, i32 ly){
  if(!g_ui_open) return;
  b&=0xFFFFull; if(ly>16000) b|=1ull<<13; if(ly<-16000) b|=1ull<<15; if(lx<-16000) b|=1ull<<12; if(lx>16000) b|=1ull<<14;
  u64 dirs=b&(0xFull<<12), now=plat_ns(), pressed=b&~g_ui_prev;
  if(dirs && !(pressed&dirs) && now>=g_ui_rep_t){ pressed|=dirs; g_ui_rep_t=now+120000000ull; }
  if(pressed&dirs&~g_ui_prev) g_ui_rep_t=now+400000000ull;
  g_ui_prev=b;
  if(g_ui_bind){ if(pressed&(1ull<<1)){ g_ui_bind=0; g_ui_note=NULL; g_ui_dirty=1; } return; }   /* B stops waiting for a key */
  if(pressed&(1ull<<1)){ ui_settings_close(); return; }
  if(pressed&(1ull<<6)) ui_tab(-1); if(pressed&(1ull<<7)) ui_tab(+1);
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
  int t=g_ui_tab, n=rows(t); if(g_ui_sel[t]>=n) g_ui_sel[t]=n-1; int sel=g_ui_sel[t];
  fill_rr(m,0,0,W,H,S(6),0x3E3E3E);
  { /* tabs: the active one white with a cyan bar under it */
    static const char* const tn[UI_NTABS]={"Controls","Hotkeys","Graphics"}; float x=S(32);
    for(int i=0;i<UI_NTABS;i++){ float tw= fh? text_w(fh,tn[i],(int)strlen(tn[i])) : S(100);
      text_box(m,fh,tn[i],x,S(10),tw+S(4),S(48),0,i==t? white : off);
      if(i==t) fill_rr(m,x,S(56),tw,fmaxf(2,S(3)),S(1.5f),cyan);
      g_ui_tabx[i]=(int)(x-S(12)); x+=tw+S(36); }
    g_ui_tabx[UI_NTABS]=(int)(x-S(12)); }
  text_box(m,fs,"Q / E or Tab: switch tab",W-S(332),S(14),S(300),S(48),2,dim);
  fill_rr(m,S(24),S(66),W-S(48),fmaxf(1,S(1)),0,line);
  for(int i=0;i<n;i++){ float y=S(UI_TOP+i*UI_ROW); int en=row_enabled(t,i); char v[64]; row_value(t,i,v,sizeof v);
    text_box(m,fb,row_name(t,i),S(44),y,S(300),S(UI_ROW),0,en? white : off);
    text_box(m,fb,v,W-S(384),y,S(340),S(UI_ROW),2,en? cyan : off); }
  frame_rr(m,S(26),S(UI_TOP+sel*UI_ROW),W-S(52),S(UI_ROW),S(5),fmaxf(2,S(3)),cyan);   /* the selected row */
  float y0=S(UI_TOP+n*UI_ROW+14);
  if(t==UI_TAB_HOTKEYS && g_ui_bind){ char tx[200];
    snprintf(tx,sizeof tx,"%s",g_ui_note? g_ui_note : "Press the new key. Esc cancels, Backspace leaves it with no key.");
    text_wrap(m,fs,tx,S(44),y0,W-S(88),S(24),g_ui_note? 0xFFC864 : white); }
  else text_wrap(m,fs,row_help(t,sel),S(44),y0,W-S(88),S(24),dim);
  if(t==UI_TAB_GRAPHICS){ float cur=ui_res_scale(), cap=ui_vram_cap(); char tx[128], r[48];
    if(cur>0){ ui_res_text(cur,r,sizeof r);
      if(g_opt_resf>cur+0.01f && !g_opt_resdyn) snprintf(tx,sizeof tx,"Rendering now at %s, limited by free video memory",r);
      else if(cap<4.0f) snprintf(tx,sizeof tx,"Rendering now at %s. Video memory allows up to %d%%",r,(int)(cap*100+0.5f));
      else snprintf(tx,sizeof tx,"Rendering now at %s",r); }
    else snprintf(tx,sizeof tx,"The OpenGL only settings need the OpenGL renderer");
    text_box(m,fs,tx,S(44),y0+S(52),W-S(88),S(28),0,cur>0? white : dim); }
  else if(t==UI_TAB_HOTKEYS)
    text_box(m,fs,"F1 always opens this menu.   " UI_ESC ".",S(44),y0+S(52),W-S(88),S(22),0,dim);
  else { /* the key list */
    float ky=y0+S(52), lh=S(22);
    text_box(m,fs,"KEYBOARD",S(44),ky,S(300),lh,0,dim); text_box(m,fs,"OTHER KEYS",S(380),ky,S(260),lh,0,dim);
    text_box(m,fs,"F1  this menu",S(380),ky+lh,S(260),lh,0,white);
    text_box(m,fs,"The function keys (screenshot,",S(380),ky+lh*2,S(260),lh,0,white);
    text_box(m,fs,"fast-forward...) are on the",S(380),ky+lh*3,S(260),lh,0,white);
    text_box(m,fs,"Hotkeys tab, where you can",S(380),ky+lh*4,S(260),lh,0,white);
    text_box(m,fs,"change them.",S(380),ky+lh*5,S(260),lh,0,white);
    text_box(m,fs,UI_ESC,S(380),ky+lh*7,S(260),lh,0,white);
    for(int i=0;i<(int)(sizeof ui_keys/sizeof ui_keys[0]);i++){ float y=ky+lh*(i+1);
      text_box(m,fs,ui_keys[i][0],S(44),y,S(110),lh,0,white); text_box(m,fs,ui_keys[i][1],S(156),y,S(210),lh,0,cyan); }
  }
  fill_rr(m,S(24),H-S(52),W-S(48),fmaxf(1,S(1)),0,line);
  text_box(m,fs,t==UI_TAB_HOTKEYS? "Up / Down select     Enter or A: press a new key     Left / Right step     F1, Esc or B close"
                                 : "Up / Down select     Left / Right or A change     L / R switch tab     F1, Esc or B close",
           S(32),H-S(50),W-S(64),S(48),1,dim);
  #undef S
}
int ui_settings_frame(int ww, int wh, const u8** px, int* x, int* y, int* w, int* h, int* changed){
  *changed=0; if(!g_ui_open) return 0;
  float s=wh/720.0f; if(s<0.5f) s=0.5f; if(s>3) s=3;
  if(UI_H*s>wh*0.96f) s=wh*0.96f/UI_H; if(UI_W*s>ww*0.96f) s=ww*0.96f/UI_W;   /* small windows: fit the panel */
  int pw=(int)(UI_W*s), ph=(int)(UI_H*s); if(pw<1 || ph<1) return 0;
  u64 now=plat_ns();
  if(!g_img.p || ww!=g_img_ww || wh!=g_img_wh || g_ui_dirty || now-g_ui_drawn_t>500000000ull){   /* the status line follows the renderer */
    if(g_img.w!=pw || g_img.h!=ph){ free(g_img.p); g_img.p=malloc((size_t)pw*ph*4); g_img.w=pw; g_img.h=ph; if(!g_img.p){ g_img.w=g_img.h=0; return 0; } }
    g_img_ww=ww; g_img_wh=wh; g_ui_dirty=0; g_ui_drawn_t=now; ui_draw(s); *changed=1; }
  g_ui_s=s; g_ui_pw=pw; g_ui_ph=ph; g_ui_px=(ww-pw)/2; g_ui_py=(wh-ph)/2;
  *px=g_img.p; *x=g_ui_px; *y=g_ui_py; *w=pw; *h=ph; return 1; }

/* ---------------------------------------------------------------- FPS counter (show_fps=), for both renderers */
/* images put on screen per second and the average time of one, twice a second: a 5x7 pixel font in a small image (RGBA,
   rows top down) that the renderer draws *scale times larger, 3 of its pixels from the window's top-left corner. Counts
   images shown, not game frames: fps_limit=30 leaves out every other one, frame generation adds some.
   Returns 2 when it has a rate, 1 before that. *changed is 1 when the image is new */
static const char fps_chars[]="0123456789.FPSms -";
static const u8 fps_font[][7]={
  {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{31,2,4,2,1,17,14},{2,6,10,18,31,2,2},
  {31,16,30,1,1,17,14},{6,8,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},{14,17,17,15,1,2,12},
  {0,0,0,0,0,12,12},{31,16,16,30,16,16,16},{30,17,17,30,16,16,16},{15,16,16,14,1,1,30},{0,0,26,21,21,17,17},
  {0,0,14,16,14,1,30},{0,0,0,0,0,0,0},{0,0,0,31,0,0,0}};
int ui_fps_frame(unsigned long long shown, int wh, const u8** px, int* w, int* h, int* scale, int* changed){
  enum { FPS_H=13, FPS_W=31*6+5 };
  static u32 img[FPS_H*FPS_W]; static int W, ok; static u64 t; static unsigned long long f;
  u64 now=plat_ns(); *changed=0;
  if(!W || now-t>=500000000ull){
    double fps= t && now>t && shown>=f? (double)(shown-f)*1e9/(double)(now-t) : 0;
    t=now; f=shown; ok= fps>0; *changed=1;
    char txt[32]; if(ok) snprintf(txt,sizeof txt,"%d FPS  %.1f ms",(int)(fps+0.5),1000.0/fps); else snprintf(txt,sizeof txt,"-- FPS");
    int n=(int)strlen(txt); W=n*6+5;
    u32 col= fps>=55 || !ok? 0xFF60FF60u : fps>=28? 0xFF40E0FFu : 0xFF5050FFu;   /* ABGR: green, yellow, red */
    for(int i=0;i<W*FPS_H;i++) img[i]=0xFF101010u;
    for(int c=0;c<n;c++){ const char* p=strchr(fps_chars,txt[c]); if(!p || !*p) continue; const u8* g=fps_font[p-fps_chars];
      for(int y=0;y<7;y++) for(int x=0;x<5;x++) if(g[y]>>(4-x)&1) img[(3+y)*W+3+c*6+x]=col; } }
  int k=wh/270; if(k<2) k=2; if(k>6) k=6;
  *px=(const u8*)img; *w=W; *h=FPS_H; *scale=k; return ok? 2 : 1; }
