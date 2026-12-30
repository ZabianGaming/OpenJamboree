/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* nvhost-nvdec / nvhost-vic (host1x channels). H.264 jobs use OpenH264 and WebM VP9 jobs use libvpx; VIC copies
   the decoded picture into the game's output surface. struct layouts and method offsets come from NVIDIA's
   open-gpu-doc (nvdec_drv.h, clc5b0.h, VIC). */
#include "rt.h"
#ifndef SWR_NO_H264
#include "wels/codec_api.h"
#endif
#ifdef SWR_HAVE_VP9
#include "vpx/vpx_decoder.h"
#include "vpx/vp8dx.h"
#endif

u64 nvmap_addr(u32 h); u64 nvmap_addr_by_id(u32 id);
u32 syncpt_read(u32 id); void syncpt_incr(u32 id); u32 syncpt_alloc(void);

/* ------------------------------------------------------------ IOVA (what the video engines see through the SMMU) */
typedef struct { u32 iova, size; u64 addr; u32 h; int maps; u64 used; } IoMap;

static IoMap g_iom[1024]; static int g_niom; static u32 g_iova_next=0x10000000u; static PMutex g_hlk; static int g_hinit;

static void h_init(void){ if(!g_hinit){ pm_init(&g_hlk); g_hinit=1; } }

/* The game reads WebM through RomFS storage and then submits VP9 frame jobs to NVDEC. */
#ifdef SWR_HAVE_VP9
#define V9_FILES 64
static const char* g_v9_recent[V9_FILES];
int g_opt_video_async_retire;
void vp9_note_file(const char* path){
  if(!path || g_v9_recent[0]==path) return;
  size_t n=strlen(path); if(n<5 || strcmp(path+n-5,".webm")) return;
  h_init(); pm_lock(&g_hlk);
  int k=0; for(;k<V9_FILES-1;k++) if(g_v9_recent[k]==path || !g_v9_recent[k]) break;
  for(;k>0;k--) g_v9_recent[k]=g_v9_recent[k-1];
  g_v9_recent[0]=path; pm_unlock(&g_hlk);
  if(getenv("SWR_TRACE_VP9")) LOG("vp9 note: game opened %s\n",path);
}
#endif

static u32 iova_map(u32 h){
  u64 a=nvmap_addr(h); if(!a) a=nvmap_addr_by_id(h); if(!a) return 0;
  extern u32 nvmap_size(u32 h); u32 sz=nvmap_size(h); if(!sz) sz=0x100000;
  static u64 clock;
  for(int i=0;i<g_niom;i++) if(g_iom[i].h==h && g_iom[i].addr==a && g_iom[i].size==sz){ IoMap* m=&g_iom[i]; m->maps++; m->used=++clock; return m->iova; }
  /* the movie player makes a new handle for every picture and frees it after use: a buffer goes with its handle. An
     unmapped one stays readable until its place is needed, the longest unused one first */
  extern int nv_native_alive(u32 h); int n=0;
  for(int i=0;i<g_niom;i++) if(nv_native_alive(g_iom[i].h)) g_iom[n++]=g_iom[i];
  g_niom=n;
  u32 span=((sz+0xFFFFu)&~0xFFFFu)+0x10000u; u64 base; const u64 lo=0x10000000u, hi=0xF0000000u;
  for(;;){
    int full= g_niom>=1024, wrapped=0; base=g_iova_next;   /* the addresses go round below 4 GB, past the buffers in use */
    for(int i=0;i<g_niom && !full;i++){ IoMap* o=&g_iom[i];
      if(base+span>hi){ if(wrapped++) full=1; base=lo; i=-1; }
      else if(base<(u64)o->iova+o->size && o->iova<base+span){ base=((u64)o->iova+o->size+0x1FFFFu)&~0xFFFFull; i=-1; } }
    if(!full && base+span<=hi) break;
    int old=-1; for(int i=0;i<g_niom;i++) if(g_iom[i].maps<=0 && (old<0 || g_iom[i].used<g_iom[old].used)) old=i;
    if(old<0){ static int said; if(!said){ said=1; LOG("video: no room for a %u byte buffer of the video hardware (%d in use)\n",sz,g_niom); } return 0; }
    g_iom[old]=g_iom[--g_niom]; }
  g_iova_next=(u32)(base+span); g_iom[g_niom++]=(IoMap){(u32)base,sz,a,h,1,++clock};
  return (u32)base; }

static void iova_unmap(u32 h){ for(int i=0;i<g_niom;i++) if(g_iom[i].h==h && g_iom[i].maps>0){ g_iom[i].maps--; return; } }

/* 40-bit iova (engines get it >>8) -> host pointer */
static u8* iova_ptr(u64 iova, u64 len){
  for(int i=0;i<g_niom;i++){ IoMap* m=&g_iom[i]; if(iova>=m->iova && iova+len<=(u64)m->iova+m->size) return GP(m->addr+(iova-m->iova)); }
  return NULL; }

/* ------------------------------------------------------------ H.264: SPS/PPS rebuilt from nvdec_h264_pic_s */
typedef struct { u8* p; u32 cap, bytes; u32 acc; int nb; } BW;

static void bw_bit(BW* w, u32 b){ w->acc=(w->acc<<1)|(b&1); if(++w->nb==8){ if(w->bytes<w->cap) w->p[w->bytes++]=(u8)w->acc; w->acc=0; w->nb=0; } }

