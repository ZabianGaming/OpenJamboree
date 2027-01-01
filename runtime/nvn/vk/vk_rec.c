// F6 recording (vk_rec.h). Behaviour follows OpenGL's recorder (gpu_gl.c rec_capture): the picture is converted to NV12 on the GPU at the window's size, read back
// a few frames later, and the encoder (rec_win32.c) writes an H.264 .mp4 with the sound beside it. In smooth mode (main.c) the game's clock slows down instead of
// the video dropping frames. It has its own submissions, so it goes on while the window is minimized. mkw-recomp has no recorder to follow.
#include "vk_rec.h"
#ifdef __linux__   // the encoder is Windows' own
int vkrec_attention(void) { return 0; }
int vkrec_poll(int w, int h) { (void)w; (void)h; return 0; }
void vkrec_size(int *w, int *h) { *w = *h = 0; }
void vkrec_frame(const vkp_source *s, const float uv[4], const int r[4], float k, uint64_t v, uint64_t g) { (void)s; (void)uv; (void)r; (void)k; (void)v; (void)g; }
void vkrec_finish(void) {}
#else
#define present_vert_spv record_vert_spv   // the header defines a global, and vk_present.c has it too
#include "present_vert.h"
#include "record_frag.h"
#include <math.h>
#include <string.h>

extern volatile int g_rec_toggle; void backend_rec_state(int on);                       // runtime/backend_win32.c
int rec_path(wchar_t *path); int rec_open(const wchar_t *path, int w, int h, int fps);   // runtime/rec_win32.c
void rec_frame(const uint8_t *nv12, int64_t t100, int64_t dur100); void rec_close(void); void rec_audio_start(uint64_t epoch); int rec_failed(void);
extern int g_opt_rec_fps; void swr_record_clock(int on); int swr_smooth_clock(void); uint64_t guest_ns(void);   // runtime/main.c

enum { NS = 4 };
typedef struct { VkCommandPool pool; VkCommandBuffer cb; VkFence fence; VkDescriptorSet ds; VkBuffer buf; vk_alloc mem; int shows; } slot_t;   // shows: video frames up to and with it
static struct {
    _Atomic int on, exit; int w, h, fps;
    VkDescriptorSetLayout dsl; VkPipelineLayout pl; VkDescriptorPool dp; VkSampler samp; VkPipeline pipe[2];
    VkImage img[2]; VkImageView view[2]; vk_alloc mem[2];   // luma, chroma
    slot_t s[NS]; uint64_t head, tail;   // captures submitted, captures given to the encoder
    uint64_t epoch, want, out;   // the game's clock at the start; video frames the captures cover; video frames written
} R;

