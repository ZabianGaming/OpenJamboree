// The resolution scale (resolution=, F1), included by vk_tex.c. The game keeps its own sizes and coordinates; the images it renders into are made larger or
// smaller, and the replay turns every size and position it hands to Vulkan into the image's own (vkt_image.scale; w and h are the image's, nw and nh the game's).
// Shaders need no change: the translator divides the pixel position by the support buffer's scale (vk_replay.c support_info).
// mkw-recomp changes the game's own render size instead, with patches to its code, an archive and a memory pool per game version, before the start. Here the
// scale changes while playing, as on OpenGL (gpu_gl.c rt_rescale), and the game's code and memory stay as they are.
// NVN does not say what is a render target: an image is resized when it is attached at another scale than wanted (vk_replay.c targets_scale), so a change
// of the setting reaches each target at its next use, with what it held
#include "../../render_scale.h"
extern float g_opt_resf;
int g_vkt_scaling;   // the scale is not 100%, or some image still has another one: the replay looks for work only then
static float g_rs_want = 1, g_rs_top = 1, g_rs_req, g_rs_cap = 4;   // want: in use. top: what the setting and the video memory allow
 static uint64_t g_rs_req_t; static int g_rs_nscaled, g_rs_w, g_rs_h;
static __thread float t_rs_make;   // image_create_: the scale of the image being made, 0 = the game's size