static void bw_u(BW* w, u32 v, int n){ for(int i=n-1;i>=0;i--) bw_bit(w,(v>>i)&1); }

static void bw_ue(BW* w, u32 v){ u32 x=v+1; int n=0; while((x>>n)>1) n++; for(int i=0;i<n;i++) bw_bit(w,0); bw_u(w,x,n+1); }

static void bw_se(BW* w, i32 v){ bw_ue(w, v>0? (u32)(2*v-1) : (u32)(-2*v)); }

static void bw_trailing(BW* w){ bw_bit(w,1); while(w->nb) bw_bit(w,0); }

/* start code + emulation prevention bytes */
static u32 nal_out(u8* dst, u32 cap, u8 hdr, const u8* rbsp, u32 n){
  u32 o=0; if(cap<5) return 0; dst[o++]=0; dst[o++]=0; dst[o++]=0; dst[o++]=1; dst[o++]=hdr; int z=0;
  for(u32 i=0;i<n && o+2<cap;i++){ if(z>=2 && rbsp[i]<=3){ dst[o++]=3; z=0; } dst[o++]=rbsp[i]; z= rbsp[i]==0? z+1 : 0; }
  return o; }

static u32 rd32(const u8* p, u32 off){ u32 v; memcpy(&v,p+off,4); return v; }

static i32 sext(u32 v, int bits){ return (i32)(v<<(32-bits))>>(32-bits); }

static const u8 zz4[16]={0,1,4,8,5,2,3,6,9,12,13,10,7,11,14,15};

static const u8 zz8[64]={0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
  35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63};

static void scaling_list(BW* w, const u8* raster, int n, const u8* zz){
  int last=8; for(int j=0;j<n;j++){ int v=raster[zz[j]]; int d=v-last; if(d>127) d-=256; if(d<-128) d+=256; bw_se(w,d); last=v; } }

static u32 build_headers(const u8* ps, u8* out, u32 cap){
  u8 rb[1024]; BW w; u32 o=0;
  u32 log2_poc=rd32(ps,0x58), dpoc0=rd32(ps,0x5C), fmo=rd32(ps,0x60), wmb=rd32(ps,0x64), hmb=rd32(ps,0x68);
  u32 ecm=rd32(ps,0x70), pop=rd32(ps,0x74), l0=rd32(ps,0x78), l1=rd32(ps,0x7C), dfc=rd32(ps,0x80), rpc=rd32(ps,0x84), t8=rd32(ps,0x88);
  u32 b0=rd32(ps,0xB0), b1=rd32(ps,0xB4), bl=rd32(ps,0x2D0);
  u32 mbaff=b0&1, d8=(b0>>1)&1, wp=(b0>>2)&1, cip=(b0>>3)&1, l2fn=(b0>>8)&15, cfi=(b0>>12)&3, poct=(b0>>14)&3;
  i32 qp26=sext((b0>>16)&63,6), cqo=sext((b0>>22)&31,5), cqo2=sext((b0>>27)&31,5);
  u32 wbi=b1&3, qpz=(bl>>1)&1;
  /* SPS, High profile so the PPS may use 8x8 transform / scaling lists */
  memset(&w,0,sizeof w); w.p=rb; w.cap=sizeof rb;
  bw_u(&w,100,8); bw_u(&w,0,8); bw_u(&w,51,8); bw_ue(&w,0);
  bw_ue(&w,cfi? cfi : 1); bw_ue(&w,0); bw_ue(&w,0); bw_u(&w,qpz,1); bw_u(&w,0,1);
  bw_ue(&w,l2fn); bw_ue(&w,poct);
  if(poct==0) bw_ue(&w,log2_poc);
  else if(poct==1){ bw_u(&w,dpoc0,1); bw_se(&w,0); bw_se(&w,0); bw_ue(&w,0); }
  bw_ue(&w,16); bw_u(&w,0,1);
  bw_ue(&w,wmb? wmb-1 : 0); bw_ue(&w, fmo? (hmb? hmb-1 : 0) : (hmb/2? hmb/2-1 : 0));
  bw_u(&w,fmo,1); if(!fmo) bw_u(&w,mbaff,1);
  bw_u(&w,d8,1); bw_u(&w,0,1); bw_u(&w,0,1); bw_trailing(&w);
  o+=nal_out(out+o,cap-o,0x67,rb,w.bytes);
  /* PPS, scaling matrices taken from the pic setup */
  memset(&w,0,sizeof w); w.p=rb; w.cap=sizeof rb;
  bw_ue(&w,0); bw_ue(&w,0); bw_u(&w,ecm,1); bw_u(&w,pop,1); bw_ue(&w,0);
  bw_ue(&w,l0); bw_ue(&w,l1); bw_u(&w,wp,1); bw_u(&w,wbi,2); bw_se(&w,qp26); bw_se(&w,0); bw_se(&w,cqo);
  bw_u(&w,dfc,1); bw_u(&w,cip,1); bw_u(&w,rpc,1);
  bw_u(&w,t8,1); bw_u(&w,1,1);
  for(int i=0;i<6;i++){ bw_u(&w,1,1); scaling_list(&w,ps+0x1C0+i*16,16,zz4); }
  if(t8) for(int i=0;i<2;i++){ bw_u(&w,1,1); scaling_list(&w,ps+0x220+i*64,64,zz8); }
  bw_se(&w,cqo2); bw_trailing(&w);
  o+=nal_out(out+o,cap-o,0x68,rb,w.bytes);
  return o; }