static int make_pipe(int k) {
    VkShaderModuleCreateInfo mi[2] = {{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof present_vert_spv, present_vert_spv},
                                      {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof record_frag_spv, record_frag_spv}};
    VkShaderModule m[2] = {0}; for (int i = 0; i < 2; i++) vk_module(&mi[i], &m[i], "internal-record", "runtime");
    VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, m[0], "main", NULL},
                                             {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, m[1], "main", NULL}};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, NULL, 0, VK_FALSE, VK_FALSE, VK_POLYGON_MODE_FILL,
                                                 VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, VK_FALSE, 0, 0, 0, 1.0f};
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState ba = {VK_FALSE, 0, 0, 0, 0, 0, 0, 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &ba};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn};
    VkFormat fmt = k ? VK_FORMAT_R8G8_UNORM : VK_FORMAT_R8_UNORM;
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &fmt, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED};
    VkGraphicsPipelineCreateInfo pci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, st, &vi, &ia, NULL, &vp, &rs, &ms, NULL, &cb, &ds, R.pl,
                                        VK_NULL_HANDLE, 0, VK_NULL_HANDLE, -1};
    VkResult r = m[0] && m[1] ? vkCreateGraphicsPipelines(g_vk.dev, VK_NULL_HANDLE, 1, &pci, NULL, &R.pipe[k]) : VK_ERROR_UNKNOWN;   // small: kept out of the saved cache
    for (int i = 0; i < 2; i++) if (m[i]) vkDestroyShaderModule(g_vk.dev, m[i], NULL);
    if (r != VK_SUCCESS) R.pipe[k] = VK_NULL_HANDLE;
    return r == VK_SUCCESS;
}
// What does not depend on the picture's size: made at the first recording and kept
static int make_fixed(void) {
    if (R.pipe[1]) return 1;
    VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo dl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &b};
    if (!R.dsl && vkCreateDescriptorSetLayout(g_vk.dev, &dl, NULL, &R.dsl) != VK_SUCCESS) return 0;
    VkPushConstantRange pcr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 48};
    VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &R.dsl, 1, &pcr};
    if (!R.pl && vkCreatePipelineLayout(g_vk.dev, &pl, NULL, &R.pl) != VK_SUCCESS) return 0;
    VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, NULL, 0, VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST,
                               VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0, VK_FALSE, 1, VK_FALSE,
                               VK_COMPARE_OP_NEVER, 0, 0, VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, VK_FALSE};
    if (!R.samp && vkCreateSampler(g_vk.dev, &sci, NULL, &R.samp) != VK_SUCCESS) return 0;
    if (!R.dp) {
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, NS};
        VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, NS, 1, &ps};
        if (vkCreateDescriptorPool(g_vk.dev, &dp, NULL, &R.dp) != VK_SUCCESS) { R.dp = VK_NULL_HANDLE; return 0; }
        for (int i = 0; i < NS; i++) {
            slot_t *s = &R.s[i];
            VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, g_vk.qfam};
            if (vkCreateCommandPool(g_vk.dev, &pci, NULL, &s->pool) != VK_SUCCESS) return 0;
            VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, s->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
            VkFenceCreateInfo fc = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            VkDescriptorSetAllocateInfo da = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, R.dp, 1, &R.dsl};
            if (vkAllocateCommandBuffers(g_vk.dev, &ai, &s->cb) != VK_SUCCESS || vkCreateFence(g_vk.dev, &fc, NULL, &s->fence) != VK_SUCCESS ||
                vkAllocateDescriptorSets(g_vk.dev, &da, &s->ds) != VK_SUCCESS) return 0;
        }
    }
    return R.s[NS - 1].ds && make_pipe(0) && make_pipe(1);
}
static void free_sized(void) {
    for (int k = 0; k < 2; k++) {
        if (R.view[k]) vkDestroyImageView(g_vk.dev, R.view[k], NULL);
        if (R.img[k]) vkDestroyImage(g_vk.dev, R.img[k], NULL);
        if (R.mem[k].mem) vk_free_mem(&R.mem[k]);
        R.view[k] = VK_NULL_HANDLE; R.img[k] = VK_NULL_HANDLE; memset(&R.mem[k], 0, sizeof R.mem[k]);
    }
    for (int i = 0; i < NS; i++) {
        slot_t *s = &R.s[i];
        if (s->buf) vkDestroyBuffer(g_vk.dev, s->buf, NULL);
        if (s->mem.mem) vk_free_mem(&s->mem);
        s->buf = VK_NULL_HANDLE; memset(&s->mem, 0, sizeof s->mem);
    }
}
static int make_sized(void) {
    VkMemoryRequirements mr;
    for (int k = 0; k < 2; k++) {
        VkFormat fmt = k ? VK_FORMAT_R8G8_UNORM : VK_FORMAT_R8_UNORM;
        VkImageCreateInfo ic = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, fmt, {(uint32_t)R.w >> k, (uint32_t)R.h >> k, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT,
                                VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED};
        if (vkCreateImage(g_vk.dev, &ic, NULL, &R.img[k]) != VK_SUCCESS) { R.img[k] = VK_NULL_HANDLE; return 0; }
        vkGetImageMemoryRequirements(g_vk.dev, R.img[k], &mr);
        if (vk_alloc_mem(&mr, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &R.mem[k])) { memset(&R.mem[k], 0, sizeof R.mem[k]); return 0; }
        if (vkBindImageMemory(g_vk.dev, R.img[k], R.mem[k].mem, R.mem[k].off) != VK_SUCCESS) return 0;
        VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, R.img[k], VK_IMAGE_VIEW_TYPE_2D, fmt, {0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(g_vk.dev, &vci, NULL, &R.view[k]) != VK_SUCCESS) { R.view[k] = VK_NULL_HANDLE; return 0; }
    }
    const VkMemoryPropertyFlags hc = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (int i = 0; i < NS; i++) {
        slot_t *s = &R.s[i];
        VkBufferCreateInfo bc = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, (VkDeviceSize)R.w * R.h * 3 / 2, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL};
        if (vkCreateBuffer(g_vk.dev, &bc, NULL, &s->buf) != VK_SUCCESS) { s->buf = VK_NULL_HANDLE; return 0; }
        vkGetBufferMemoryRequirements(g_vk.dev, s->buf, &mr);
        if (vk_alloc_mem(&mr, hc | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0, &s->mem) && vk_alloc_mem(&mr, hc, 0, &s->mem)) { memset(&s->mem, 0, sizeof s->mem); return 0; }
        if (!s->mem.map || vkBindBufferMemory(g_vk.dev, s->buf, s->mem.mem, s->mem.off) != VK_SUCCESS) return 0;
    }
    return 1;
}