float vkt_want_scale(void) { return g_rs_want; }
static void scale_shape(vkt_image *im, float s) {
    im->nw = im->w; im->nh = im->h; im->scale = 1;
    if (s <= 0 || s == 1) return;
    im->scale = s; im->w = swr_scaled_dim(im->w, s); im->h = swr_scaled_dim(im->h, s);
}
static uint32_t level_count(uint32_t w, uint32_t h) { uint32_t n = 1; for (uint32_t s = w > h ? w : h; s > 1; s >>= 1) n++; return n; }
int vkt_can_scale(const vkt_image *im, float s) {
    if (im->cls != VKT_GPU || im->sp || im->fixed || im->unfit == s) return 0;
    if (im->vtype != VK_IMAGE_VIEW_TYPE_2D && im->vtype != VK_IMAGE_VIEW_TYPE_2D_ARRAY) return 0;   // cube maps and volumes hold data by position
    if (!(im->usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))) return 0;
    if (swr_rt_scale(im->nw, im->nh, s) == 1.0f) return s == 1.0f;
    uint32_t w = swr_scaled_dim(im->nw, s), h = swr_scaled_dim(im->nh, s), top = g_vk.props.limits.maxImageDimension2D;
    return w <= top && h <= top && im->levels <= level_count(w, h);
}
// im's picture at one level, drawn into dst's at whatever size that is. Both in their resting layouts; the caller has ended the pass
static void scale_blit(VkCommandBuffer cb, const vkt_image *im, uint32_t level, uint32_t layer, const vkt_image *dst, uint32_t dlevel, uint32_t dlayer, uint32_t layers) {
    VkImageBlit b = {{im->aspect, level, layer, layers}, {{0, 0, 0}, {(int32_t)mip(im->w, level), (int32_t)mip(im->h, level), 1}},
                     {im->aspect, dlevel, dlayer, layers}, {{0, 0, 0}, {(int32_t)mip(dst->w, dlevel), (int32_t)mip(dst->h, dlevel), 1}}};
    int nearest = (im->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) || !(im->fi->feat & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
    vkCmdBlitImage(cb, im->img, im->rest, dst->img, dst->rest, 1, &b, nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
}
static int scale_blits(const vkt_image *im) {
    VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    return im->rest == VK_IMAGE_LAYOUT_GENERAL && im->samples == VK_SAMPLE_COUNT_1_BIT && im->vtype != VK_IMAGE_VIEW_TYPE_3D && (im->fi->feat & need) == need;
}
static void scale_barrier(VkCommandBuffer cb) {
    vk_mem_barrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
}
static vkt_image *scale_make(const vkt_image *im, float s) {
    tex_t t; memset(&t, 0, sizeof t);
    t.pool = im->pool; t.off = im->off; t.mem = im->mem; t.d = im->d; t.L.size = im->storage; t.serial = im->serial; t.has_layout = im->has_layout;
    t_rs_make = s; vkt_image *n = image_create_(&t, im->cls, 1); t_rs_make = 0;
    return n;
}
// Gives im another size, in place, with its content. In cb, outside a pass. 0 when it cannot be made (it stays as it is)
int vkt_rescale(vkt_image *im, float s, VkCommandBuffer cb) {
    if (im->scale == s) return 1;
    AcquireSRWLockExclusive(&g_lk);
    vkt_image *n = scale_make(im, s);
    if (!n) { ReleaseSRWLockExclusive(&g_lk); im->unfit = s; if (s > im->scale) { g_rs_cap = im->scale > 1 ? im->scale : 1; VKRED("no memory for the render targets at %.0f%%", s * 100); } return 0; }
    clear_new(n, cb);
    if (im->content && scale_blits(im)) {
        scale_barrier(cb);
        for (uint32_t l = 0; l < im->levels && l < n->levels; l++) scale_blit(cb, im, l, 0, n, l, 0, im->layers);
    }
    scale_barrier(cb);
    vkt_image old = *im;
    #define TAKE(f) im->f = n->f; n->f = old.f
    TAKE(img); TAKE(alloc); TAKE(w); TAKE(h); TAKE(scale); TAKE(view); TAKE(present_view); TAKE(nviews); TAKE(levels); TAKE(cube_compatible);
    #undef TAKE
    memcpy(im->views, n->views, sizeof im->views); memcpy(n->views, old.views, sizeof n->views);
    im->content = 1;
    g_rs_nscaled += (im->scale != 1) - (old.scale != 1);
    vk_retire(image_free_cb, n);   // the old image, once nothing drawn or shown with it is left
    InterlockedIncrement(&g_vkt_reg_gen);
    ReleaseSRWLockExclusive(&g_lk);
    static int nl; if (nl++ < 48) VKLOG("render target ser=%llu %ux%u %s, %u levels, %u layers: %ux%u -> %ux%u", (unsigned long long)im->serial, im->nw, im->nh, im->fi->name, im->levels, im->layers, old.w, old.h, im->w, im->h);
    return 1;
}
// A level of a resized image at the game's size, for copies that the game reads: an image of its own, for the caller to give back with vkt_native_done once
// its last use is recorded. NULL when it cannot be made
vkt_image *vkt_native_copy(vkt_image *im, uint32_t level, uint32_t layer, uint32_t layers, VkCommandBuffer cb) {
    if (!scale_blits(im)) return NULL;
    AcquireSRWLockExclusive(&g_lk);
    vkt_image *n = scale_make(im, 0);
    if (n) {
        clear_new(n, cb); scale_barrier(cb);
        scale_blit(cb, im, level, layer, n, level, layer, layers);
        scale_barrier(cb);
    }
    ReleaseSRWLockExclusive(&g_lk);
    return n;
}
void vkt_native_done(vkt_image *n) { if (n) vk_retire(image_free_cb, n); }
// Dynamic resolution (dynamic_resolution=, F1): the scale to use, between dynamic_resolution_min and top. OpenGL judges the load by the time its thread
// waits (gpu_gl.c res_dyn_step) and steps by 10%; here the GPU says how long each frame took, so one step can go most of the way.
// Down: a second of missed frames while the GPU's work alone fills a frame's time. Slow frames for any other reason (the CPU, loading, a pipeline) change nothing.
// Up: after 20 s without a step down, when the larger picture should still leave a quarter of the time free. The estimate comes from the pixel count, and
// the frame rate does not matter: when the CPU holds it down, a smaller picture is no help. A step
// up that has to be taken back doubles the wait, up to 160 s, so a scene at the limit does not swing between two sizes
static float dyn_floor(float s) { return floorf(s * 10 + 0.01f) / 10; }   // steps of 10%, so that the sizes in use stay few
static float scale_dynamic(float top, uint64_t now) {
    extern int g_opt_resdyn, g_opt_fps; extern float g_opt_resmin; uint64_t vkr_gpu_ns(void);
    static float cur; static uint64_t t0, f0, g0, t_down, t_up, wait = 20000000000ull; static int slow, hold;
    if (!g_opt_resdyn) { cur = 0; t0 = 0; return top; }
    if (cur <= 0 || cur > top) cur = top;
    float mn = g_opt_resmin < top ? g_opt_resmin : top; if (cur < mn) cur = mn;
    if (!t0 || now - t0 >= 2000000000ull) { t0 = now; f0 = g_frame; g0 = vkr_gpu_ns(); slow = 0; return cur; }   // the start, or a stop (loading, the window)
    if (now - t0 < 500000000ull) return cur;
    double dt = (double)(now - t0), n = (double)(g_frame - f0), gpu = (double)(vkr_gpu_ns() - g0) / n;   // gpu: ns per frame
    t0 = now; f0 = g_frame; g0 = vkr_gpu_ns();
    if (hold > 0) { hold--; return cur; }   // frames recorded before the last step are still coming out
    double hz = g_opt_fps > 60 ? g_opt_fps : 60, per = 1e9 / hz;   // the game's own rate, or a higher limit the player chose
    // A frame that takes too long waits for the next refresh, so the GPU may look idle for up to half of the time: its time per frame decides, not how busy
    // it is. Idle for longer than that, it is not what holds the frames up
    int missed = dt / n > per * 1.05, full = gpu > 0.9 * per && gpu > 0.5 * dt / n;
    if (missed && full) {
        if (++slow < 2 || cur <= mn + 0.01f) return cur;
        float r = (float)sqrt(0.85 * per / gpu), s = dyn_floor(cur * (r < 0.7f ? 0.7f : r)); if (s > cur - 0.1f) s = cur - 0.1f; if (s < mn) s = mn;
        if (t_up && now - t_up < 15000000000ull) { if (wait < 160000000000ull) wait *= 2; } else if (now - t_down > 300000000000ull) wait = 20000000000ull;
        VKLOG("dynamic resolution: %.1f FPS with %.1f ms of GPU work a frame: %.0f%% -> %.0f%%", n * 1e9 / dt, gpu / 1e6, cur * 100, s * 100);
        cur = s; t_down = now; t_up = 0; slow = 0; hold = 1;
        return cur;
    }
    slow = 0;
    if (cur < top - 0.01f && now - t_down > wait) {
        float s = dyn_floor(cur * (float)sqrt(0.75 * per / (gpu > 1 ? gpu : 1))), one = dyn_floor(cur + 0.1f); if (one > top) one = top;
        if (s > cur * 1.25f) s = dyn_floor(cur * 1.25f);
        if (s > top) s = top;
        if (s < one && (double)one * one / (cur * cur) * gpu < 0.75 * per) s = one;
        if (s < one) return cur;
        VKLOG("dynamic resolution: %.1f ms of GPU work a frame: %.0f%% -> %.0f%%", gpu / 1e6, cur * 100, s * 100);
        cur = s; t_up = now; hold = 1;
    }
    return cur;
}
// Once a frame: the scale asked for, 0.3 s after its last change (stepping through the menu resizes once), and what the video memory allows. The guard is
// OpenGL's (gpu_gl.c res_mem_step): the targets in use at their own size, the free memory, and a reserve for the game's textures
static void scale_frame(void) {
    uint64_t now = now_ns(); static uint64_t last; static int started;
    if (g_opt_resf != g_rs_req) { g_rs_req = g_opt_resf; g_rs_req_t = now; }
    if (now - last >= 1000000000ull) {
        last = now; double nat = 0, cur = 0; uint32_t bw = 0, bh = 0; int scaled = 0;
        AcquireSRWLockShared(&g_lk);
        for (uint32_t i = 0; i < g_share.cap; i++) {
            const vkt_image *o = g_share.vals[i]; if (!o) continue;
            scaled += o->scale != 1;
            if (!o->target || g_frame - o->last_frame > 120 || swr_rt_scale(o->nw, o->nh, 2) == 1) continue;
            nat += (double)o->alloc.size / ((double)o->scale * o->scale); cur += (double)o->alloc.size;
            if (!(o->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) && o->nw * 2 >= o->nh * 3 && o->nw * 10 <= o->nh * 21 && (uint64_t)o->nw * o->nh > (uint64_t)bw * bh) { bw = o->nw; bh = o->nh; }
        }
        ReleaseSRWLockShared(&g_lk);
        g_rs_nscaled = scaled;
        if (bw) { g_rs_w = (int)bw; g_rs_h = (int)bh; }
        uint64_t budget, usage;
        if (nat > 0 && vk_budget(&budget, &usage) && budget) {
            const char *e = getenv("SWR_TEST_VRAM_FREE_MB"); double left = e ? atof(e) * 1048576 : (double)budget - (double)usage;   // tests: pretend this much is free
            double reserve = budget * 0.10 > 512.0 * 1048576 ? budget * 0.10 : 512.0 * 1048576, room = left + cur - reserve;
            float mx = room > 0 ? (float)sqrt(room / nat) : 1; mx = mx < 1 ? 1 : mx > 4 ? 4 : mx;
            if (fabsf(mx - g_rs_cap) > 0.05f) { g_rs_cap = mx; VKLOG("video memory: %.0f MB free, render targets %.0f MB at 100%%: scales up to %.0f%% fit", left / 1048576, nat / 1048576, mx * 100); }
        }
    }
    if (!started || now - g_rs_req_t >= 300000000ull) {
        float s = g_rs_req > 1 && g_rs_req > g_rs_cap ? g_rs_cap : g_rs_req;
        if (s < g_rs_req && fabsf(s - g_rs_top) < 0.1f && g_rs_top <= g_rs_cap) s = g_rs_top;   // the limit moves a little all the time: no resize for that
        if (s != g_rs_top) { VKLOG("internal resolution %.0f%% -> %.0f%%%s", g_rs_top * 100, s * 100, s < g_rs_req ? " (the video memory allows no more)" : ""); g_rs_top = s; }
        started = 1;
    }
    g_rs_want = scale_dynamic(g_rs_top, now);
    g_vkt_scaling = g_rs_want != 1 || g_rs_nscaled > 0;
}
// For the F1 menu (settings_ui.c, through nvn_hook.c)
void vkt_scale_info(float *now, float *cap, int *w, int *h) { *now = g_rs_want; *cap = g_rs_cap; *w = g_rs_w; *h = g_rs_h; }