/* ------------------------------------------------------------ decoder and the last picture */
#ifndef SWR_NO_H264
static ISVCDecoder* g_dec;
#endif
static int g_dec_fail;
static u8* g_fy; static u8* g_fuv; static u32 g_fw, g_fh; static u32 g_vframes;
#ifdef SWR_HAVE_VP9
static u32 g_fcap, g_fuv_cap;
#endif
/* Keep VP9 pictures associated with their NVDEC output surface so VIC reads the right frame. */
#ifdef SWR_HAVE_VP9
typedef struct { u64 luma,display,used,owner; u8* y,*uv; u32 w,h,cap,frame; } DecodedSurface;
static DecodedSurface decoded_surfaces[32]; static u64 decoded_clock;
static void decoded_surface_save(u32* r,u64 owner,u32 frame,int cached){
  u64 luma=(u64)r[0x43c/4]<<8, display=(u64)r[0x428/4]<<8;
  if(!luma) luma=display;
  if(!luma || !g_fw || !g_fh || !g_fy || !g_fuv) return;
  u8* sy=g_fy,*suv=g_fuv; u32 w=g_fw,h=g_fh;
  if(cached){ DecodedSurface* prior=NULL;
    for(int i=0;i<32;i++) if(decoded_surfaces[i].used && decoded_surfaces[i].owner==owner){
      if(decoded_surfaces[i].frame==frame){ prior=&decoded_surfaces[i]; break; }
      if(!prior || decoded_surfaces[i].used>prior->used) prior=&decoded_surfaces[i];
    }
    if(!prior) return; sy=prior->y; suv=prior->uv; w=prior->w; h=prior->h;
  }
  int k=-1; for(int i=0;i<32;i++) if(decoded_surfaces[i].luma==luma){ k=i; break; }
  if(k<0){ k=0; for(int i=1;i<32;i++) if(decoded_surfaces[i].used<decoded_surfaces[k].used) k=i; }
  DecodedSurface* d=&decoded_surfaces[k]; u32 need=w*h;
  if(d->cap<need){ u8* y=malloc(need),*uv=malloc(need/2+w+16); if(!y || !uv){ free(y); free(uv); return; }
    free(d->y); free(d->uv); d->y=y; d->uv=uv; d->cap=need; }
  d->luma=luma; d->display=display; d->w=w; d->h=h; d->owner=owner; d->frame=frame; d->used=++decoded_clock;
  if(d->y!=sy) memcpy(d->y,sy,need);
  if(d->uv!=suv) memcpy(d->uv,suv,(size_t)w*((h+1)/2));
}
static DecodedSurface* decoded_surface_find(u64 luma){
  if(!luma) return NULL;
  for(int i=0;i<32;i++) if(decoded_surfaces[i].used && (decoded_surfaces[i].luma==luma || decoded_surfaces[i].display==luma)) return &decoded_surfaces[i];
  return NULL;
}
#endif
static u8 g_last_hdr[512]; static u32 g_last_hdr_n;


#ifndef SWR_NO_H264
/* H.264 pictures are decoded on a thread of their own, as the console's decoder works beside the game: a 1080p key
   frame takes longer than one 60 FPS frame, and decoded inside the submit it held up the game once a second. A submit
   copies the bitstream and returns; the player works a few pictures ahead, which covers the long ones. Each picture
   goes with the surface its job named (the decoder hands pictures out in display order, some of them jobs later, so
   the job number travels as the timestamp), and VIC waits only for the surface it reads. All of this is under g_hlk
   except the decoding and the copy out of the decoder. */
#define H264_PICS 32
#define H264_JOBS 32
typedef struct { u64 luma, job; int ready; u8* y, *uv; u32 w, h, cap; } H264Pic;
typedef struct { u64 id; u8* data; u32 n, cap; } H264Job;
static H264Pic g_pic[H264_PICS]; static H264Pic* g_pic_last;   /* g_pic_last: the picture that came out last */
static H264Job g_job[H264_JOBS]; static u64 g_job_in, g_job_done;   /* jobs handed in and jobs decoded; an id is its place in this count, from 1 */
static int g_dec_flush, g_dec_thread; static PCond g_job_cv, g_pic_cv;

static H264Pic* h264_find(u64 luma){ if(luma) for(int i=0;i<H264_PICS;i++) if(g_pic[i].job && g_pic[i].luma==luma) return &g_pic[i]; return NULL; }

/* the picture leaves the decoder: copied without the lock, then exchanged with the old one of its surface */
static void h264_out(unsigned char** pl, SBufferInfo* bi){
  static H264Pic spare;
  u32 w=(u32)bi->UsrData.sSystemBuffer.iWidth, h=(u32)bi->UsrData.sSystemBuffer.iHeight; int sy=bi->UsrData.sSystemBuffer.iStride[0], sc=bi->UsrData.sSystemBuffer.iStride[1];
  if(bi->iBufferStatus!=1 || !pl[0] || !w || !h || w>4096 || h>4096) return;
  u32 need=w*h; if(spare.cap<need){ free(spare.y); free(spare.uv); spare.y=malloc(need); spare.uv=malloc(need/2+w+16); spare.cap= spare.y && spare.uv? need : 0; }
  if(!spare.cap) return;
  for(u32 y=0;y<h;y++) memcpy(spare.y+(u64)y*w,pl[0]+(u64)y*sy,w);
  for(u32 y=0;y<h/2;y++){ u8* d=spare.uv+(u64)y*w; const u8* u=pl[1]+(u64)y*sc; const u8* v=pl[2]+(u64)y*sc; for(u32 x=0;x<w/2;x++){ d[2*x]=u[x]; d[2*x+1]=v[x]; } }
  pm_lock(&g_hlk);
  g_vframes++;
  for(int i=0;i<H264_PICS;i++){ H264Pic* k=&g_pic[i]; if(!k->job || k->job!=bi->uiOutYuvTimeStamp) continue;   /* none: the game used the surface again without showing this one */
    H264Pic old=*k; k->y=spare.y; k->uv=spare.uv; k->cap=spare.cap; k->w=w; k->h=h; k->ready=1;
    spare=old; g_pic_last=k; pc_broadcast(&g_pic_cv); break; }
  pm_unlock(&g_hlk); }