static void emit(const uint8_t *p) {
    int64_t t = (int64_t)(R.out * 10000000ull / (unsigned)R.fps), e = (int64_t)((R.out + 1) * 10000000ull / (unsigned)R.fps);
    rec_frame(p, t, e - t); R.out++;
}
// Gives finished captures to the encoder in order, waiting for those before `until`; 0 = the GPU did not finish one
static int drain(uint64_t until) {
    while (R.tail < R.head) {
        slot_t *s = &R.s[R.tail % NS];
        VkResult r = R.tail < until ? vkWaitForFences(g_vk.dev, 1, &s->fence, VK_TRUE, 10000000000ull) : vkGetFenceStatus(g_vk.dev, s->fence);
        if (r == VK_NOT_READY) return 1;
        if (r != VK_SUCCESS) { VKRED("recorder: the GPU did not finish a picture (%d)", r); return 0; }
        // After a gap the picture before stays until this one came (its buffer is still intact, see vkrec_frame)
        const uint8_t *now = s->mem.map, *before = R.tail ? R.s[(R.tail - 1) % NS].mem.map : now;
        for (int i = 1; i < s->shows; i++) emit(before);
        emit(now);
        R.tail++;
    }
    return 1;
}

static void stop(void) {
    int idle = drain(R.head);
    rec_close();
    if (idle) free_sized();
    else {   // the GPU may still use them: left behind
        for (int k = 0; k < 2; k++) { R.img[k] = VK_NULL_HANDLE; R.view[k] = VK_NULL_HANDLE; memset(&R.mem[k], 0, sizeof R.mem[k]); }
        for (int i = 0; i < NS; i++) { R.s[i].buf = VK_NULL_HANDLE; memset(&R.s[i].mem, 0, sizeof R.s[i].mem); }
    }
    backend_rec_state(0); swr_record_clock(0);
    VKLOG("recorder: %llu pictures captured for %llu video frames", (unsigned long long)R.head, (unsigned long long)R.out);
    atomic_store(&R.on, 0);
}
static void start(int ww, int wh) {
    R.w = ww & ~3; R.h = wh & ~3; R.fps = g_opt_rec_fps > 0 ? g_opt_rec_fps : 60;
    if (R.w < 64 || R.h < 64) return;
    wchar_t path[MAX_PATH];
    if (!make_fixed() || !make_sized()) { VKRED("recorder: the video pictures (%dx%d) could not be made", R.w, R.h); free_sized(); return; }
    if (!rec_path(path) || !rec_open(path, R.w, R.h, R.fps)) { free_sized(); return; }
    R.head = R.tail = R.want = R.out = 0;
    for (int i = 0; i < NS; i++) vkResetFences(g_vk.dev, 1, &R.s[i].fence);
    swr_record_clock(1); R.epoch = guest_ns(); rec_audio_start(R.epoch);
    if (swr_smooth_clock()) VKLOG("recorder: smooth mode (the game runs in slow motion if the PC can't keep up; the video comes out at a steady %d FPS)", R.fps);
    atomic_store(&R.on, 1); backend_rec_state(1);
}

int vkrec_attention(void) { return g_rec_toggle || (atomic_load(&R.on) && (atomic_load(&R.exit) || rec_failed())); }
int vkrec_poll(int ww, int wh) {
    if (atomic_load(&R.on) && (atomic_load(&R.exit) || rec_failed())) stop();
    if (g_rec_toggle) { g_rec_toggle = 0; if (atomic_load(&R.on)) stop(); else if (!atomic_load(&R.exit)) start(ww, wh); }
    return atomic_load(&R.on);
}
void vkrec_size(int *w, int *h) { *w = R.w; *h = R.h; }
void vkrec_finish(void) { atomic_store(&R.exit, 1); for (int i = 0; i < 3000 && atomic_load(&R.on); i++) Sleep(10); }