static void h264_thread(void* a){ (void)a;
  pm_lock(&g_hlk);
  for(;;){
    while(g_job_done==g_job_in && !g_dec_flush) pc_wait(&g_job_cv,&g_hlk,-1);
    unsigned char* pl[3]={0,0,0}; SBufferInfo bi; memset(&bi,0,sizeof bi);
    if(g_job_done==g_job_in){   /* nothing left to decode and VIC waits for a picture the decoder keeps for its order (the end of a movie) */
      int left=0; pm_unlock(&g_hlk);
      (*g_dec)->GetOption(g_dec,DECODER_OPTION_NUM_OF_FRAMES_REMAINING_IN_BUFFER,&left);
      if(left>0){ (*g_dec)->FlushFrame(g_dec,pl,&bi); h264_out(pl,&bi); }
      pm_lock(&g_hlk); if(left<=0) g_dec_flush=0; pc_broadcast(&g_pic_cv); continue; }
    H264Job* j=&g_job[g_job_done%H264_JOBS]; pm_unlock(&g_hlk);
    bi.uiInBsTimeStamp=j->id;
    DECODING_STATE st=(*g_dec)->DecodeFrameNoDelay(g_dec,j->data,(int)j->n,pl,&bi);
    h264_out(pl,&bi);
    { static int said; if(said<3 || (st && said<8)){ said++; LOG("video: H.264 picture %llu: %u bytes, decoder state %x, %s\n",(unsigned long long)j->id,j->n,(unsigned)st,bi.iBufferStatus==1? "a picture came out" : "no picture yet"); } }
    pm_lock(&g_hlk); g_job_done++; pc_broadcast(&g_pic_cv);
  } }

/* room for a job of n bytes, waiting while the decoder is a whole queue behind */
static H264Job* h264_job_begin(u32 n){
  while(g_job_in-g_job_done>=H264_JOBS) pc_wait(&g_pic_cv,&g_hlk,20000000);
  H264Job* j=&g_job[g_job_in%H264_JOBS];
  if(j->cap<n){ u8* d=realloc(j->data,n); if(!d) return NULL; j->data=d; j->cap=n; }
  j->n=0; j->id=g_job_in+1; return j; }

static void h264_job_submit(u64 luma){
  H264Pic* k=h264_find(luma);
  if(!k){ k=&g_pic[0]; for(int i=1;i<H264_PICS;i++) if(g_pic[i].job<k->job) k=&g_pic[i]; }
  if(g_pic_last==k) g_pic_last=NULL;
  k->luma=luma; k->job=++g_job_in; k->ready=0; pc_signal(&g_job_cv); }

/* the picture of the surface VIC reads, once it is decoded. A surface no job named: the last picture */
static H264Pic* h264_picture(u64 luma){
  H264Pic* k=h264_find(luma); if(!k) return g_pic_last;
  u64 job=k->job, t0=plat_ns(); int asked=0;
  while(k->job==job && !k->ready && plat_ns()-t0<500000000ull){
    if(g_job_done==g_job_in && !g_dec_flush){ if(asked) break; asked=1; g_dec_flush=1; pc_signal(&g_job_cv); }
    pc_wait(&g_pic_cv,&g_hlk,20000000); }
  if(k->job==job && k->ready) return k;
  { static int said; if(said<4){ said++; LOG("video: the picture of job %llu did not come out of the decoder, the last one is shown\n",(unsigned long long)job); } }
  return g_pic_last; }
#endif

static int dec_open(void){
#ifdef SWR_NO_H264
  if(!g_dec_fail){ g_dec_fail=1; LOG("video: this build has no H.264 decoder (the game's videos stay black)\n"); } return 0;
#else
  if(g_dec) return 1; if(g_dec_fail) return 0;
  if(WelsCreateDecoder(&g_dec) || !g_dec){ g_dec_fail=1; LOG("video: OpenH264 decoder could not be created\n"); return 0; }
  SDecodingParam p; memset(&p,0,sizeof p); p.sVideoProperty.eVideoBsType=VIDEO_BITSTREAM_AVC; p.eEcActiveIdc=ERROR_CON_SLICE_COPY;
  if((*g_dec)->Initialize(g_dec,&p)){ g_dec_fail=1; LOG("video: OpenH264 decoder initialize failed\n"); return 0; }
  if(!g_dec_thread){ pc_init(&g_job_cv); pc_init(&g_pic_cv);
    if(plat_thread(h264_thread,NULL,1<<20)){ g_dec_fail=1; LOG("video: the H.264 decoder's thread could not be started\n"); return 0; } g_dec_thread=1; }
  LOG("video: H.264 decoder ready (OpenH264, NVDEC jobs are decoded on the CPU, on a thread of their own)\n"); return 1;
#endif
}

#ifdef SWR_HAVE_VP9
#define SWR_NATIVE_VIDEO_RETIRE 1
#include "vp9video.inc"
#endif

/* SET_CODEC_ID is method 0x80 (byte 0x200): 3 H.264, 5 VP8, 7 H.265, 9 VP9. Unsupported codecs finish with a
   clean status and no picture so the game can continue past the movie. */
static void nvdec_other(u32* r, u32 codec){
  u64 ps_iova=(u64)r[0x404/4]<<8, st_iova=(u64)r[0x424/4]<<8;
  u8* ps=iova_ptr(ps_iova,0x80); u8* sp= st_iova? iova_ptr(st_iova,16) : NULL;
  u32 w=0, h=0;
  if(ps && codec==9){ w=(u32)(u16)rd32(ps,0x60); h=(u32)(rd32(ps,0x60)>>16); }   /* Vp9PictureInfo current_frame_size */
  u32 mbs= (w && h)? ((w+15)/16)*((h+15)/16) : 1;
  if(sp){ u32 v[4]={ mbs, 0, 100000, 0 }; memcpy(sp,v,16); }
  { static int said; if(!said){ said=1; LOG("video: the game plays an unsupported %s movie (%ux%u), it stays black\n",
      codec==9? "VP9" : codec==5? "VP8" : codec==7? "H.265" : "non-H.264",w,h); } } }

static void nvdec_execute(u32* r){
  u32 codec=r[0x200/4];
#ifdef SWR_HAVE_VP9
  if(vp9_job(r,r[0x400/4]&0xF)) return;
#endif
  if(codec && codec!=3){ nvdec_other(r,codec); return; }
  if(!dec_open()) return;
#ifndef SWR_NO_H264
  u64 ps_iova=(u64)r[0x404/4]<<8, bs_iova=(u64)r[0x408/4]<<8;
  u8* ps=iova_ptr(ps_iova,0x300); if(!ps){ static int said; if(said<4){ said++; LOG("video: NVDEC picture setup at iova %llx not mapped\n",(unsigned long long)ps_iova); } return; }
  u32 slen=rd32(ps,0x48); if(!slen || slen>(16u<<20)) return;
  u8* bs=iova_ptr(bs_iova,slen); if(!bs){ static int said; if(said<4){ said++; LOG("video: NVDEC bitstream at iova %llx (%u bytes) not mapped\n",(unsigned long long)bs_iova,slen); } return; }
  u8 hdr[512]; u32 hn=build_headers(ps,hdr,sizeof hdr);
  /* mp4 style 4 byte BE lengths -> start codes; a stream without either gets one in front */
  u32 nals=0; if(!(bs[0]==0 && bs[1]==0 && (bs[2]==1 || (bs[2]==0 && bs[3]==1)))){ u32 p=0;
    while(p+4<=slen){ u32 L=((u32)bs[p]<<24)|((u32)bs[p+1]<<16)|((u32)bs[p+2]<<8)|bs[p+3]; if(!L || (u64)p+4+L>slen || (bs[p+4]&0x80)){ nals=0; break; }   /* 64-bit: a huge L must not wrap past the check */ p+=4+L; nals++; }
    if(p!=slen) nals=0; if(!nals) nals=~0u; }
  H264Job* j=h264_job_begin(hn+slen+16); if(!j) return;
  u32 o=0; u8* buf=j->data;
  if(hn!=g_last_hdr_n || memcmp(hdr,g_last_hdr,hn)){ memcpy(buf,hdr,hn); o=hn; memcpy(g_last_hdr,hdr,hn); g_last_hdr_n=hn; }
  if(nals==~0u){ buf[o++]=0; buf[o++]=0; buf[o++]=1; }
  memcpy(buf+o,bs,slen);
  if(nals && nals!=~0u) for(u32 p=0;p<slen;){ u8* q=buf+o+p; u32 L=((u32)q[0]<<24)|((u32)q[1]<<16)|((u32)q[2]<<8)|q[3]; q[0]=q[1]=q[2]=0; q[3]=1; p+=4+L; }
  j->n=o+slen;
  u32 idx=(rd32(ps,0xB4)>>2)&0x7F; u64 luma= idx<17? (u64)r[(0x430+4*idx)/4]<<8 : 0;   /* CurrPicIdx: which of the picture surfaces it is decoded into */
#ifdef SWR_HAVE_VP9
  for(int i=0;i<32;i++) if(decoded_surfaces[i].luma==luma) decoded_surfaces[i].used=0;
#endif
  h264_job_submit(luma);
  /* nvdec_status_s at method 0x424. players check it, a status of all zeros means the frame failed */
  { u64 st_iova=(u64)r[0x424/4]<<8; u8* sp= st_iova? iova_ptr(st_iova,16) : NULL;
    if(sp){ u32 v[4]={ rd32(ps,0x64)*rd32(ps,0x68), 0, 100000, 0 }; memcpy(sp,v,16); } }
  { static u32 njobs; njobs++; if(njobs%120==0) LOG("video: %u NVDEC jobs so far, %u pictures decoded\n",njobs,g_vframes);
    if(njobs<=3) LOG("video: NVDEC H.264 job: %ux%u MBs, %u bytes\n",rd32(ps,0x64),rd32(ps,0x68),slen); }
#endif
}