void vkrec_frame(const vkp_source *src, const float uv[4], const int rect[4], float scale, uint64_t wait_value, uint64_t guest) {
    if (guest < R.epoch) return;   // presented before the start
    // Video frame k is at k / fps of the game's clock. A present about a frame after the last is the next one, whatever its jitter; after a gap the count follows the clock
    double ahead = (double)(guest - R.epoch) * R.fps / 1e9 - (double)R.want;
    if (ahead < -0.75) return;   // the game draws more pictures than the video has
    int shows = ahead < 0.75 ? 1 : (int)(ahead + 0.5) + 1;
    if (R.head >= NS - 1 && !drain(R.head - (NS - 2))) return;   // this slot's picture, and the one after it that may repeat it, are with the encoder
    slot_t *s = &R.s[R.head % NS];
    vkResetFences(g_vk.dev, 1, &s->fence);
    VkDescriptorImageInfo dii = {R.samp, src->view, src->layout};
    VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, s->ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &dii, NULL, NULL};
    vkUpdateDescriptorSets(g_vk.dev, 1, &w, 0, NULL);
    vkResetCommandPool(g_vk.dev, s->pool, 0);
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
    vkBeginCommandBuffer(s->cb, &bi);
    for (int k = 0; k < 2; k++) {
        uint32_t pw = (uint32_t)R.w >> k, ph = (uint32_t)R.h >> k;
        vk_image_barrier(s->cb, R.img[k], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         VK_PIPELINE_STAGE_2_COPY_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkClearValue black = {{{k ? 128 / 255.0f : 16 / 255.0f, 128 / 255.0f, 0, 0}}};
        VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, R.view[k], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, VK_NULL_HANDLE,
                                        VK_IMAGE_LAYOUT_UNDEFINED, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, black};
        VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, 0, {{0, 0}, {pw, ph}}, 1, 0, 1, &ca, NULL, NULL};
        int x = (rect[0] & ~1) >> k, y = (rect[1] & ~1) >> k, rw = (rect[2] & ~1) >> k, rh = (rect[3] & ~1) >> k;
        VkViewport vp = {(float)x, (float)y, (float)rw, (float)rh, 0, 1}; VkRect2D sc = {{x, y}, {(uint32_t)rw, (uint32_t)rh}};
        float n = ceilf((1 << k) * src->scale / scale - 0.01f), pc[12] = {uv[0], uv[1], uv[2], uv[3], (float)k, 0, 0, 0, 0, n < 1 ? 1 : n > 8 ? 8 : n, 0, 0};
        vkCmdBeginRendering(s->cb, &ri);
        vkCmdBindPipeline(s->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, R.pipe[k]);
        vkCmdSetViewport(s->cb, 0, 1, &vp); vkCmdSetScissor(s->cb, 0, 1, &sc);
        vkCmdBindDescriptorSets(s->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, R.pl, 0, 1, &s->ds, 0, NULL);
        vkCmdPushConstants(s->cb, R.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
        vkCmdDraw(s->cb, 3, 1, 0, 0);
        vkCmdEndRendering(s->cb);
        vk_image_barrier(s->cb, R.img[k], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy c = {k ? (VkDeviceSize)R.w * R.h : 0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {pw, ph, 1}};
        vkCmdCopyImageToBuffer(s->cb, R.img[k], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->buf, 1, &c);
    }
    vk_mem_barrier(s->cb, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    vkEndCommandBuffer(s->cb);
    VkSemaphoreSubmitInfo wait = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, NULL, g_vk.tl, wait_value, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0};
    VkCommandBufferSubmitInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, NULL, s->cb, 0};
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, NULL, 0, wait_value ? 1u : 0u, &wait, 1, &cbi, 0, NULL};
    vkp_wait_submitted(wait_value);
    AcquireSRWLockExclusive(&g_vk.qlock); VkResult r = vkQueueSubmit2(g_vk.q, 1, &si, s->fence); ReleaseSRWLockExclusive(&g_vk.qlock);
    if (r != VK_SUCCESS) { VKRED("recorder: submit failed (%d)", r); vk_lost("a recorded picture", r); return; }
    s->shows = shows; R.want += (uint64_t)shows; R.head++;
    drain(0);
}
#endif