/* VIC output surface config, u64 at config(0x708)+0x20:
   0-6 format (0x1F A8B8G8R8, 0x20 A8R8G8B8, 0x44 NV12), 11-14 bl kind, 15-18 block height log2,
   32-45 width-1, 46-59 height-1 */
u64 bl_offset(u32 x_bytes, u32 y, u32 z, u32 width_bytes, u32 height, u32 bh_log2, u32 bd_log2);

static u8 clamp8(int v){ return v<0? 0 : v>255? 255 : (u8)v; }

#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>

/* Scale pairs in 32-bit lanes so the limited-range BT.601 sums cannot wrap
   before rounding. Return eight channels clipped to unsigned bytes. */
static __m128i vic_channel(__m128i y, __m128i uv, u32 coefficients, __m128i add_lo, __m128i add_hi){
  __m128i coeff=_mm_set1_epi32((i32)coefficients);
  __m128i lo=_mm_madd_epi16(_mm_unpacklo_epi16(y,uv),coeff);
  __m128i hi=_mm_madd_epi16(_mm_unpackhi_epi16(y,uv),coeff);
  lo=_mm_srai_epi32(_mm_add_epi32(lo,add_lo),8);
  hi=_mm_srai_epi32(_mm_add_epi32(hi,add_hi),8);
  return _mm_packus_epi16(_mm_packs_epi32(lo,hi),_mm_setzero_si128());
}
#endif

static void vic_rgba_row(u8* row, const u8* y_plane, const u8* uv, u32 width, int rgba){
  u32 x=0;
#if defined(__x86_64__) || defined(_M_X64)
  const __m128i zero=_mm_setzero_si128(), round=_mm_set1_epi32(128);
  const __m128i bias=_mm_set1_epi16(128), byte_mask=_mm_set1_epi16(255);
  for(;x+8<=width;x+=8){
    __m128i y=_mm_loadl_epi64((const __m128i*)(y_plane+x));
    __m128i chroma=_mm_loadl_epi64((const __m128i*)(uv+x));
    y=_mm_sub_epi16(_mm_unpacklo_epi8(y,zero),_mm_set1_epi16(16));
    __m128i u=_mm_sub_epi16(_mm_and_si128(chroma,byte_mask),bias);
    __m128i v=_mm_sub_epi16(_mm_srli_epi16(chroma,8),bias);
    u=_mm_unpacklo_epi16(u,u); v=_mm_unpacklo_epi16(v,v);
    const __m128i u_green=_mm_set1_epi32(0xFF9C); /* -100 * U */
    __m128i g_lo=_mm_add_epi32(round,_mm_madd_epi16(_mm_unpacklo_epi16(u,zero),u_green));
    __m128i g_hi=_mm_add_epi32(round,_mm_madd_epi16(_mm_unpackhi_epi16(u,zero),u_green));
    __m128i red=vic_channel(y,v,(409u<<16)|298u,round,round);
    __m128i green=vic_channel(y,v,((u32)(u16)-208<<16)|298u,g_lo,g_hi);
    __m128i blue=vic_channel(y,u,(516u<<16)|298u,round,round);
    __m128i first=_mm_unpacklo_epi8(rgba? red : blue,green);
    __m128i second=_mm_unpacklo_epi8(rgba? blue : red,_mm_set1_epi8(-1));
    _mm_storeu_si128((__m128i*)(row+x*4),_mm_unpacklo_epi16(first,second));
    _mm_storeu_si128((__m128i*)(row+x*4+16),_mm_unpackhi_epi16(first,second));
  }
#endif
  for(;x<width;x++){
    int c=((int)y_plane[x]-16)*298, d=(int)uv[x&~1u]-128, e=(int)uv[(x&~1u)+1]-128;
    u8* o=row+x*4;
    o[rgba? 0 : 2]=clamp8((c+409*e+128)>>8);
    o[1]=clamp8((c-100*d-208*e+128)>>8);
    o[rgba? 2 : 0]=clamp8((c+516*d+128)>>8);
    o[3]=255;
  }
}

static void vic_put(u8* base, u64 off, const u8* src, u32 n, u64 lim){ if(off+n<=lim) memcpy(base+off,src,n); }
void nvn_video_picture(void* p, u64 n, int done);   /* nvn_hook.c */
void gpu_note_ext_write(const void* p, u64 len);   /* textures over a VIC output are checked again on their next use */

static void vic_execute(u32* r){
  u8* fy=g_fy; u8* fuv=g_fuv; u32 fw=g_fw, fh=g_fh;
#ifdef SWR_HAVE_VP9
  DecodedSurface* picture=decoded_surface_find((u64)r[0x400/4]<<8);
  if(picture){ fy=picture->y; fuv=picture->uv; fw=picture->w; fh=picture->h; }
  else
#endif
  {
#ifndef SWR_NO_H264
    H264Pic* k= g_dec_thread? h264_picture((u64)r[0x400/4]<<8) : NULL; if(k){ fy=k->y; fuv=k->uv; fw=k->w; fh=k->h; }
#endif
  }
  if(!fy || !fuv || !fw || !fh) return;
  { static u32 nv; nv++; if(nv%120==0) LOG("video: %u VIC jobs so far\n",nv); }
  u64 ly=(u64)r[0x720/4]<<8, lc=(u64)r[0x724/4]<<8, cfg_iova=(u64)r[0x708/4]<<8;
  u8* cs=iova_ptr(cfg_iova,0x28); u64 cfg=0; if(cs) memcpy(&cfg,cs+0x20,8);
  u32 fmt=(u32)(cfg&0x7F), blk=(u32)((cfg>>11)&15), bh=(u32)((cfg>>15)&15);
  u32 sw=(u32)((cfg>>32)&0x3FFF)+1, sh=(u32)((cfg>>46)&0x3FFF)+1;
  if(!cs){ fmt=0x44; sw=fw; sh=fh; }
  if(getenv("SWR_VIC_FMT")) fmt=(u32)strtoul(getenv("SWR_VIC_FMT"),0,0);
  u32 w=fw<sw? fw : sw, h=fh<sh? fh : sh;
  { static int said; static u32 size; if(said<3 || (size!=(sw<<16|sh) && said<12)){ said++; size=sw<<16|sh; LOG("video: VIC config %016llx: format %x, %s (block height %u), surface %ux%u, picture %ux%u\n",(unsigned long long)cfg,fmt,blk? "block linear" : "pitch linear",1u<<bh,sw,sh,fw,fh); } }
  if(fmt==0x1F || fmt==0x20){
    u32 pitch=sw*4; u64 lim= blk? (u64)((pitch+63)&~63u)*(((sh+(8u<<bh)-1)/(8u<<bh))*(8u<<bh)) : (u64)pitch*sh;
    u8* py=iova_ptr(ly,lim); if(!py){ py=iova_ptr(ly,(u64)pitch*h); lim=(u64)pitch*h; }
    if(!py){ static int said; if(said<4){ said++; LOG("video: VIC output at iova %llx not mapped\n",(unsigned long long)ly); } return; }
    nvn_video_picture(py,lim,0);
    static u8* row; static u32 rcap; if(rcap<pitch){ row=realloc(row,pitch); rcap=pitch; }
    for(u32 y=0;y<h;y++){
      const u8* Y=fy+(u64)y*fw; const u8* UV=fuv+(u64)(y/2)*fw;
      vic_rgba_row(row,Y,UV,w,fmt==0x1F);
      if(!blk) vic_put(py,(u64)y*pitch,row,w*4,lim);
      else for(u32 xb=0;xb<w*4;xb+=16){ u32 n=w*4-xb<16? w*4-xb : 16; vic_put(py,bl_offset(xb,y,0,pitch,sh,bh,0),row+xb,n,lim); } }
    nvn_video_picture(py,lim,1); gpu_note_ext_write(py,lim);
    { static int said; if(said<2){ said++; LOG("video: VIC wrote a %ux%u RGBA picture at iova %llx\n",w,h,(unsigned long long)ly); } }
    return; }
  /* NV12. pitch linear rows are 256 aligned */
  u32 pitch= blk? sw : (sw+255)&~255u;
  u64 ylim=(u64)pitch*sh, clim=(u64)pitch*((sh+1)/2);
  if(blk){ u32 gy=8u<<bh; u64 row=(pitch+63)&~63u; ylim=row*((sh+gy-1)/gy*gy); clim=row*(((sh+1)/2+gy-1)/gy*gy); }
  u8* py=iova_ptr(ly,ylim); u8* pc= lc? iova_ptr(lc,clim) : NULL;
  if(!py){ static int said; if(said<4){ said++; LOG("video: VIC output luma at iova %llx not mapped\n",(unsigned long long)ly); } return; }
  nvn_video_picture(py,ylim,0); if(pc) nvn_video_picture(pc,clim,0);
  for(u32 y=0;y<h;y++){ const u8* s=fy+(u64)y*fw;
    if(!blk) vic_put(py,(u64)y*pitch,s,w,ylim);
    else for(u32 x=0;x<w;x+=16){ u32 n=w-x<16? w-x : 16; vic_put(py,bl_offset(x,y,0,pitch,sh,bh,0),s+x,n,ylim); } }
  if(pc) for(u32 y=0;y<h/2;y++){ const u8* s=fuv+(u64)y*fw;
    if(!blk) vic_put(pc,(u64)y*pitch,s,w,clim);
    else for(u32 x=0;x<w;x+=16){ u32 n=w-x<16? w-x : 16; vic_put(pc,bl_offset(x,y,0,pitch,(sh+1)/2,bh,0),s+x,n,clim); } }
  nvn_video_picture(py,ylim,1); if(pc) nvn_video_picture(pc,clim,1);
  gpu_note_ext_write(py,ylim); if(pc) gpu_note_ext_write(pc,clim);
  { static int said; if(said<2){ said++; LOG("video: VIC wrote a %ux%u NV12 picture (luma iova %llx, chroma %llx, pitch %u)\n",w,h,(unsigned long long)ly,(unsigned long long)lc,pitch); } } }

/* ------------------------------------------------------------ host1x command stream */
typedef struct { int is_vic; u32 syncpt; u32 regs[0x1000/4]; u32 method; } H1Ch;

static void dev_method(H1Ch* ch, u32 m, u32 v){
  u32 off=m<<2; if(off<0x1000) ch->regs[off/4]=v;
  if(off==0x300){ if(ch->is_vic) vic_execute(ch->regs); else nvdec_execute(ch->regs); } }

static void reg_write(H1Ch* ch, u32 cls, u32 off, u32 v){
  if(cls==0x1) return;                       /* host1x class itself, incrs are already counted from the submit */
  if(off==0x10) ch->method=v; else if(off==0x11) dev_method(ch,ch->method,v); }

static void run_words(H1Ch* ch, const u32* w, u32 n){
  u32 cls=ch->is_vic? 0x5D : 0xF0;
  for(u32 i=0;i<n;){
    u32 x=w[i++], op=x>>28;
    switch(op){
      case 0: { cls=(x>>6)&0x3FF; u32 off=(x>>16)&0xFFF, mask=x&0x3F; for(int b=0;b<6;b++) if(mask&(1u<<b)){ if(i>=n) return; reg_write(ch,cls,off+b,w[i++]); } break; }
      case 1: { u32 off=(x>>16)&0xFFF, c=x&0xFFFF; for(u32 k=0;k<c && i<n;k++) reg_write(ch,cls,off+k,w[i++]); break; }
      case 2: { u32 off=(x>>16)&0xFFF, c=x&0xFFFF; for(u32 k=0;k<c && i<n;k++) reg_write(ch,cls,off,w[i++]); break; }
      case 3: { u32 off=(x>>16)&0xFFF, mask=x&0xFFFF; for(int b=0;b<16;b++) if(mask&(1u<<b)){ if(i>=n) return; reg_write(ch,cls,off+b,w[i++]); } break; }
      case 4: reg_write(ch,cls,(x>>16)&0xFFF,x&0xFFFF); break;
      default: { static int said; if(said<6){ said++; LOG("video: host1x opcode %u not handled (word %08x)\n",op,x); } return; }
    } } }

/* ------------------------------------------------------------ channel ioctls */
/* the channel syncpoints come from the same allocator as the GPU ones, so they're low numbers like yuzu gives out.
   NVIDIA's video library (NvMMLite) indexes a per syncpoint table with the id GET_SYNCPOINT returns: an id past 191
   left the entry at 0x7fbfffff (kirby star allies crashed in NvRmStreamFlush), and a high one like 185 walks off the
   end of the table (smo crashed in NvRmStreamBegin on its first VIC job) */
static H1Ch g_ch[2];

u32 host1x_ioctl(int is_vic, u32 cmd, u8* d, u32 n){
  h_init(); pm_lock(&g_hlk);
  H1Ch* ch=&g_ch[is_vic? 1 : 0]; ch->is_vic=is_vic; if(!ch->syncpt) ch->syncpt=syncpt_alloc();
  u32 r=0, grp=(cmd>>8)&0xFF, nr=cmd&0xFF;
  if(grp==0x48){ /* SET_NVMAP_FD etc */ }
  else if(grp==0) switch(nr){
    case 0x01: { /* SUBMIT: counts, cmdbufs {memid, offset, words}, relocs, reloc shifts, syncpt incrs {id, n, ?x3}, fences {id, value} */
      u32 ncb=rd32(d,0), nrel=rd32(d,4), nsp=rd32(d,8), nfe=rd32(d,12); u64 o=16;   /* 64-bit: guest counts must not wrap past the size check */
      u32 cbo=(u32)o; o+=(u64)ncb*12+(u64)nrel*20; u32 spo=(u32)o; o+=(u64)nsp*20; u32 feo=(u32)o;
      if(o>n){ r=1; break; }
      for(u32 i=0;i<ncb;i++){ u32 mem=rd32(d,cbo+i*12), off=rd32(d,cbo+i*12+4), wc=rd32(d,cbo+i*12+8);
        u64 a=nvmap_addr(mem); if(!a) a=nvmap_addr_by_id(mem); if(!a || !wc || wc>0x100000) continue;
        run_words(ch,(const u32*)GP(a+off),wc); }
      for(u32 i=0;i<nsp;i++){ u32 id=rd32(d,spo+i*20), inc=rd32(d,spo+i*20+4); if(!id) id=ch->syncpt;
        for(u32 k=0;k<inc && k<64;k++) syncpt_incr(id);
        if(i<nfe && feo+i*4+4<=n){ u32 v=syncpt_read(id); memcpy(d+feo+i*4,&v,4); } }   /* fence thresholds, u32 each */
      { static int said; if(said<3){ said++; LOG("video: %s submit: %u command buffers, %u relocs, %u syncpoint increments, %u fences (%u bytes)\n",is_vic? "vic" : "nvdec",ncb,nrel,nsp,nfe,n); } }
      break; }
    case 0x02: { u32 v=ch->syncpt; memcpy(d+4,&v,4); break; }          /* GET_SYNCPOINT */
    case 0x03: { u32 v=0; memcpy(d+4,&v,4); break; }                    /* GET_WAITBASE */
    case 0x07: break;                                                   /* SET_SUBMIT_TIMEOUT */
    case 0x09: { u32 ne=rd32(d,0); for(u32 i=0;i<ne && 12+i*8+8<=n;i++){ u32 h=rd32(d,12+i*8); u32 io=iova_map(h); memcpy(d+12+i*8+4,&io,4); } break; }   /* MAP_BUFFER */
    case 0x0A: { u32 ne=rd32(d,0); for(u32 i=0;i<ne && 12+i*8+8<=n;i++) iova_unmap(rd32(d,12+i*8)); break; }   /* UNMAP_BUFFER */
    default: { static int said; if(said<8){ said++; LOG("video: %s ioctl %08x not handled\n",is_vic? "vic" : "nvdec",cmd); } break; }
  }
  else { static int said; if(said<8){ said++; LOG("video: %s ioctl %08x not handled\n",is_vic? "vic" : "nvdec",cmd); } }
  pm_unlock(&g_hlk); return r; }
