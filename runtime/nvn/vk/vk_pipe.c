// Pipelines for the replay (vk_pipe.h). The NVN → Vulkan rules follow nxnative's Metal replay (nvn_mtl.m pso_desc and its helpers) where Metal and
// Vulkan meet; the enumerant values are the NVN header's and the Vulkan specification's.
#include "vk_pipe.h"
#include "vk_hmap.h"
#include "vk_parts.h"
#include <process.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

void vkpc_note_created(int n);
void vkpairs_stop(void);
const wchar_t *vkpc_path(void);

vkp_dyn g_vkp_dyn;
static vk_hmap g_layouts = {sizeof(VkDescriptorSetLayout) * 6}, g_gfx = {sizeof(vkp_gkey)}, g_cs = {sizeof(void *)}, g_cs_layouts = {sizeof(VkDescriptorSetLayout)};
static struct {
    _Atomic uint64_t graphics, compute, failed, layouts, create_ns, max_ns, prewarmed, prewarm_ns;
} g_st;
static char g_pipe_stats_keys[8][17];
static int g_pipe_stats_count;
static int g_failed_mark;
#define PIPE_FAILED ((void *)&g_failed_mark)
// M6 phase B: the maps are shared by the replay and the prewarm threads (below); pipelines are made outside the lock, the first one put stays
static SRWLOCK g_pl = SRWLOCK_INIT;
typedef struct { VkPipeline pipeline; VkPipelineLayout layout; } gfx_pipeline;   // pipeline changes once, when a linked one is replaced by its optimized build
static __thread int t_prewarm;   // this thread is a prewarm thread: its pipelines count apart and are not listed again
static __thread int t_worker;    // this thread builds what a draw found missing (missing_main, below)
static __thread int t_draw, t_need;   // a draw is asking: nothing may be compiled here. t_need: something would have to be
static void manifest_note_gfx(const vkp_gkey *k);
static void manifest_note_cs(const vks_shader *cs);

// ---------- Translation ----------
VkCompareOp vkp_compare(int f) { return f >= 1 && f <= 8 ? (VkCompareOp)(f - 1) : VK_COMPARE_OP_ALWAYS; }
VkStencilOp vkp_stencil_op(int o) { return o >= 1 && o <= 8 ? (VkStencilOp)(o - 1) : VK_STENCIL_OP_KEEP; }
VkBlendFactor vkp_blend_factor(int f) {
    switch (f) {
    case NVN_BLEND_FUNC_ZERO: return VK_BLEND_FACTOR_ZERO; case NVN_BLEND_FUNC_ONE: return VK_BLEND_FACTOR_ONE;
    case NVN_BLEND_FUNC_SRC_COLOR: return VK_BLEND_FACTOR_SRC_COLOR; case NVN_BLEND_FUNC_ONE_MINUS_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case NVN_BLEND_FUNC_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA; case NVN_BLEND_FUNC_ONE_MINUS_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case NVN_BLEND_FUNC_DST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA; case NVN_BLEND_FUNC_ONE_MINUS_DST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case NVN_BLEND_FUNC_DST_COLOR: return VK_BLEND_FACTOR_DST_COLOR; case NVN_BLEND_FUNC_ONE_MINUS_DST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case NVN_BLEND_FUNC_SRC_ALPHA_SATURATE: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case NVN_BLEND_FUNC_SRC1_COLOR: return VK_BLEND_FACTOR_SRC1_COLOR; case NVN_BLEND_FUNC_ONE_MINUS_SRC1_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
    case NVN_BLEND_FUNC_SRC1_ALPHA: return VK_BLEND_FACTOR_SRC1_ALPHA; case NVN_BLEND_FUNC_ONE_MINUS_SRC1_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    case NVN_BLEND_FUNC_CONSTANT_COLOR: return VK_BLEND_FACTOR_CONSTANT_COLOR; case NVN_BLEND_FUNC_ONE_MINUS_CONSTANT_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case NVN_BLEND_FUNC_CONSTANT_ALPHA: return VK_BLEND_FACTOR_CONSTANT_ALPHA; case NVN_BLEND_FUNC_ONE_MINUS_CONSTANT_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    }
    return VK_BLEND_FACTOR_ONE;   // nvn_mtl.m bfac's default
}
VkBlendOp vkp_blend_op(int e) { return e == 2 ? VK_BLEND_OP_SUBTRACT : e == 3 ? VK_BLEND_OP_REVERSE_SUBTRACT : e == 4 ? VK_BLEND_OP_MIN : e == 5 ? VK_BLEND_OP_MAX : VK_BLEND_OP_ADD; }
int vkp_blend_is_src1(int f) { return f >= NVN_BLEND_FUNC_SRC1_COLOR && f <= NVN_BLEND_FUNC_ONE_MINUS_SRC1_ALPHA; }
int vkp_blend_zero_src1(int f) {
    switch (f) {
    case NVN_BLEND_FUNC_SRC1_COLOR: case NVN_BLEND_FUNC_SRC1_ALPHA: return NVN_BLEND_FUNC_ZERO;
    case NVN_BLEND_FUNC_ONE_MINUS_SRC1_COLOR: case NVN_BLEND_FUNC_ONE_MINUS_SRC1_ALPHA: return NVN_BLEND_FUNC_ONE;
    default: return f;
    }
}
// nvn_mtl.m adv_blend: the Porter-Duff modes with uncorrelated overlap are sums of the source and destination weighted by 1, 0, As, Ad and their
// complements (premultiplied colours); a source that is not premultiplied is multiplied by As first. Other modes keep the state's functions (logged)
blend_st vkp_adv_blend(blend_st b) {
    if (!b.adv) return b;
    enum { Z = NVN_BLEND_FUNC_ZERO, O = NVN_BLEND_FUNC_ONE, SA = NVN_BLEND_FUNC_SRC_ALPHA, ISA = NVN_BLEND_FUNC_ONE_MINUS_SRC_ALPHA, DA = NVN_BLEND_FUNC_DST_ALPHA, IDA = NVN_BLEND_FUNC_ONE_MINUS_DST_ALPHA };
    static const uint8_t pd[][4] = {
        [NVN_BLEND_ADVANCED_MODE_ZERO] = {Z, Z, Z, Z},        [NVN_BLEND_ADVANCED_MODE_SRC] = {O, Z, O, Z},           [NVN_BLEND_ADVANCED_MODE_DST] = {Z, O, Z, O},
        [NVN_BLEND_ADVANCED_MODE_SRC_OVER] = {O, ISA, O, ISA}, [NVN_BLEND_ADVANCED_MODE_DST_OVER] = {IDA, O, IDA, O},
        [NVN_BLEND_ADVANCED_MODE_SRC_IN] = {DA, Z, DA, Z},     [NVN_BLEND_ADVANCED_MODE_DST_IN] = {Z, SA, Z, SA},
        [NVN_BLEND_ADVANCED_MODE_SRC_OUT] = {IDA, Z, IDA, Z},  [NVN_BLEND_ADVANCED_MODE_DST_OUT] = {Z, ISA, Z, ISA},
        [NVN_BLEND_ADVANCED_MODE_SRC_ATOP] = {DA, ISA, Z, O},  [NVN_BLEND_ADVANCED_MODE_DST_ATOP] = {IDA, SA, O, Z},
        [NVN_BLEND_ADVANCED_MODE_XOR] = {IDA, ISA, IDA, ISA},  [NVN_BLEND_ADVANCED_MODE_PLUS] = {O, O, O, O},
        [NVN_BLEND_ADVANCED_MODE_PLUS_CLAMPED] = {O, O, O, O}, [NVN_BLEND_ADVANCED_MODE_PLUS_CLAMPED_ALPHA] = {O, O, O, O},
    };
    const uint8_t *f = b.adv < sizeof pd / sizeof *pd && pd[b.adv][0] ? pd[b.adv] : NULL;
    if (!f || b.adv_ovl || (b.adv_npm && f[0] != O && f[0] != Z)) {
        static uint64_t seen; if (!(seen >> (b.adv & 63) & 1)) { seen |= 1ull << (b.adv & 63);
            VKRED("advanced blend mode %#x (overlap %d, %spremultiplied source) has no fixed-function equivalent: the state's blend functions are used", (unsigned)b.adv, (int)b.adv_ovl, b.adv_npm ? "not " : ""); }
        return b;
    }
    b.src_rgb = b.adv_npm && f[0] == O ? SA : f[0]; b.dst_rgb = f[1]; b.src_a = f[2]; b.dst_a = f[3];
    b.eq_rgb = b.eq_a = NVN_BLEND_EQUATION_ADD;
    return b;
}
VkPrimitiveTopology vkp_topology(int p, int *expand) {
    *expand = VKP_EXPAND_NONE;
    switch (p) {
    case NVN_DRAW_PRIMITIVE_POINTS: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    case NVN_DRAW_PRIMITIVE_LINES: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case NVN_DRAW_PRIMITIVE_LINE_LOOP: *expand = VKP_EXPAND_LINE_LOOP; return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case NVN_DRAW_PRIMITIVE_LINE_STRIP: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case NVN_DRAW_PRIMITIVE_TRIANGLES: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case NVN_DRAW_PRIMITIVE_TRIANGLE_FAN: case NVN_DRAW_PRIMITIVE_POLYGON: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    case NVN_DRAW_PRIMITIVE_QUADS: *expand = VKP_EXPAND_QUADS; return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case NVN_DRAW_PRIMITIVE_QUAD_STRIP: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;   // the same triangles (only flat shading's provoking vertex differs)
    case NVN_DRAW_PRIMITIVE_LINES_ADJACENCY: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY;
    case NVN_DRAW_PRIMITIVE_LINE_STRIP_ADJACENCY: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
    case NVN_DRAW_PRIMITIVE_TRIANGLES_ADJACENCY: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY;
    case NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP_ADJACENCY: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
    case NVN_DRAW_PRIMITIVE_PATCHES: return VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
    }
    *expand = VKP_EXPAND_UNSUPPORTED; return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
}
int vkp_topology_class(VkPrimitiveTopology t) {
    switch (t) {
    case VK_PRIMITIVE_TOPOLOGY_POINT_LIST: return 0;
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST: case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP: case VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY: case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY: return 1;
    case VK_PRIMITIVE_TOPOLOGY_PATCH_LIST: return 3;
    default: return 2;
    }
}
VkCullModeFlags vkp_cull(int f) { return f == NVN_FACE_FRONT ? VK_CULL_MODE_FRONT_BIT : f == NVN_FACE_BACK ? VK_CULL_MODE_BACK_BIT : f == NVN_FACE_FRONT_AND_BACK ? VK_CULL_MODE_FRONT_AND_BACK : VK_CULL_MODE_NONE; }
// nvn_mtl.m's winding rule (draw_): counter-clockwise when the state says CCW, the other way round when the queue's raster origin is lower left. Metal and
// Vulkan both decide facing on the framebuffer after the viewport transform, and the replay's viewport puts the picture where Metal's does (vk_replay.c)
VkFrontFace vkp_front_face(int front, int queue_origin_ll) { return (front == NVN_FRONT_FACE_CCW) != (queue_origin_ll != 0) ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE; }
VkPolygonMode vkp_polygon_mode(int m) { return m == NVN_POLYGON_MODE_POINT ? VK_POLYGON_MODE_POINT : m == NVN_POLYGON_MODE_LINE ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL; }
VkLogicOp vkp_logic_op(int o) { return o >= 0 && o <= 15 ? (VkLogicOp)o : VK_LOGIC_OP_COPY; }   // NVN and Vulkan list the sixteen in the same order

// Vertex formats (nvn_mtl.m vfmt, vfmt_for_ct): NVN 0x01-0x30 are R / RG / RGB / RGBA × {8 unorm, 8 snorm, 8 uint, 8 sint, 16 float, 16 unorm, 16 snorm,
// 16 uint, 16 sint, 32 float, 32 uint, 32 sint}
static const VkFormat VF[4][12] = {
    {VK_FORMAT_R8_UNORM, VK_FORMAT_R8_SNORM, VK_FORMAT_R8_UINT, VK_FORMAT_R8_SINT, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16_UNORM, VK_FORMAT_R16_SNORM, VK_FORMAT_R16_UINT, VK_FORMAT_R16_SINT, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32_UINT, VK_FORMAT_R32_SINT},
    {VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8_SNORM, VK_FORMAT_R8G8_UINT, VK_FORMAT_R8G8_SINT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16_SNORM, VK_FORMAT_R16G16_UINT, VK_FORMAT_R16G16_SINT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32_SINT},
    {VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8_SNORM, VK_FORMAT_R8G8B8_UINT, VK_FORMAT_R8G8B8_SINT, VK_FORMAT_R16G16B16_SFLOAT, VK_FORMAT_R16G16B16_UNORM, VK_FORMAT_R16G16B16_SNORM, VK_FORMAT_R16G16B16_UINT, VK_FORMAT_R16G16B16_SINT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32_SINT},
    {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SNORM, VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_R8G8B8A8_SINT, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_SNORM, VK_FORMAT_R16G16B16A16_UINT, VK_FORMAT_R16G16B16A16_SINT, VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_R32G32B32A32_SINT},
};
static const uint8_t VB[12] = {1, 1, 1, 1, 2, 2, 2, 2, 2, 4, 4, 4};
uint32_t vkp_vertex_format_size(int f) {
    if (f >= 0x01 && f <= 0x30) return VB[(f - 1) % 12] * ((f - 1) / 12 + 1);
    if (f == 0x3D || f == 0x3E || f == 0x3F || f == 0x69 || f == 0x6A || f == 0x9A) return 4;
    if (f >= 0x51 && f <= 0x68) { int i = (f - 0x51) >> 1; return (uint32_t)((i / 3 + 1) * (1 << (i % 3))); }
    return 0;
}
VkFormat vkp_vertex_format(int f, int ct, int *exact) {
    *exact = 1;
    int n = 0, k = -1;   // components - 1, kind within the 12 (0-11)
    if (f >= 0x01 && f <= 0x30) { n = (f - 1) / 12; k = (f - 1) % 12; }
    else if (f >= 0x51 && f <= 0x68) {   // integers the fetch converts to float without normalizing: Vulkan's scaled formats (8 / 16 bit); 32 bit has none
        int i = (f - 0x51) >> 1, sgn = (f - 0x51) & 1, bits = 8 << (i % 3); n = i / 3;
        static const VkFormat S8[2][4] = {{VK_FORMAT_R8_USCALED, VK_FORMAT_R8G8_USCALED, VK_FORMAT_R8G8B8_USCALED, VK_FORMAT_R8G8B8A8_USCALED}, {VK_FORMAT_R8_SSCALED, VK_FORMAT_R8G8_SSCALED, VK_FORMAT_R8G8B8_SSCALED, VK_FORMAT_R8G8B8A8_SSCALED}};
        static const VkFormat S16[2][4] = {{VK_FORMAT_R16_USCALED, VK_FORMAT_R16G16_USCALED, VK_FORMAT_R16G16B16_USCALED, VK_FORMAT_R16G16B16A16_USCALED}, {VK_FORMAT_R16_SSCALED, VK_FORMAT_R16G16_SSCALED, VK_FORMAT_R16G16B16_SSCALED, VK_FORMAT_R16G16B16A16_SSCALED}};
        if (ct != VKS_CT_FLOAT) *exact = 0;
        if (bits == 8) return S8[sgn][n];
        if (bits == 16) return S16[sgn][n];
        *exact = 0; return VF[n][sgn ? 11 : 10];   // 32-bit: the integers themselves (no conversion to float)
    } else {
        switch (f) {
        case 0x3D: if (ct != VKS_CT_FLOAT) *exact = 0; return ct == VKS_CT_FLOAT ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : VK_FORMAT_A2B10G10R10_UINT_PACK32;
        case 0x3E: if (ct == VKS_CT_FLOAT) *exact = 0; return VK_FORMAT_A2B10G10R10_UINT_PACK32;
        case 0x69: if (ct != VKS_CT_FLOAT) *exact = 0; return ct == VKS_CT_FLOAT ? VK_FORMAT_A2B10G10R10_SNORM_PACK32 : VK_FORMAT_A2B10G10R10_SINT_PACK32;
        case 0x6A: if (ct == VKS_CT_FLOAT) *exact = 0; return VK_FORMAT_A2B10G10R10_SINT_PACK32;
        case 0x3F: if (ct != VKS_CT_FLOAT) { *exact = 0; return VK_FORMAT_R32_UINT; } return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        case 0x9A: if (ct != VKS_CT_FLOAT) { *exact = 0; return VK_FORMAT_R8G8B8A8_UINT; } return VK_FORMAT_B8G8R8A8_UNORM;
        }
        return VK_FORMAT_UNDEFINED;
    }
    int is_int = k == 2 || k == 3 || k == 7 || k == 8 || k == 10 || k == 11, is_signed = k == 3 || k == 8 || k == 11;
    if (ct == VKS_CT_FLOAT) {
        if (!is_int) return VF[n][k];
        if (k >= 10) return VF[n][9];   // 32-bit integers into a float input: the same bits as floats
        *exact = 0; return VF[n][k];    // 8 / 16-bit integers into a float input: Maxwell hands over the integer's bits; Vulkan cannot (logged by the caller)
    }
    // an integer input: the format of the same layout with the input's signedness
    int want_signed = ct == VKS_CT_INT;
    if (is_int) {
        if (is_signed == want_signed) return VF[n][k];
        if (k <= 3) { *exact = 0; return VF[n][want_signed ? 3 : 2]; }   // 8 / 16-bit of the other sign: widened the other way
        if (k <= 8) { *exact = 0; return VF[n][want_signed ? 8 : 7]; }
        return VF[n][want_signed ? 11 : 10];                             // 32-bit: the same bits either way
    }
    if (k == 9) return VF[n][want_signed ? 11 : 10];   // 32-bit float into an integer input: the float's bits (exact)
    // normalized or half into an integer input: Maxwell gives the converted float's bits, Vulkan cannot; the raw bytes as integers (nvn_mtl.m's fallback)
    *exact = 0;
    int bits16 = k >= 4;
    return VF[n][bits16 ? (want_signed ? 8 : 7) : (want_signed ? 3 : 2)];
}

VkFormat vkp_vertex_format_natural(int f, int *ct) {
    int exact;
    *ct = VKS_CT_FLOAT;
    if (f >= 0x01 && f <= 0x30) { int k = (f - 1) % 12; *ct = k == 2 || k == 7 || k == 10 ? VKS_CT_UINT : k == 3 || k == 8 || k == 11 ? VKS_CT_INT : VKS_CT_FLOAT; return vkp_vertex_format(f, *ct, &exact); }
    if (f == 0x3E) { *ct = VKS_CT_UINT; return VK_FORMAT_A2B10G10R10_UINT_PACK32; }
    if (f == 0x6A) { *ct = VKS_CT_INT; return VK_FORMAT_A2B10G10R10_SINT_PACK32; }
    return vkp_vertex_format(f, VKS_CT_FLOAT, &exact);   // float formats, the scaled ones, packed float / normalized
}

// ---------- Layouts ----------
VkPipelineLayout vkp_layout(const vks_shader *const sh[5]) {
    VkDescriptorSetLayout s[6];   // the sets, then whether the fragment stage takes the alpha test's push constants (M6 phase B)
    for (int i = 0; i < 5; i++) s[i] = vksh_empty_dsl();
    int nset = 1;
    for (int i = 0; i < 5; i++) if (sh[i]) { int set = vksh_set_of(sh[i]->stage); s[set] = sh[i]->dsl; if (set + 1 > nset) nset = set + 1; }
    int pc = sh[1] && sh[1]->alpha; s[5] = (VkDescriptorSetLayout)(uintptr_t)pc;
    AcquireSRWLockExclusive(&g_pl);
    VkPipelineLayout l = (VkPipelineLayout)vk_hm_get(&g_layouts, s);
    if (l) { ReleaseSRWLockExclusive(&g_pl); return l; }
    VkPushConstantRange pr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, VKP_ALPHA_PC_SIZE};
    VkPipelineLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, (uint32_t)nset, s, pc ? 1u : 0u, pc ? &pr : NULL};
    if (vkCreatePipelineLayout(g_vk.dev, &ci, NULL, &l) != VK_SUCCESS) l = VK_NULL_HANDLE;
    else { vk_hm_put(&g_layouts, s, (void *)l); g_st.layouts++; }
    ReleaseSRWLockExclusive(&g_pl);
    return l;
}
VkPipelineLayout vkp_layout_cs(const vks_shader *cs) {
    AcquireSRWLockExclusive(&g_pl);
    VkPipelineLayout l = (VkPipelineLayout)vk_hm_get(&g_cs_layouts, &cs->dsl);
    if (!l) {
        VkPipelineLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &cs->dsl, 0, NULL};
        if (vkCreatePipelineLayout(g_vk.dev, &ci, NULL, &l) != VK_SUCCESS) l = VK_NULL_HANDLE;
        else { vk_hm_put(&g_cs_layouts, &cs->dsl, (void *)l); g_st.layouts++; }
    }
    ReleaseSRWLockExclusive(&g_pl);
    return l;
}

// ---------- Graphics pipelines ----------
static void note_time(uint64_t t0) {
    uint64_t d = now_ns() - t0;
    if (t_prewarm) { g_st.prewarm_ns += d; return; }   // made ahead of its use: no stall where it is drawn
    if (t_worker) return;   // a draw that waits for it counts its wait
    atomic_fetch_add(&g_st.create_ns, d);
    uint64_t prior = atomic_load(&g_st.max_ns);
    while (d > prior && !atomic_compare_exchange_weak(&g_st.max_ns, &prior, d)) {}
}
// The first of two threads that made the same pipeline keeps it in the map; the other's is destroyed. Returns the one in the map
static VkPipeline put_first(vk_hmap *m, const void *k, VkPipeline p) {
    AcquireSRWLockExclusive(&g_pl);
    void *there = vk_hm_get(m, k);
    if (there && there != PIPE_FAILED) { ReleaseSRWLockExclusive(&g_pl); if (p) vkDestroyPipeline(g_vk.dev, p, NULL); return (VkPipeline)there; }
    vk_hm_put(m, k, p ? (void *)p : PIPE_FAILED);
    ReleaseSRWLockExclusive(&g_pl);
    return p;
}

// A whole pipeline and a linked pipeline may use different layouts for the same key.
// Publish them together, and return the winning layout even if this thread made a different pipeline.
static VkPipeline put_graphics(const vkp_gkey *key, VkPipeline pipeline, VkPipelineLayout *layout) {
    AcquireSRWLockExclusive(&g_pl);
    void *hit = vk_hm_get(&g_gfx, key);
    if (hit && hit != PIPE_FAILED) {
        const gfx_pipeline *entry = hit;
        VkPipeline winner = entry->pipeline;
        *layout = entry->layout;
        ReleaseSRWLockExclusive(&g_pl);
        if (pipeline) vkDestroyPipeline(g_vk.dev, pipeline, NULL);
        return winner;
    }
    if (!pipeline) {
        vk_hm_put(&g_gfx, key, PIPE_FAILED);
        ReleaseSRWLockExclusive(&g_pl);
        *layout = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
    }
    gfx_pipeline *entry = malloc(sizeof *entry);
    if (!entry) {
        ReleaseSRWLockExclusive(&g_pl);
        vkDestroyPipeline(g_vk.dev, pipeline, NULL);
        *layout = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
    }
    *entry = (gfx_pipeline){pipeline, *layout};
    vk_hm_put(&g_gfx, key, entry);
    ReleaseSRWLockExclusive(&g_pl);
    return pipeline;
}
// ---------- A key as Vulkan's create info, shared by whole pipelines, their parts and the optimized rebuilds ----------
typedef struct {
    VkPipelineShaderStageCreateInfo st[5]; const vks_shader *sh[5]; uint32_t ns;   // the modules are filled in by code_hold, when something is made
    VkVertexInputAttributeDescription va[16]; VkVertexInputBindingDescription vb[17]; VkVertexInputBindingDivisorDescriptionKHR vd[17];
    VkPipelineVertexInputDivisorStateCreateInfoKHR vds;
    VkPipelineVertexInputStateCreateInfo vi;
    VkPipelineInputAssemblyStateCreateInfo ia;
    VkPipelineTessellationStateCreateInfo ts;
    VkPipelineViewportDepthClipControlCreateInfoEXT dcc;
    VkPipelineViewportStateCreateInfo vp;
    VkPipelineRasterizationStateCreateInfo rs;
    VkPipelineMultisampleStateCreateInfo ms;
    VkPipelineDepthStencilStateCreateInfo ds;
    VkPipelineColorBlendAttachmentState cba[8];
    VkPipelineColorBlendStateCreateInfo cb;
    VkDynamicState dyn[64];
    VkPipelineDynamicStateCreateInfo dy;
    VkFormat cf[8];
    VkPipelineRenderingCreateInfo ri;
    VkGraphicsPipelineCreateInfo ci;
    const vks_shader *vs;   // the vertex shader as built, with the outputs its fragment partners need
    int mesh;
} gfx_desc;
static int code_hold(VkPipelineShaderStageCreateInfo *st, const vks_shader *const *sh, uint32_t n) {   // 0 when a module is missing
    int ok = 1;
    for (uint32_t i = 0; i < n; i++) { vksh_hold(sh[i]); ok &= (st[i].module = sh[i]->mod) != VK_NULL_HANDLE; }
    return ok;
}
static void code_drop(const vks_shader *const *sh, uint32_t n) { for (uint32_t i = 0; i < n; i++) vksh_drop(sh[i]); }
// colour: list the blend states as dynamic. A whole pipeline does so when it has colour targets; a shader part always, since it cannot know
static void gfx_describe(const vkp_gkey *k, gfx_desc *d, int colour) {
    memset(d, 0, sizeof *d);
    d->mesh = k->sh[4] && k->sh[4]->mesh;   // no vertex input, input assembly or tessellation: those states may not be given
    // Live draws, manifest prewarm and the pair list all come through here with the original shaders.
    d->vs = k->sh[0];
    if (!k->sh[2] && !k->sh[3] && !k->sh[4]) d->vs = vksh_varying_variant(d->vs, k->sh[1]);
    for (int i = 0; i < 5; i++) if (k->sh[i]) {
        const vks_shader *s = i == 0 ? d->vs : k->sh[i];
        d->sh[d->ns] = s;
        d->st[d->ns++] = (VkPipelineShaderStageCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, vksh_stage_bit(s), VK_NULL_HANDLE, "main", NULL};
    }
    uint32_t nvd = 0;
    for (int i = 0; i < k->nattr; i++) d->va[i] = (VkVertexInputAttributeDescription){k->attr[i].loc, k->attr[i].bind, (VkFormat)k->attr[i].fmt, k->attr[i].off};
    for (int i = 0; i < k->nbind; i++) {
        d->vb[i] = (VkVertexInputBindingDescription){i, k->bind[i].stride, (VkVertexInputRate)k->bind[i].rate};
        if (k->bind[i].rate && k->bind[i].divisor != 1) d->vd[nvd++] = (VkVertexInputBindingDivisorDescriptionKHR){i, k->bind[i].divisor};
    }
    d->vds = (VkPipelineVertexInputDivisorStateCreateInfoKHR){VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_KHR, NULL, nvd, d->vd};
    d->vi = (VkPipelineVertexInputStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nvd ? &d->vds : NULL, 0, k->nbind, d->vb, k->nattr, d->va};
    static const VkPrimitiveTopology rep[4] = {VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST};
    d->ia = (VkPipelineInputAssemblyStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, rep[k->topo_class == VKP_TOPO_ANY ? 2 : k->topo_class & 3], VK_FALSE};
    d->ts = (VkPipelineTessellationStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO, NULL, 0, k->patch_points ? k->patch_points : 3};
    d->dcc = (VkPipelineViewportDepthClipControlCreateInfoEXT){VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT, NULL, VK_TRUE};
    d->vp = (VkPipelineViewportStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, k->depth_m1 && g_vk.has.depth_clip_control ? &d->dcc : NULL, 0, 0, NULL, 0, NULL};
    d->rs = (VkPipelineRasterizationStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, NULL, 0, k->depth_clamp, VK_FALSE, vkp_polygon_mode(k->poly ? k->poly : NVN_POLYGON_MODE_FILL),
                                                     VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, VK_FALSE, 0, 0, 0, 1.0f};
    d->ms = (VkPipelineMultisampleStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, (VkSampleCountFlagBits)(k->samples ? k->samples : 1), VK_FALSE, 0, NULL, k->a2c, VK_FALSE};
    d->ds = (VkPipelineDepthStencilStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    for (int i = 0; i < k->ncolor; i++) {
        const vkp_att *a = &k->att[i];
        d->cba[i] = (VkPipelineColorBlendAttachmentState){a->blend, (VkBlendFactor)a->src, (VkBlendFactor)a->dst, (VkBlendOp)a->op, (VkBlendFactor)a->srca, (VkBlendFactor)a->dsta, (VkBlendOp)a->opa, a->wmask};
    }
    d->cb = (VkPipelineColorBlendStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, k->logic_en, (VkLogicOp)k->logic_op, k->ncolor, d->cba, {0, 0, 0, 0}};
    static const VkDynamicState always[] = {
        VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT, VK_DYNAMIC_STATE_LINE_WIDTH, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
        VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
        VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
        VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP, VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE,
        VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE, VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE};
    VkDynamicState *dyn = d->dyn; uint32_t nd = 0;
    for (unsigned i = 0; i < sizeof always / sizeof *always; i++) if (!d->mesh || (always[i] != VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY && always[i] != VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE)) dyn[nd++] = always[i];
    if (g_vkp_dyn.vertex_input && !d->mesh) dyn[nd++] = VK_DYNAMIC_STATE_VERTEX_INPUT_EXT;
    if (g_vkp_dyn.blend_enable && colour) dyn[nd++] = VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT;
    if (g_vkp_dyn.blend_eq && colour) dyn[nd++] = VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT;
    if (g_vkp_dyn.write_mask && colour) dyn[nd++] = VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT;
    if (g_vkp_dyn.logic_op_enable) dyn[nd++] = VK_DYNAMIC_STATE_LOGIC_OP_ENABLE_EXT;
    if (g_vkp_dyn.logic_op) dyn[nd++] = VK_DYNAMIC_STATE_LOGIC_OP_EXT;
    if (g_vkp_dyn.a2c) dyn[nd++] = VK_DYNAMIC_STATE_ALPHA_TO_COVERAGE_ENABLE_EXT;
    if (g_vkp_dyn.polygon_mode) dyn[nd++] = VK_DYNAMIC_STATE_POLYGON_MODE_EXT;
    if (g_vkp_dyn.depth_clamp) dyn[nd++] = VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT;
    if (g_vkp_dyn.patch_points && k->sh[3] && !d->mesh) dyn[nd++] = VK_DYNAMIC_STATE_PATCH_CONTROL_POINTS_EXT;
    d->dy = (VkPipelineDynamicStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, nd, dyn};
    for (int i = 0; i < k->ncolor; i++) d->cf[i] = (VkFormat)k->cfmt[i];
    d->ri = (VkPipelineRenderingCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, k->ncolor, d->cf,
                                            k->has_depth ? (VkFormat)k->dfmt : VK_FORMAT_UNDEFINED, k->has_stencil ? (VkFormat)k->dfmt : VK_FORMAT_UNDEFINED};
    d->ci = (VkGraphicsPipelineCreateInfo){VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &d->ri, 0, d->ns, d->st, g_vkp_dyn.vertex_input || d->mesh ? NULL : &d->vi, d->mesh ? NULL : &d->ia,
                                           k->sh[3] && !d->mesh ? &d->ts : NULL, &d->vp, &d->rs, &d->ms, &d->ds, &d->cb, &d->dy, VK_NULL_HANDLE, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, -1};
}

// ---------- Graphics pipeline libraries (NXRT_VK_GPL=1, VK_EXT_graphics_pipeline_library) ----------
// After mkw-recomp's runtime/gfx/vk/pipe/vk_pipe_gpl.c (docs/MKW_RECOMP_STUDY.md). A pipeline is four parts: vertex input, pre-rasterization
// shaders, fragment shader, fragment output. The two with shaders are slow to build, so their keys hold only what can be known without a draw:
// the shader, and state this device cannot set dynamically. That lets vk_pairs.c build them ahead from the game's own list of programs, and a
// draw then only links. No attachment format and nothing about the other stage may enter those two keys.
// Every layout has the same number of sets and the same push constants, so a part's layout depends on its own shaders alone. The linked pipeline
// keeps its own layout: the replay binds its sets with it. Any part that cannot be made sends the pipeline down the whole-pipeline path.
// A linked pipeline is not optimized across its parts, so a low-priority thread builds the whole one and puts it in its place.
static vk_hmap g_gpl_parts = {32}, g_gpl_ilay = {sizeof(VkDescriptorSetLayout) * 5};
static struct { _Atomic uint64_t linked, failed, parts, part_ns, ahead, ready, missing, missing_ns, waits, optimized; } g_gst;
static int g_gpl_on, g_gpl_nset;
static __thread int t_ahead;   // this thread builds parts ahead of any draw: it does not wait for a part another thread is building
static int g_building_mark;
#define PIPE_BUILDING ((void *)&g_building_mark)
static CONDITION_VARIABLE g_part_done = CONDITION_VARIABLE_INIT;   // with g_pl: a part left the building state
enum { PART_INPUT = 1, PART_PRE, PART_FRAGMENT, PART_OUTPUT };
// A layout with independent sets: the given sets, VK_NULL_HANDLE where a part does not use one
static VkPipelineLayout gpl_layout(const VkDescriptorSetLayout sets[5]) {
    AcquireSRWLockExclusive(&g_pl);
    VkPipelineLayout l = (VkPipelineLayout)vk_hm_get(&g_gpl_ilay, sets);
    if (!l) {
        VkPushConstantRange pr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, VKP_ALPHA_PC_SIZE};   // the alpha test's, in every layout
        VkPipelineLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, VK_PIPELINE_LAYOUT_CREATE_INDEPENDENT_SETS_BIT_EXT, (uint32_t)g_gpl_nset, sets, 1, &pr};
        if (vkCreatePipelineLayout(g_vk.dev, &ci, NULL, &l) != VK_SUCCESS) l = VK_NULL_HANDLE; else { vk_hm_put(&g_gpl_ilay, sets, (void *)l); g_st.layouts++; }
    }
    ReleaseSRWLockExclusive(&g_pl);
    return l;
}
// The layouts of a key: whole (every stage's set), and what each shader part uses. 0 when a stage's set is outside this device's limit
static int gpl_layouts(const vkp_gkey *k, VkPipelineLayout *whole, VkPipelineLayout *pre, VkPipelineLayout *frag) {
    VkDescriptorSetLayout all[5], p[5], f[5];
    for (int i = 0; i < 5; i++) { all[i] = i < g_gpl_nset ? vksh_empty_dsl() : VK_NULL_HANDLE; p[i] = f[i] = VK_NULL_HANDLE; }
    for (int i = 0; i < 5; i++) if (k->sh[i]) {
        int set = vksh_set_of(k->sh[i]->stage); if (set >= g_gpl_nset) return 0;
        all[set] = k->sh[i]->dsl; if (i == 1) f[set] = k->sh[i]->dsl; else p[set] = k->sh[i]->dsl;
    }
    if (whole && !(*whole = gpl_layout(all))) return 0;
    return (!pre || (*pre = gpl_layout(p))) && (!frag || (*frag = gpl_layout(f)));
}
static void dig(uint8_t out[32], uint32_t tag, const void *a, size_t na) {   // the part's key: tag + FNV-1a over its inputs, twice with different seeds
    uint64_t h1 = 1469598103934665603ull ^ tag, h2 = 0x9E3779B97F4A7C15ull ^ tag; const uint8_t *p = a;
    for (size_t i = 0; i < na; i++) { h1 = (h1 ^ p[i]) * 1099511628211ull; h2 = (h2 ^ p[i]) * 0x100000001B3ull + 0x632BE59BD9B4E019ull; }
    memset(out, 0, 32); memcpy(out, &tag, 4); memcpy(out + 8, &h1, 8); memcpy(out + 16, &h2, 8); memcpy(out + 24, &na, 8);
}
static void note_missing_part(int part, const vkp_gkey *k, const gfx_desc *d, uint64_t ns) {   // what was not built ahead
    g_gst.missing++; g_gst.missing_ns += ns;
    static _Atomic int n; if (n++ >= 400) return;
    const vks_shader *s = part == PART_PRE ? d->vs : k->sh[1];
    VKLOG("shader part not prepared, compiled when it was drawn: %s %s, %.1f ms (vertex input %#x, fragment flags %u, fetch types %llx, added outputs %#x, depth mode %u, samples %u)",
          part == PART_PRE ? "vertex" : "fragment", s ? s->key : "-", ns / 1e6, s ? s->vin_mask : 0, s ? s->fs_flags : 0, s ? (unsigned long long)s->fetch_types : 0ull,
          d->vs && d->vs->base ? d->vs->varying_locs & ~d->vs->base->varying_locs : 0, k->depth_m1, k->samples);
}
// NXRT_VK_MISSING_TEST=<shader key>,...  every:<n>  delay:<ms>  (tests): the shader parts of these shaders, or of one shader in n, count as not
// prepared and are built only when a draw asks, without a cache, each taking <ms> longer
static struct { int on, every, delay, n; char key[32][17]; } g_mt;
static void missing_test_read(void) {
    const char *e = getenv("NXRT_VK_MISSING_TEST");
    for (; e && *e; e += strcspn(e, ","), e += *e == ',') {
        if (!strncmp(e, "every:", 6)) g_mt.every = atoi(e + 6);
        else if (!strncmp(e, "delay:", 6)) g_mt.delay = atoi(e + 6);
        else if (strcspn(e, ",") == 16 && g_mt.n < 32) { memcpy(g_mt.key[g_mt.n], e, 16); g_mt.key[g_mt.n++][16] = 0; }
    }
    g_mt.on = g_mt.every > 0 || g_mt.n;
    if (g_mt.on) VKLOG("missing pipeline test: %d shaders named, one in %d of the rest, %d ms added to each build", g_mt.n, g_mt.every, g_mt.delay);
}
static int missing_test(int part, const vks_shader *const *sh, uint32_t n) {
    if (!g_mt.on || (part != PART_PRE && part != PART_FRAGMENT) || !n) return 0;
    for (int i = 0; i < g_mt.n; i++) if (!strcmp(g_mt.key[i], sh[0]->key)) return 1;
    return g_mt.every > 0 && vk_hm_hash(sh[0]->key, 16) % (unsigned)g_mt.every == 0;
}
// The part's name in setup's files. Its key above has addresses in it, so this one goes by the shaders' own keys and the edits that made a variant.
// state: the rest of what the key holds. Two parts under one name would only cost the second a compile: the driver checks what a cache holds
static vkparts_name part_name(int part, const vks_shader *const *sh, uint32_t n, uint32_t state) {
    vkparts_name r = {0x9E3779B97F4A7C15ull ^ (uint64_t)part << 32 ^ state, 0xD6E8FEB86659FD93ull + n};
    for (uint32_t i = 0; i < n; i++) {
        const vks_shader *s = sh[i];
        struct { char key[24]; uint64_t fetch; uint32_t vin, varying, flags, stage; uint8_t ct[32]; } in; memset(&in, 0, sizeof in);
        memcpy(in.key, s->key, sizeof s->key); in.fetch = s->fetch_types; in.vin = s->vin_mask; in.flags = s->fs_flags; in.stage = (uint32_t)s->stage;
        for (int l = 0; l < 32; l++) if (s->vin_mask >> l & 1) in.ct[l] = s->vin_ct[l];
        // Read from the code when first needed, so it counts only where it is the edit (vk_shader.c code_make)
        const vks_shader *b = s->base; if (b && s->fetch_types == b->fetch_types && s->vin_mask == b->vin_mask && s->fs_flags == b->fs_flags) in.varying = s->varying_locs;
        uint64_t h = vk_hm_hash(&in, sizeof in);
        r.lo = (r.lo ^ h) * 0x9FB21C651E98DF25ull; r.lo ^= r.lo >> 32; in.stage += 0x10000; r.hi = (r.hi ^ vk_hm_hash(&in, sizeof in)) * 0xD6E8FEB86659FD93ull; r.hi ^= r.hi >> 29;
    }
    return r;
}
enum { READ_WAIT_MS = 4 };   // a draw's wait for a part another thread has begun: enough to read a prepared one, not to compile
// One part, made once for its key (a 32-byte digest of everything it depends on). A draw takes what is made or can be read from a cache, else says so
// in t_need; other threads compile it, and wait for one another
static VkPipeline gpl_part(int part, const uint8_t key[32], uint32_t state, VkGraphicsPipelineCreateInfo *ci, const vks_shader *const *sh, const vkp_gkey *k, const gfx_desc *d) {
    static const VkGraphicsPipelineLibraryFlagsEXT what[] = {0,
        VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT, VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT,
        VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT, VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT};
    AcquireSRWLockShared(&g_pl); void *hit = vk_hm_get(&g_gpl_parts, key); ReleaseSRWLockShared(&g_pl);
    int shader = part == PART_PRE || part == PART_FRAGMENT, removed = !hit && missing_test(part, sh, ci->stageCount);
    if (removed && (t_ahead || t_draw)) { t_need = 1; return VK_NULL_HANDLE; }
    if (!hit || hit == PIPE_BUILDING) {
        AcquireSRWLockExclusive(&g_pl);
        hit = vk_hm_get(&g_gpl_parts, key);
        if (hit == PIPE_BUILDING && t_ahead) { ReleaseSRWLockExclusive(&g_pl); return VK_NULL_HANDLE; }
        if (hit == PIPE_BUILDING) g_gst.waits++;
        uint64_t until = t_draw ? now_ns() + READ_WAIT_MS * 1000000ull : 0;
        while (hit == PIPE_BUILDING && (!t_draw || now_ns() < until)) { SleepConditionVariableSRW(&g_part_done, &g_pl, t_draw ? 1 : INFINITE, 0); hit = vk_hm_get(&g_gpl_parts, key); }
        if (hit == PIPE_BUILDING) { ReleaseSRWLockExclusive(&g_pl); t_need = 1; return VK_NULL_HANDLE; }
        if (!hit) vk_hm_put(&g_gpl_parts, key, PIPE_BUILDING);
        ReleaseSRWLockExclusive(&g_pl);
    }
    if (hit == PIPE_FAILED) return VK_NULL_HANDLE;
    if (hit) return (VkPipeline)hit;
    vkparts_name name = {0}; if (shader && g_vk.parts) name = part_name(part, sh, ci->stageCount, state);
    if (shader && g_vk.parts == 2 && vkparts_has(name)) {   // setup, continued: this one is stored
        AcquireSRWLockExclusive(&g_pl); vk_hm_put(&g_gpl_parts, key, PIPE_FAILED); ReleaseSRWLockExclusive(&g_pl);
        WakeAllConditionVariable(&g_part_done);
        return VK_NULL_HANDLE;
    }
    uint64_t t0 = now_ns();
    VkGraphicsPipelineLibraryCreateInfoEXT li = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT, (void *)ci->pNext, what[part]};
    ci->pNext = &li; ci->flags |= VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
    VkPipeline p = VK_NULL_HANDLE;
    // First from the parts setup prepared, without compiling: those are only read. What they lack goes to the cache play writes.
    // A draw does not wait for their file: another thread reads it
    VkResult r = code_hold((VkPipelineShaderStageCreateInfo *)ci->pStages, sh, ci->stageCount) ? VK_PIPELINE_COMPILE_REQUIRED : VK_ERROR_INITIALIZATION_FAILED;
    if (!removed && r == VK_PIPELINE_COMPILE_REQUIRED) {
        ci->flags |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
        if (g_vk.parts == 1) {
            uint32_t group; VkPipelineCache from = shader ? vkparts_get(name, !t_draw, &group) : g_vk.pcache;
            if (from) r = vkCreateGraphicsPipelines(g_vk.dev, from, 1, ci, NULL, &p);
            if (shader && from) vkparts_release(group);
        }
        if (r == VK_PIPELINE_COMPILE_REQUIRED && t_draw && shader && g_vk.f13.pipelineCreationCacheControl) r = vkCreateGraphicsPipelines(g_vk.dev, g_vk.pcache, 1, ci, NULL, &p);
        ci->flags &= ~VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
    }
    int ready = r == VK_SUCCESS; if (ready) g_gst.ready++;
    if (r == VK_PIPELINE_COMPILE_REQUIRED && t_draw && shader) {   // to be compiled: not by this thread
        code_drop(sh, ci->stageCount);
        AcquireSRWLockExclusive(&g_pl); vk_hm_del(&g_gpl_parts, key); ReleaseSRWLockExclusive(&g_pl);
        WakeAllConditionVariable(&g_part_done);
        t_need = 1; return VK_NULL_HANDLE;
    }
    if (removed && g_mt.delay) Sleep((DWORD)g_mt.delay);
    if (r == VK_PIPELINE_COMPILE_REQUIRED) {
        int keep = shader && g_vk.parts == 2;
        r = vkCreateGraphicsPipelines(g_vk.dev, removed ? VK_NULL_HANDLE : keep ? vkparts_cache() : g_vk.pcache, 1, ci, NULL, &p);
        if (keep && r == VK_SUCCESS) vkparts_add(name);
    }
    code_drop(sh, ci->stageCount);
    uint64_t ns = now_ns() - t0;
    if (r != VK_SUCCESS) { static _Atomic int n; if (n++ < 8) VKRED("pipeline part %d could not be made (%d): whole pipelines for it", part, r); p = VK_NULL_HANDLE; }
    AcquireSRWLockExclusive(&g_pl);
    vk_hm_put(&g_gpl_parts, key, p ? (void *)p : PIPE_FAILED);
    ReleaseSRWLockExclusive(&g_pl);
    WakeAllConditionVariable(&g_part_done);
    g_gst.parts++; g_gst.part_ns += ns;
    if (t_prewarm) g_gst.ahead++; else if (!ready && shader) note_missing_part(part, k, d, ns);
    if (p && !ready) vkpc_note_created(1);
    return p;
}
// No attachment format belongs to these two: Vulkan ignores them here, but a driver's cache key might not. The struct is a local one because the
// validation layer writes into it (a shared constant crashed there)
static VkPipeline gpl_pre(const vkp_gkey *k, const gfx_desc *d, VkPipelineLayout layout) {   // every stage but the fragment shader, viewport, rasterization, tessellation
    VkPipelineRenderingCreateInfo none = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    VkPipelineShaderStageCreateInfo st[5]; const vks_shader *sh[5]; uint32_t ns = 0; uint8_t key[32];
    for (uint32_t i = 0; i < d->ns; i++) if (d->st[i].stage != VK_SHADER_STAGE_FRAGMENT_BIT) { sh[ns] = d->sh[i]; st[ns++] = d->st[i]; }
    struct { const void *sh[4]; uint8_t m1, clamp, poly, patch; } in; memset(&in, 0, sizeof in);
    in.sh[0] = d->vs; in.sh[1] = k->sh[2]; in.sh[2] = k->sh[3]; in.sh[3] = k->sh[4];
    in.m1 = k->depth_m1; in.clamp = k->depth_clamp; in.poly = k->poly; in.patch = k->patch_points;
    dig(key, PART_PRE, &in, sizeof in);
    VkGraphicsPipelineCreateInfo c = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &none, 0, ns, st, NULL, NULL, d->ci.pTessellationState, &d->vp, &d->rs, NULL, NULL, NULL, &d->dy, layout, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, -1};
    return gpl_part(PART_PRE, key, in.m1 | in.clamp << 8 | in.poly << 16 | (uint32_t)in.patch << 24, &c, sh, k, d);
}
static VkPipeline gpl_fragment(const vkp_gkey *k, const gfx_desc *d, VkPipelineLayout layout) {   // its stage, depth / stencil, multisampling
    VkPipelineRenderingCreateInfo none = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    VkPipelineShaderStageCreateInfo st[1]; const vks_shader *sh[1]; uint32_t ns = 0; uint8_t key[32];
    for (uint32_t i = 0; i < d->ns; i++) if (d->st[i].stage == VK_SHADER_STAGE_FRAGMENT_BIT) { sh[0] = d->sh[i]; st[0] = d->st[i]; ns = 1; }
    struct { const void *fs; uint8_t samples, a2c; } in; memset(&in, 0, sizeof in);
    in.fs = k->sh[1]; in.samples = k->samples; in.a2c = k->a2c;
    dig(key, PART_FRAGMENT, &in, sizeof in);
    VkGraphicsPipelineCreateInfo c = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &none, 0, ns, ns ? st : NULL, NULL, NULL, NULL, NULL, NULL, &d->ms, &d->ds, NULL, &d->dy, layout, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, -1};
    return gpl_part(PART_FRAGMENT, key, in.samples | in.a2c << 8, &c, sh, k, d);
}
// The four parts of a key and their link. d comes from gfx_describe with the key's own colour targets
static VkPipeline gpl_link(const vkp_gkey *k, const gfx_desc *d, VkPipelineLayout *layout) {
    VkPipelineLayout whole, lpre, lfrag; VkPipeline libs[4]; uint32_t nl = 0; uint8_t key[32];
    if (!gpl_layouts(k, &whole, &lpre, &lfrag)) return VK_NULL_HANDLE;
    gfx_desc shaders; gfx_describe(k, &shaders, 1);   // the shader parts list every dynamic state, as the ones built ahead do
    if (!(libs[nl++] = gpl_pre(k, &shaders, lpre)) || !(libs[nl++] = gpl_fragment(k, &shaders, lfrag))) return VK_NULL_HANDLE;
    if (!d->mesh) {   // vertex input: the input assembly and (unless dynamic) the vertex layout
        struct { uint8_t topo, nattr, nbind; uint8_t a[sizeof k->attr + sizeof k->bind]; } in; memset(&in, 0, sizeof in);
        in.topo = k->topo_class; in.nattr = k->nattr; in.nbind = k->nbind; memcpy(in.a, k->attr, sizeof k->attr); memcpy(in.a + sizeof k->attr, k->bind, sizeof k->bind);
        dig(key, PART_INPUT, &in, sizeof in);
        VkGraphicsPipelineCreateInfo c = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, NULL, 0, 0, NULL, d->ci.pVertexInputState, d->ci.pInputAssemblyState, NULL, NULL, NULL, NULL, NULL, NULL, &d->dy, VK_NULL_HANDLE, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, -1};
        if (!(libs[nl++] = gpl_part(PART_INPUT, key, 0, &c, NULL, k, d))) return VK_NULL_HANDLE;
    }
    {   // fragment output: the targets' formats, blending, multisampling
        struct { uint32_t cf[8], df; uint8_t n, hd, hs, samples, a2c, logic_en, logic_op; vkp_att att[8]; } in; memset(&in, 0, sizeof in);
        memcpy(in.cf, k->cfmt, sizeof in.cf); in.df = k->dfmt; in.n = k->ncolor; in.hd = k->has_depth; in.hs = k->has_stencil; in.samples = k->samples; in.a2c = k->a2c; in.logic_en = k->logic_en; in.logic_op = k->logic_op; memcpy(in.att, k->att, sizeof in.att);
        dig(key, PART_OUTPUT, &in, sizeof in);
        VkGraphicsPipelineCreateInfo c = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &d->ri, 0, 0, NULL, NULL, NULL, NULL, NULL, NULL, &d->ms, NULL, &d->cb, &d->dy, VK_NULL_HANDLE, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, -1};
        if (!(libs[nl++] = gpl_part(PART_OUTPUT, key, 0, &c, NULL, k, d))) return VK_NULL_HANDLE;
    }
    VkPipelineLibraryCreateInfoKHR lci = {VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR, NULL, nl, libs};
    VkGraphicsPipelineCreateInfo c = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &lci, 0, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, whole, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, -1};
    VkPipeline p = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(g_vk.dev, VK_NULL_HANDLE, 1, &c, NULL, &p) != VK_SUCCESS) { static _Atomic int n; if (n++ < 8) VKRED("a pipeline could not be linked from its parts: made whole"); return VK_NULL_HANDLE; }
    *layout = whole;
    return p;
}
int vkp_parts_on(void) { return g_gpl_on; }
// The shader parts of one program, built ahead of any draw with the state nearly every recorded pipeline has (vk_pairs.c)
void vkp_prepare_parts(const vks_shader *vs, const vks_shader *gs, const vks_shader *fs) {
    vkp_gkey k; memset(&k, 0, sizeof k);
    k.sh[0] = vs; k.sh[1] = fs; k.sh[2] = gs; k.samples = 1;
    k.topo_class = g_vkp_dyn.topo_unrestricted ? VKP_TOPO_ANY : 2;
    if (!g_vkp_dyn.polygon_mode) k.poly = NVN_POLYGON_MODE_FILL;
    VkPipelineLayout whole, pre, frag;
    if (!g_gpl_on || !gpl_layouts(&k, g_vk.parts == 1 ? &whole : NULL, &pre, &frag)) return;   // the link's own too, in play
    gfx_desc d; gfx_describe(&k, &d, 1);
    t_prewarm = t_ahead = 1;
    if (vs) gpl_pre(&k, &d, pre);
    gpl_fragment(&k, &d, frag);   // without a fragment shader too: a depth-only pipeline links the empty one
    // A shader that samples one texture by whole texels may be given an integer one, which needs a version of its own (vk_replay.c
    // fragment_fetch_types). The program cannot tell which, so both are built. Every one seen so far was unsigned
    if (fs && fs->fetch_mask && !(fs->fetch_mask & (fs->fetch_mask - 1))) {
        k.sh[1] = vksh_fetch_variant(fs, (uint64_t)VKS_CT_UINT << (2 * __builtin_ctz(fs->fetch_mask)));
        if (k.sh[1] != fs) { gfx_describe(&k, &d, 1); gpl_fragment(&k, &d, frag); vksh_rest(k.sh[1]); }
    }
    t_prewarm = t_ahead = 0;
    vksh_rest(d.vs); vksh_rest(vs); vksh_rest(gs); vksh_rest(fs);
}
void vkp_prepare_compute(const vks_shader *cs) { VkPipelineLayout l; t_prewarm = 1; vkp_compute(cs, &l); t_prewarm = 0; vksh_rest(cs); }

// The optimized rebuilds: linked pipelines in the order they were first drawn, on one thread at the lowest priority
typedef struct { vkp_gkey k; int list; } opt_job;
static struct { SRWLOCK lk; CONDITION_VARIABLE wake; opt_job *q; size_t head, n, cap; HANDLE th; int stop, off; VkPipeline *old; size_t nold, oldcap; } g_opt;
static unsigned __stdcall opt_main(void *a) {
    (void)a;
    SetThreadDescription(GetCurrentThread(), L"vk pipeline optimizer");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    for (;;) {
        AcquireSRWLockExclusive(&g_opt.lk);
        while (!g_opt.stop && g_opt.head == g_opt.n) SleepConditionVariableSRW(&g_opt.wake, &g_opt.lk, INFINITE, 0);
        if (g_opt.stop) { ReleaseSRWLockExclusive(&g_opt.lk); return 0; }
        opt_job job = g_opt.q[g_opt.head++]; vkp_gkey k = job.k;
        if (g_opt.head == g_opt.n) g_opt.head = g_opt.n = 0;
        ReleaseSRWLockExclusive(&g_opt.lk);
        if (job.list) manifest_note_gfx(&k);
        if (g_opt.off) continue;
        gfx_desc d; gfx_describe(&k, &d, k.ncolor); VkPipeline p = VK_NULL_HANDLE;
        // The linked pipeline's layout, so descriptor sets bound for one serve the other. On failure the linked one stays
        int made = code_hold(d.st, d.sh, d.ns) && gpl_layouts(&k, &d.ci.layout, NULL, NULL) && vkCreateGraphicsPipelines(g_vk.dev, g_vk.pcache, 1, &d.ci, NULL, &p) == VK_SUCCESS;
        code_drop(d.sh, d.ns);
        if (!made) continue;
        AcquireSRWLockExclusive(&g_pl);
        if (g_opt.nold == g_opt.oldcap) {
            size_t cap = g_opt.oldcap ? g_opt.oldcap * 2 : 256; VkPipeline *old = realloc(g_opt.old, cap * sizeof *old);
            if (old) { g_opt.old = old; g_opt.oldcap = cap; }
        }
        gfx_pipeline *e = vk_hm_get(&g_gfx, &k);
        if (e && e != PIPE_FAILED && g_opt.nold < g_opt.oldcap) {   // the GPU may still use the old one: kept until shutdown
            g_opt.old[g_opt.nold++] = e->pipeline; e->pipeline = p; p = VK_NULL_HANDLE; g_gst.optimized++;
        }
        ReleaseSRWLockExclusive(&g_pl);
        if (p) vkDestroyPipeline(g_vk.dev, p, NULL);
        vkpc_note_created(1);
    }
}
static void optimize_later(const vkp_gkey *k, int list) {   // list: also write it to the history, whose file would cost the drawing thread a fifth of a millisecond a line
    AcquireSRWLockExclusive(&g_opt.lk);
    if (g_opt.n == g_opt.cap) {
        size_t cap = g_opt.cap ? g_opt.cap * 2 : 256; opt_job *q = realloc(g_opt.q, cap * sizeof *q);
        if (q) { g_opt.q = q; g_opt.cap = cap; }
    }
    if (g_opt.n < g_opt.cap) g_opt.q[g_opt.n++] = (opt_job){*k, list};
    if (!g_opt.th) g_opt.th = (HANDLE)_beginthreadex(NULL, 0, opt_main, NULL, 0, NULL);
    ReleaseSRWLockExclusive(&g_opt.lk);
    WakeConditionVariable(&g_opt.wake);
}
static void optimize_stop(void) {
    AcquireSRWLockExclusive(&g_opt.lk); g_opt.stop = 1; ReleaseSRWLockExclusive(&g_opt.lk);
    WakeAllConditionVariable(&g_opt.wake);
    if (g_opt.th) { WaitForSingleObject(g_opt.th, INFINITE); CloseHandle(g_opt.th); }
    for (size_t i = 0; i < g_opt.nold; i++) vkDestroyPipeline(g_vk.dev, g_opt.old[i], NULL);
    free(g_opt.q); free(g_opt.old);
    memset(&g_opt, 0, sizeof g_opt);
}
void vkp_gpl_report(void) {
    if (!g_gst.parts) return;
    vkparts_log();
    VKLOG("pipelines linked from parts so far: %llu (%llu made whole instead, %llu replaced by their optimized build); %llu parts made, %.0f ms, %llu of them ahead, %llu prepared by setup; "
          "shader parts not prepared: %llu, %.0f ms to compile; waits for a part in the making: %llu",
          (unsigned long long)g_gst.linked, (unsigned long long)g_gst.failed, (unsigned long long)g_gst.optimized, (unsigned long long)g_gst.parts,
          g_gst.part_ns / 1e6, (unsigned long long)g_gst.ahead, (unsigned long long)g_gst.ready, (unsigned long long)g_gst.missing, g_gst.missing_ns / 1e6, (unsigned long long)g_gst.waits);
}
static __thread struct { vkp_gkey k; VkPipeline p; VkPipelineLayout l; int ok; } t_last;   // M6 phase B: consecutive draws often share their pipeline
static int pipe_stats_wanted(const vkp_gkey *k); static void pipe_stats_report(VkPipeline p, const vkp_gkey *k);   // NXRT_VK_PIPE_STATS, below
int vkp_graphics_cached(const vkp_gkey *k, VkPipeline *pipeline, VkPipelineLayout *layout) {
    if (t_last.ok && !memcmp(&t_last.k, k, sizeof *k)) {
        *layout = t_last.l;
        *pipeline = t_last.p;
        return 1;
    }
    AcquireSRWLockShared(&g_pl);
    const gfx_pipeline *hit = vk_hm_get(&g_gfx, k);
    ReleaseSRWLockShared(&g_pl);
    if (hit == PIPE_FAILED) {
        *layout = VK_NULL_HANDLE;
        *pipeline = VK_NULL_HANDLE;
        return 1;
    }
    if (!hit) return 0;
    *layout = hit->layout;
    *pipeline = hit->pipeline;
    t_last.k = *k;
    t_last.p = *pipeline;
    t_last.l = *layout;
    t_last.ok = 1;
    return 1;
}
VkPipeline vkp_graphics(const vkp_gkey *k, VkPipelineLayout *layout) {
    VkPipeline cached;
    if (vkp_graphics_cached(k, &cached, layout)) return cached;
    uint64_t t0 = now_ns();
    gfx_desc d; gfx_describe(k, &d, k->ncolor);
    VkPipeline p = VK_NULL_HANDLE;
    int cap = pipe_stats_wanted(k); if (cap) d.ci.flags |= VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR | VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR;
    // NXRT_VK_GPL=1: made from four parts compiled once each and linked (gpl_link); the whole pipeline only when that fails
    if (!cap && g_gpl_on) {
        VkPipelineLayout gl = VK_NULL_HANDLE;
        p = gpl_link(k, &d, &gl);
        if (p) {
            *layout = gl;
            note_time(t0);
            VkPipeline q = put_graphics(k, p, layout);
            if (q == p) {
                g_gst.linked++;
                if (t_prewarm) g_st.prewarmed++;
                else g_st.graphics++;
                optimize_later(k, !t_prewarm);
            }
            t_last.ok = 0;
            return q;
        }
        if (t_need) { note_time(t0); return VK_NULL_HANDLE; }
        g_gst.failed++;
    }
    d.ci.layout = *layout = vkp_layout(k->sh);
    int cached_only = t_draw && !cap;   // a draw takes it only from the cache
    VkResult r = !code_hold(d.st, d.sh, d.ns) || !*layout ? VK_ERROR_INITIALIZATION_FAILED : cached_only && !g_vk.f13.pipelineCreationCacheControl ? VK_PIPELINE_COMPILE_REQUIRED : VK_SUCCESS;
    if (r == VK_SUCCESS) {
        if (cached_only) d.ci.flags |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
        r = vkCreateGraphicsPipelines(g_vk.dev, cap ? VK_NULL_HANDLE : g_vk.pcache, 1, &d.ci, NULL, &p);
    }
    code_drop(d.sh, d.ns);
    if (r == VK_PIPELINE_COMPILE_REQUIRED) { note_time(t0); t_need = 1; return VK_NULL_HANDLE; }
    if (cap && r == VK_SUCCESS) pipe_stats_report(p, k);
    note_time(t0);
    if (r != VK_SUCCESS) {
        g_st.failed++;
        VKRED("graphics pipeline (vertex %s fragment %s geometry %s, %u colour targets) could not be created (%d): its draws are skipped",
              k->sh[0] ? k->sh[0]->key : "-", k->sh[1] ? k->sh[1]->key : "-", k->sh[2] ? k->sh[2]->key : "-", k->ncolor, r);
        return put_graphics(k, VK_NULL_HANDLE, layout);
    }
    VkPipeline q = put_graphics(k, p, layout);
    if (q == p) { if (t_prewarm) g_st.prewarmed++; else { g_st.graphics++; manifest_note_gfx(k); } vkpc_note_created(1); }
    return q;
}

// ---------- A draw whose pipeline is not ready (docs/MKW_RECOMP_STUDY.md section 2.5) ----------
// After mkw-recomp's vk_pipe_keys.c pipe_graphics: the drawing thread never compiles. What it lacks goes to workers at normal priority, the two shader
// parts side by side, and the one that finishes last makes the pipeline. The replay decides whether the draw is skipped or waits (vk_replay.c)
enum { MISSING_WORKERS = 6, GIVE_UP_MS = 5000 };
typedef struct missing_job { vkp_gkey k; _Atomic int left; int gave_up; } missing_job;   // in g_missing until its pipeline is in g_gfx
typedef struct missing_step { missing_job *job; int part; struct missing_step *next; } missing_step;   // part 0: the whole pipeline
static vk_hmap g_missing = {sizeof(vkp_gkey)};   // with the queue: under g_pl
static struct { missing_step *first, **last; CONDITION_VARIABLE wake; HANDLE th[MISSING_WORKERS]; int nth, idle, queued, stop; } g_mq = {.last = &g_mq.first, .wake = CONDITION_VARIABLE_INIT};
static unsigned __stdcall missing_main(void *a) {
    (void)a;
    SetThreadDescription(GetCurrentThread(), L"vk missing pipelines");
    t_worker = 1;
    AcquireSRWLockExclusive(&g_pl);
    for (;;) {
        g_mq.idle++;
        while (!g_mq.stop && !g_mq.first) SleepConditionVariableSRW(&g_mq.wake, &g_pl, INFINITE, 0);
        g_mq.idle--;
        if (g_mq.stop) break;
        missing_step *s = g_mq.first; if (!(g_mq.first = s->next)) g_mq.last = &g_mq.first;
        g_mq.queued--;
        ReleaseSRWLockExclusive(&g_pl);
        missing_job *j = s->job; VkPipelineLayout l, pre, frag;
        if (s->part && gpl_layouts(&j->k, NULL, &pre, &frag)) {
            gfx_desc d; gfx_describe(&j->k, &d, 1);
            if (s->part == PART_PRE) gpl_pre(&j->k, &d, pre); else gpl_fragment(&j->k, &d, frag);
        }
        free(s);
        int last = atomic_fetch_sub(&j->left, 1) == 1;
        if (last) vkp_graphics(&j->k, &l);
        AcquireSRWLockExclusive(&g_pl);
        if (last) { vk_hm_del(&g_missing, &j->k); free(j); WakeAllConditionVariable(&g_part_done); }
    }
    ReleaseSRWLockExclusive(&g_pl);
    return 0;
}
static void missing_add(const vkp_gkey *k) {
    missing_job *j = calloc(1, sizeof *j); int n = g_gpl_on ? 2 : 1; missing_step *s[2] = {calloc(1, sizeof **s), n > 1 ? calloc(1, sizeof **s) : NULL};
    if (!j || !s[0] || (n > 1 && !s[1])) { free(j); free(s[0]); free(s[1]); return; }   // asked for again at its next draw
    j->k = *k; atomic_store(&j->left, n);
    AcquireSRWLockExclusive(&g_pl);
    vk_hm_put(&g_missing, k, j);
    for (int i = 0; i < n; i++) { s[i]->job = j; s[i]->part = !g_gpl_on ? 0 : i ? PART_FRAGMENT : PART_PRE; *g_mq.last = s[i]; g_mq.last = &s[i]->next; g_mq.queued++; }
    for (int i = g_mq.idle; i < g_mq.queued && g_mq.nth < MISSING_WORKERS; i++) if ((g_mq.th[g_mq.nth] = (HANDLE)_beginthreadex(NULL, 0, missing_main, NULL, 0, NULL))) g_mq.nth++;
    ReleaseSRWLockExclusive(&g_pl);
    WakeAllConditionVariable(&g_mq.wake);
}
static void missing_stop(void) {
    AcquireSRWLockExclusive(&g_pl); g_mq.stop = 1; ReleaseSRWLockExclusive(&g_pl);
    WakeAllConditionVariable(&g_mq.wake);
    for (int i = 0; i < g_mq.nth; i++) { WaitForSingleObject(g_mq.th[i], INFINITE); CloseHandle(g_mq.th[i]); }
    for (missing_step *s = g_mq.first, *n; s; s = n) { n = s->next; free(s); }
    for (uint32_t i = 0; i < g_missing.cap; i++) free(g_missing.vals[i]);
    vk_hm_free(&g_missing); g_mq.first = NULL; g_mq.last = &g_mq.first; g_mq.nth = g_mq.idle = g_mq.queued = g_mq.stop = 0;
}
int vkp_graphics_draw(const vkp_gkey *k, VkPipeline *p, VkPipelineLayout *layout) {
    if (vkp_graphics_cached(k, p, layout)) return 1;
    AcquireSRWLockShared(&g_pl); int building = vk_hm_get(&g_missing, k) != NULL; ReleaseSRWLockShared(&g_pl);
    if (building) return 0;
    t_draw = 1; t_need = 0;
    *p = vkp_graphics(k, layout);
    t_draw = 0;
    if (!t_need) return 1;
    missing_add(k);
    return 0;
}
int vkp_graphics_wait(const vkp_gkey *k, VkPipeline *p, VkPipelineLayout *layout, uint32_t ms) {
    uint64_t t0 = now_ns(), until = t0 + ms * 1000000ull, now; int gave_up = 0; missing_job *j;
    AcquireSRWLockExclusive(&g_pl);
    while ((j = vk_hm_get(&g_missing, k)) && !j->gave_up && (now = now_ns()) < until) SleepConditionVariableSRW(&g_part_done, &g_pl, (DWORD)((until - now) / 1000000 + 1), 0);
    if (j && !j->gave_up && ms >= GIVE_UP_MS) gave_up = j->gave_up = 1;   // one full wait for a pipeline, not one a frame
    ReleaseSRWLockExclusive(&g_pl);
    note_time(t0);
    if (gave_up) VKRED("a draw gave up on its pipeline after %u ms (vertex %s, fragment %s): it is skipped until the driver has built it", ms, k->sh[0] ? k->sh[0]->key : "-", k->sh[1] ? k->sh[1]->key : "-");
    return !j && vkp_graphics_cached(k, p, layout);
}

// NXRT_VK_PIPE_STATS=KEY[,KEY...] (test, the GPU freeze): graphics pipelines using one of these shaders are compiled outside the pipeline cache with the driver's
// statistics and internal representations captured (VK_KHR_pipeline_executable_properties): the statistics go to the log, each text representation to
// <log>.pipe-<vertex key>-<executable>-<n>.txt. Shows what the driver made of a shader (registers, local memory, its own code if it gives it)
static int pipe_stats_wanted(const vkp_gkey *k) {
    if (!g_pipe_stats_count || !g_vk.has.pipe_exec) return 0;
    for (int s = 0; s < 5; s++) if (k->sh[s])
        for (int i = 0; i < g_pipe_stats_count; i++)
            if (!strcmp(k->sh[s]->key, g_pipe_stats_keys[i])) return 1;
    return 0;
}
const char *nxrt_log_path(void);
static void pipe_stats_report(VkPipeline p, const vkp_gkey *k) {
    PFN_vkGetPipelineExecutablePropertiesKHR gp = (PFN_vkGetPipelineExecutablePropertiesKHR)vkGetDeviceProcAddr(g_vk.dev, "vkGetPipelineExecutablePropertiesKHR");
    PFN_vkGetPipelineExecutableStatisticsKHR gs = (PFN_vkGetPipelineExecutableStatisticsKHR)vkGetDeviceProcAddr(g_vk.dev, "vkGetPipelineExecutableStatisticsKHR");
    PFN_vkGetPipelineExecutableInternalRepresentationsKHR gr = (PFN_vkGetPipelineExecutableInternalRepresentationsKHR)vkGetDeviceProcAddr(g_vk.dev, "vkGetPipelineExecutableInternalRepresentationsKHR");
    if (!gp || !gs || !gr) { VKRED("pipeline stats: the extension's functions are missing"); return; }
    VkPipelineInfoKHR pi = {VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR, NULL, p}; uint32_t ne = 0; gp(g_vk.dev, &pi, &ne, NULL); if (ne > 8) ne = 8;
    VkPipelineExecutablePropertiesKHR ep[8]; for (uint32_t i = 0; i < ne; i++) ep[i] = (VkPipelineExecutablePropertiesKHR){VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR};
    gp(g_vk.dev, &pi, &ne, ep);
    for (uint32_t e = 0; e < ne; e++) {
        VkPipelineExecutableInfoKHR xi = {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR, NULL, p, e};
        char line[2048]; size_t n = (size_t)snprintf(line, sizeof line, "pipeline stats (vs %s, fs %s) executable %u \"%s\" (stages %#x, subgroup %u):", k->sh[0] ? k->sh[0]->key : "-", k->sh[1] ? k->sh[1]->key : "-", e, ep[e].name, ep[e].stages, ep[e].subgroupSize);
        uint32_t nst = 0; gs(g_vk.dev, &xi, &nst, NULL); if (nst > 32) nst = 32;
        VkPipelineExecutableStatisticKHR st[32]; for (uint32_t i = 0; i < nst; i++) st[i] = (VkPipelineExecutableStatisticKHR){VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR};
        gs(g_vk.dev, &xi, &nst, st);
        for (uint32_t i = 0; i < nst && n < sizeof line - 80; i++) {
            if (st[i].format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR) n += (size_t)snprintf(line + n, sizeof line - n, " %s=%g;", st[i].name, st[i].value.f64);
            else if (st[i].format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR) n += (size_t)snprintf(line + n, sizeof line - n, " %s=%lld;", st[i].name, (long long)st[i].value.i64);
            else if (st[i].format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR) n += (size_t)snprintf(line + n, sizeof line - n, " %s=%s;", st[i].name, st[i].value.b32 ? "yes" : "no");
            else n += (size_t)snprintf(line + n, sizeof line - n, " %s=%llu;", st[i].name, (unsigned long long)st[i].value.u64);
        }
        VKLOG("%s", line);
        uint32_t nr = 0; gr(g_vk.dev, &xi, &nr, NULL); if (nr > 8) nr = 8;
        VkPipelineExecutableInternalRepresentationKHR ir[8]; for (uint32_t i = 0; i < nr; i++) ir[i] = (VkPipelineExecutableInternalRepresentationKHR){VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR};
        gr(g_vk.dev, &xi, &nr, ir);
        for (uint32_t i = 0; i < nr; i++) ir[i].pData = ir[i].dataSize ? malloc(ir[i].dataSize) : NULL;
        if (nr) gr(g_vk.dev, &xi, &nr, ir);
        for (uint32_t i = 0; i < nr; i++) {
            char path[1200]; const char *lp = nxrt_log_path(); snprintf(path, sizeof path, "%s.pipe-%s-%u-%u.%s", lp && *lp ? lp : "nxrt", k->sh[0] ? k->sh[0]->key : "nokey", e, i, ir[i].isText ? "txt" : "bin");
            FILE *f = ir[i].pData ? fopen(path, "wb") : NULL; if (f) { fwrite(ir[i].pData, 1, ir[i].isText && ir[i].dataSize ? strnlen((const char *)ir[i].pData, ir[i].dataSize) : ir[i].dataSize, f); fclose(f); }
            VKLOG("pipeline stats: executable %u representation %u \"%s\" (%s, %zu bytes)%s%s", e, i, ir[i].name, ir[i].description, ir[i].dataSize, f ? " written to " : "", f ? path : "");
            free(ir[i].pData);
        }
    }
}

VkPipeline vkp_compute(const vks_shader *cs, VkPipelineLayout *layout) {
    *layout = vkp_layout_cs(cs);
    AcquireSRWLockShared(&g_pl); void *hit = vk_hm_get(&g_cs, &cs); ReleaseSRWLockShared(&g_pl);
    if (hit == PIPE_FAILED) return VK_NULL_HANDLE;
    if (hit) return (VkPipeline)hit;
    vkparts_name name = {0}; if (g_vk.parts) name = part_name(0, &cs, 1, 0);
    if (g_vk.parts == 2 && vkparts_has(name)) { put_first(&g_cs, &cs, VK_NULL_HANDLE); return VK_NULL_HANDLE; }   // as gpl_part
    uint64_t t0 = now_ns();
    vksh_hold(cs);
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
                                      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, cs->mod, "main", NULL}, *layout, VK_NULL_HANDLE, -1};
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r = *layout && cs->mod ? VK_PIPELINE_COMPILE_REQUIRED : VK_ERROR_INITIALIZATION_FAILED; int ready = 0;
    uint32_t group; VkPipelineCache from = r == VK_PIPELINE_COMPILE_REQUIRED && g_vk.parts == 1 ? vkparts_get(name, 1, &group) : VK_NULL_HANDLE;
    if (from) {   // as gpl_part
        ci.flags = VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
        r = vkCreateComputePipelines(g_vk.dev, from, 1, &ci, NULL, &p); ready = r == VK_SUCCESS;
        ci.flags = 0;
        vkparts_release(group);
    }
    if (r == VK_PIPELINE_COMPILE_REQUIRED) {
        r = vkCreateComputePipelines(g_vk.dev, g_vk.parts == 2 ? vkparts_cache() : g_vk.pcache, 1, &ci, NULL, &p);
        if (g_vk.parts == 2 && r == VK_SUCCESS) vkparts_add(name);
    }
    vksh_drop(cs);
    note_time(t0);
    if (r != VK_SUCCESS) { g_st.failed++; VKRED("compute pipeline %s could not be created (%d): its dispatches are skipped", cs->key, r); put_first(&g_cs, &cs, VK_NULL_HANDLE); return VK_NULL_HANDLE; }
    VkPipeline q = put_first(&g_cs, &cs, p);
    if (q == p) { if (t_prewarm) g_st.prewarmed++; else { g_st.compute++; manifest_note_cs(cs); } if (!ready) vkpc_note_created(1); }
    return q;
}

void vkp_stats(vkp_stats_t *s) {
    *s = (vkp_stats_t){g_st.graphics, g_st.compute, g_st.failed, g_st.layouts,
                       g_st.create_ns, g_st.max_ns, g_st.prewarmed, g_st.prewarm_ns};
}

// ---------- M6 phase B: the pipeline manifest and the prewarm ----------
// The replay lists pipelines beside the driver cache: with setup's parts, an extra for what the game's files cannot predict. The versioned history carries the GPU
// and dynamic-state profile; legacy lists remain readable.
// Each row names its shaders
// by key with the variants that made them, then the rest of its key in hex (trailing zeros left out). At start two threads at below-normal priority make every
// pipeline listed there and in a seed list (NXRT_VK_PIPELINE_SEED: the same format from any device, e.g. one the installer ships) whose shaders the cache has, in the
// order listed, while the game boots and loads: a pipeline made ahead is found where it is first drawn, so an empty pipeline cache no longer stalls that frame (M5-C,
// M6 phase A: single stalls up to ~2 s in the first minute). The replay's own misses are still made on the spot. NXRT_VK_PREWARM=0 turns the prewarm off,
// NXRT_VK_MANIFEST=0 the listing. Lines: G <vs> <fs> <gs> <tcs> <tes> <key hex> / C <cs>, tab-separated; a shader is "-", <key>, <key>/v<mask hex>:<types>, <key>/f<flags>
static SRWLOCK g_mf_lk = SRWLOCK_INIT; static FILE *g_mf; static int g_mf_state;   // 0 not opened yet, 1 open, -1 off
static vk_hmap g_mf_seen = {8};   // the lines listed already (by hash)
static uint64_t line_hash(const char *l) { return vk_hm_hash(l, (uint32_t)strlen(l)) | 1; }
// Change the version when the serialized graphics key changes.
#define PW_PROFILE_NAME "# OpenJamboree pipelines "
#define PW_PROFILE_PREFIX PW_PROFILE_NAME "v1 "
#define PW_KEY_BYTES (sizeof(vkp_gkey) - offsetof(vkp_gkey, cfmt))
static unsigned manifest_dynamic_mask(void) {
    const int features[] = {
        g_vkp_dyn.vertex_input, g_vkp_dyn.blend_enable, g_vkp_dyn.blend_eq, g_vkp_dyn.write_mask,
        g_vkp_dyn.logic_op_enable, g_vkp_dyn.logic_op, g_vkp_dyn.a2c, g_vkp_dyn.polygon_mode,
        g_vkp_dyn.depth_clamp, g_vkp_dyn.topo_unrestricted, g_vkp_dyn.patch_points
    };
    unsigned mask = 0;
    for (unsigned i = 0; i < sizeof features / sizeof features[0]; ++i) mask |= (unsigned)!!features[i] << i;
    return mask;
}
static void manifest_profile(char *out, size_t n) {
    snprintf(out, n, PW_PROFILE_PREFIX "%04x-%04x-%03x %zu",
             g_vk.props.vendorID, g_vk.props.deviceID, manifest_dynamic_mask(), PW_KEY_BYTES);
}
int vkpl_file_path(wchar_t *out, size_t n, const wchar_t *name) {   // a file beside the driver cache; 0 on success
    const wchar_t *pc = vkpc_path();
    if (!pc || !pc[0]) return -1;
    const wchar_t *sep = wcsrchr(pc, L'\\');
    if (!sep) return -1;
    size_t dir = (size_t)(sep + 1 - pc);
    if (dir + wcslen(name) >= n) return -1;
    wmemcpy(out, pc, dir);
    wcscpy(out + dir, name);
    return 0;
}
static int manifest_history_path(wchar_t *out, size_t n) {
    wchar_t name[64];
    _snwprintf(name, 64, L"pipelines-v1-%04x-%04x-%03x.tsv",
               g_vk.props.vendorID, g_vk.props.deviceID, manifest_dynamic_mask());
    return vkpl_file_path(out, n, name);
}
static int sh_desc(const vks_shader *s, char *o, size_t n) {
    if (!s) return snprintf(o, n, "-");
    int k = snprintf(o, n, "%s", s->key);
    if (s->vin_mask) { k += snprintf(o + k, n - k, "/v%x:", s->vin_mask); for (int l = 0; l < 32; l++) if (s->vin_mask >> l & 1) k += snprintf(o + k, n - k, "%u", s->vin_ct[l]); }
    if (s->fs_flags) k += snprintf(o + k, n - k, "/f%u", s->fs_flags);
    if (s->fetch_types) k += snprintf(o + k, n - k, "/t%llx", (unsigned long long)s->fetch_types);
    return k;
}
static void manifest_add(const char *line) {   // appended and flushed at once: a run that is killed keeps what it listed
    uint64_t h = line_hash(line);
    AcquireSRWLockExclusive(&g_mf_lk);
    if (!g_mf_state) {
        const char *e = getenv("NXRT_VK_MANIFEST"); wchar_t p[MAX_PATH];
        g_mf_state = (e && *e && !atoi(e)) || manifest_history_path(p, MAX_PATH) || !(g_mf = _wfopen(p, L"ab")) ? -1 : 1;
        if (g_mf && fseek(g_mf, 0, SEEK_END) == 0 && ftell(g_mf) == 0) {
            char profile[96];
            manifest_profile(profile, sizeof profile);
            fprintf(g_mf, "%s\n", profile);
        }
    }
    if (g_mf_state > 0 && !vk_hm_get(&g_mf_seen, &h)) { vk_hm_put(&g_mf_seen, &h, (void *)1); fputs(line, g_mf); fputc('\n', g_mf); fflush(g_mf); }
    ReleaseSRWLockExclusive(&g_mf_lk);
}
static void manifest_note_gfx(const vkp_gkey *k) {
    char l[2048]; int o = snprintf(l, sizeof l, "G");
    for (int i = 0; i < 5; i++) { l[o++] = '\t'; o += sh_desc(k->sh[i], l + o, sizeof l - (size_t)o); }
    const uint8_t *t = (const uint8_t *)k + offsetof(vkp_gkey, cfmt); size_t tn = sizeof *k - offsetof(vkp_gkey, cfmt);
    while (tn && !t[tn - 1]) tn--;
    l[o++] = '\t'; for (size_t i = 0; i < tn && o + 3 < (int)sizeof l; i++) o += snprintf(l + o, sizeof l - (size_t)o, "%02x", t[i]);
    manifest_add(l);
}
static void manifest_note_cs(const vks_shader *cs) { char l[64]; snprintf(l, sizeof l, "C\t%s", cs->key); manifest_add(l); }
static void manifest_close(void) {
    AcquireSRWLockExclusive(&g_mf_lk);
    if (g_mf) fclose(g_mf);
    g_mf = NULL; g_mf_state = 0; vk_hm_free(&g_mf_seen);
    ReleaseSRWLockExclusive(&g_mf_lk);
}

typedef struct { char sh[5][64]; vkp_gkey key; uint8_t cs; } pw_ent;
static struct { pw_ent *e; int n, cap; _Atomic int next, skipped, threads; _Atomic int stop; HANDLE th[2]; uint64_t t0; } g_pw;
static int pw_hex(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}
static int pw_parse(char *line, pw_ent *e) {
    if ((line[0] != 'G' && line[0] != 'C') || line[1] != '\t') return 0;
    e->cs = line[0] == 'C';
    char *field = line + 2;
    const int stages = e->cs ? 1 : 5;
    for (int i = 0; i < stages; ++i) {
        char *tab = strchr(field, '\t');
        if (e->cs ? tab != NULL : tab == NULL) return 0;
        size_t length = tab ? (size_t)(tab - field) : strlen(field);
        if (length == 1 && *field == '-' && !e->cs) {
            e->sh[i][0] = '-';
        } else {
            if (length < 16 || length >= sizeof e->sh[i]) return 0;
            for (size_t j = 0; j < 16; ++j) if (pw_hex(field[j]) < 0) return 0;
            if (length > 16 && field[16] != '/') return 0;
            memcpy(e->sh[i], field, length);
        }
        if (tab) field = tab + 1;
    }
    if (e->cs) return 1;
    if (e->sh[0][0] == '-' && e->sh[4][0] == '-') return 0;
    size_t len = strlen(field);
    if ((len & 1) || len / 2 > PW_KEY_BYTES) return 0;
    uint8_t *tail = (uint8_t *)&e->key + offsetof(vkp_gkey, cfmt);
    for (size_t i = 0; i < len / 2; ++i) {
        int hi = pw_hex(field[2 * i]), lo = pw_hex(field[2 * i + 1]);
        if (hi < 0 || lo < 0) return 0;
        tail[i] = (uint8_t)(hi * 16 + lo);
    }
    return e->key.ncolor <= 8 && e->key.nattr <= 16 && e->key.nbind <= 17;
}
static void pw_read(const wchar_t *path, const char *what, int require_profile) {
    FILE *f = _wfopen(path, L"rb"); if (!f) return;
    char profile[96], line[2048];
    manifest_profile(profile, sizeof profile);
    if (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strcmp(line, profile)) {
            if (require_profile || !strncmp(line, PW_PROFILE_NAME, sizeof PW_PROFILE_NAME - 1)) {
                VKLOG("pipeline prewarm: ignored %ls (different or missing renderer profile)", path);
                fclose(f);
                return;
            }
            rewind(f);
        }
    }
    int n0 = g_pw.n, invalid = 0;
    while (fgets(line, sizeof line, f)) {
        size_t len = strcspn(line, "\r\n");
        if (len == sizeof line - 1) {
            int ch;
            while ((ch = fgetc(f)) != EOF && ch != '\n') {}
            ++invalid;
            continue;
        }
        line[len] = 0;
        if (!len || line[0] == '#') continue;
        pw_ent entry = {0};
        if (!pw_parse(line, &entry)) { ++invalid; continue; }
        uint64_t h = line_hash(line);
        AcquireSRWLockExclusive(&g_mf_lk);
        int seen = vk_hm_get(&g_mf_seen, &h) != NULL; if (!seen) vk_hm_put(&g_mf_seen, &h, (void *)1);
        ReleaseSRWLockExclusive(&g_mf_lk);
        if (seen) continue;
        if (g_pw.n == g_pw.cap) {
            int capacity = g_pw.cap ? 2 * g_pw.cap : 256;
            pw_ent *entries = realloc(g_pw.e, (size_t)capacity * sizeof *entries);
            if (!entries) break;
            g_pw.e = entries;
            g_pw.cap = capacity;
        }
        g_pw.e[g_pw.n++] = entry;
    }
    fclose(f);
    VKLOG("pipeline prewarm: %d pipelines listed in %ls (%s), %d invalid entries", g_pw.n - n0, path, what, invalid);
}
static const vks_shader *pw_shader(const char *d, int *missing) {   // "-" → NULL; a missing shader sets *missing
    if (!strcmp(d, "-") || !d[0]) return NULL;
    char key[17]; memcpy(key, d, 16); key[16] = 0;
    const vks_shader *s = vksh_by_key(key);
    if (!s) { *missing = 1; return NULL; }
    const char *v = strstr(d, "/v");
    if (v) {
        char *end; uint32_t mask = (uint32_t)strtoul(v + 2, &end, 16); uint8_t ct[32] = {0};
        if (*end == ':') { end++; for (int l = 0; l < 32; l++) if (mask >> l & 1) { if (*end < '0' || *end > '2') { *missing = 1; return NULL; } ct[l] = (uint8_t)(*end++ - '0'); } }
        s = vksh_vin_variant(s, mask, ct);
    }
    const char *f = strstr(d, "/f");
    if (f) s = vksh_fs_variant(s, atoi(f + 2));
    const char *t = strstr(d, "/t");
    if (t) {
        char *end;
        size_t len = strlen(t + 2);
        uint64_t types = strtoull(t + 2, &end, 16);
        if (!types || len > 16 || *end) { *missing = 1; return NULL; }
        const vks_shader *variant = vksh_fetch_variant(s, types);
        if (variant == s) { *missing = 1; return NULL; }
        s = variant;
    }
    return s;
}
static unsigned __stdcall pw_main(void *a) {
    (void)a;
    SetThreadDescription(GetCurrentThread(), L"vk pipeline prewarm");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    t_prewarm = 1;
    for (;;) {
        int i = atomic_fetch_add(&g_pw.next, 1);
        if (i >= g_pw.n || atomic_load(&g_pw.stop)) break;
        pw_ent *e = &g_pw.e[i]; int missing = 0; VkPipelineLayout l;
        if (e->cs) { const vks_shader *cs = pw_shader(e->sh[0], &missing); if (cs && vksh_stage_bit(cs) == VK_SHADER_STAGE_COMPUTE_BIT) vkp_compute(cs, &l); else atomic_fetch_add(&g_pw.skipped, 1); continue; }
        vkp_gkey k = e->key;
        for (int s = 0; s < 5 && !missing; s++) k.sh[s] = pw_shader(e->sh[s], &missing);
        if (missing || (!k.sh[0] && !k.sh[4])) { atomic_fetch_add(&g_pw.skipped, 1); continue; }
        static const VkShaderStageFlagBits stages[] = {
            VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_GEOMETRY_BIT,
            VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT
        };
        for (int s = 0; s < 5; ++s) if (k.sh[s]) {
            VkShaderStageFlagBits stage = vksh_stage_bit(k.sh[s]);
            if (stage != stages[s] && !(s == 3 && stage == VK_SHADER_STAGE_TASK_BIT_EXT) &&
                !(s == 4 && stage == VK_SHADER_STAGE_MESH_BIT_EXT)) missing = 1;
        }
        if (missing) { atomic_fetch_add(&g_pw.skipped, 1); continue; }
        vkp_graphics(&k, &l);
    }
    if (atomic_fetch_sub(&g_pw.threads, 1) == 1 && !atomic_load(&g_pw.stop))
        VKLOG("pipeline prewarm done: %llu of %d listed made ahead (%.1f s of creation), %d skipped (missing cached shaders), "
              "the rest there already; %.1f s after start", (unsigned long long)g_st.prewarmed, g_pw.n, g_st.prewarm_ns / 1e9, (int)g_pw.skipped, (now_ns() - g_pw.t0) / 1e9);
    return 0;
}

void vkpl_prewarm_start(void) {
    const char *e = getenv("NXRT_VK_PREWARM");
    if (e && *e && !atoi(e)) { VKLOG("pipeline prewarm off (NXRT_VK_PREWARM=0)"); return; }
    wchar_t p[MAX_PATH];
    if (!manifest_history_path(p, MAX_PATH)) pw_read(p, "pipelines made here before", 1);
    if (!vkpl_file_path(p, MAX_PATH, L"pipelines.tsv")) pw_read(p, "legacy pipeline list", 0);
    if ((e = getenv("NXRT_VK_PIPELINE_SEED")) && *e && MultiByteToWideChar(CP_UTF8, 0, e, -1, p, MAX_PATH))
        pw_read(p, "the seed list, NXRT_VK_PIPELINE_SEED", 0);
    if (!g_pw.n) return;
    g_pw.t0 = now_ns(); atomic_store(&g_pw.threads, 2);
    for (int i = 0; i < 2; i++) g_pw.th[i] = (HANDLE)_beginthreadex(NULL, 0, pw_main, NULL, 0, NULL);
}
static void prewarm_stop(void) {
    atomic_store(&g_pw.stop, 1);
    for (int i = 0; i < 2; i++) if (g_pw.th[i]) { WaitForSingleObject(g_pw.th[i], INFINITE); CloseHandle(g_pw.th[i]); g_pw.th[i] = NULL; }
    free(g_pw.e); memset(&g_pw, 0, sizeof g_pw);
}

int vkpl_init(void) {
    missing_test_read();
    const char *keys = getenv("NXRT_VK_PIPE_STATS");
    g_pipe_stats_count = 0;
    while (keys && *keys && g_pipe_stats_count < 8) {
        const char *end = strchr(keys, ',');
        size_t length = end ? (size_t)(end - keys) : strlen(keys);
        if (length >= 16) {
            char *key = g_pipe_stats_keys[g_pipe_stats_count++];
            memcpy(key, keys, 16);
            key[16] = 0;
        }
        keys = end ? end + 1 : NULL;
    }
    const char *gpl = getenv("NXRT_VK_GPL");
    g_gpl_on = g_vk.has.gpl && (gpl && *gpl ? atoi(gpl) > 0 : vkpairs_load());
    if (g_gpl_on) vkpairs_load();
    vksh_slim(g_gpl_on);   // whole pipelines would read the same shader again and again
    g_gpl_nset = g_vk.props.limits.maxBoundDescriptorSets < 5 ? (int)g_vk.props.limits.maxBoundDescriptorSets : 5;
    { const char *o = getenv("NXRT_VK_GPL_OPTIMIZE"); g_opt.off = o && *o && !atoi(o); }
    if (g_gpl_on) VKLOG("pipelines are linked from parts%s", g_opt.off ? ", never replaced (NXRT_VK_GPL_OPTIMIZE=0)" : "");
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT e3 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
    VkPhysicalDeviceExtendedDynamicState2FeaturesEXT e2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_2_FEATURES_EXT, &e3};
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT vid = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT, &e2};
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &vid};
    vkGetPhysicalDeviceFeatures2(g_vk.pd, &f2);
    VkPhysicalDeviceExtendedDynamicState3PropertiesEXT p3 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &p3};
    vkGetPhysicalDeviceProperties2(g_vk.pd, &p2);
    memset(&g_vkp_dyn, 0, sizeof g_vkp_dyn);
    // what vk_dev.c enabled (every feature of these extensions the device reports) and whose entry points loaded
    g_vkp_dyn.vertex_input = g_vk.has.vertex_input_dynamic && vid.vertexInputDynamicState && vkCmdSetVertexInputEXT;
    if (g_vk.has.eds3) {
        g_vkp_dyn.blend_enable = e3.extendedDynamicState3ColorBlendEnable && vkCmdSetColorBlendEnableEXT;
        g_vkp_dyn.blend_eq = e3.extendedDynamicState3ColorBlendEquation && vkCmdSetColorBlendEquationEXT;
        g_vkp_dyn.write_mask = e3.extendedDynamicState3ColorWriteMask && vkCmdSetColorWriteMaskEXT;
        g_vkp_dyn.logic_op_enable = e3.extendedDynamicState3LogicOpEnable && vkCmdSetLogicOpEnableEXT && g_vk.f10.logicOp;
        g_vkp_dyn.a2c = e3.extendedDynamicState3AlphaToCoverageEnable && vkCmdSetAlphaToCoverageEnableEXT;
        g_vkp_dyn.polygon_mode = e3.extendedDynamicState3PolygonMode && vkCmdSetPolygonModeEXT;
        g_vkp_dyn.depth_clamp = e3.extendedDynamicState3DepthClampEnable && vkCmdSetDepthClampEnableEXT && g_vk.f10.depthClamp;
        g_vkp_dyn.topo_unrestricted = p3.dynamicPrimitiveTopologyUnrestricted;
    }
    g_vkp_dyn.logic_op = g_vk.has.eds2_logic_op && vkCmdSetLogicOpEXT;
    g_vkp_dyn.patch_points = g_vk.has.eds2_patch_points && vkCmdSetPatchControlPointsEXT;
    VKLOG("replay pipelines: dynamic vertex input %d, blend enable / equation / write mask %d/%d/%d, logic op %d/%d, alpha to coverage %d, polygon mode %d, depth clamp %d, unrestricted topology %d",
          g_vkp_dyn.vertex_input, g_vkp_dyn.blend_enable, g_vkp_dyn.blend_eq, g_vkp_dyn.write_mask, g_vkp_dyn.logic_op_enable, g_vkp_dyn.logic_op, g_vkp_dyn.a2c,
          g_vkp_dyn.polygon_mode, g_vkp_dyn.depth_clamp, g_vkp_dyn.topo_unrestricted);
    return 0;
}
// Setup, between batches: every part, the layouts made of shaders' sets and the compute pipelines. Their keys are addresses of shaders about to go
void vkp_parts_reset(void) {
    for (uint32_t i = 0; i < g_gpl_parts.cap; i++) if (g_gpl_parts.vals[i] && g_gpl_parts.vals[i] != PIPE_FAILED) vkDestroyPipeline(g_vk.dev, (VkPipeline)g_gpl_parts.vals[i], NULL);
    for (uint32_t i = 0; i < g_gpl_ilay.cap; i++) if (g_gpl_ilay.vals[i]) vkDestroyPipelineLayout(g_vk.dev, (VkPipelineLayout)g_gpl_ilay.vals[i], NULL);
    for (uint32_t i = 0; i < g_cs.cap; i++) if (g_cs.vals[i] && g_cs.vals[i] != PIPE_FAILED) vkDestroyPipeline(g_vk.dev, (VkPipeline)g_cs.vals[i], NULL);
    for (uint32_t i = 0; i < g_cs_layouts.cap; i++) if (g_cs_layouts.vals[i]) vkDestroyPipelineLayout(g_vk.dev, (VkPipelineLayout)g_cs_layouts.vals[i], NULL);
    vk_hm_free(&g_gpl_parts); vk_hm_free(&g_gpl_ilay); vk_hm_free(&g_cs); vk_hm_free(&g_cs_layouts);
}
void vkpl_shutdown(void) {
    vkpairs_stop();
    missing_stop();
    prewarm_stop();
    optimize_stop();
    t_last.ok = 0;
    for (uint32_t i = 0; i < g_gfx.cap; i++) {
        gfx_pipeline *entry = g_gfx.vals[i];
        if (!entry || entry == PIPE_FAILED) continue;
        vkDestroyPipeline(g_vk.dev, entry->pipeline, NULL);
        free(entry);
    }
    for (uint32_t i = 0; i < g_cs.cap; i++) if (g_cs.vals[i] && g_cs.vals[i] != PIPE_FAILED) vkDestroyPipeline(g_vk.dev, (VkPipeline)g_cs.vals[i], NULL);
    for (uint32_t i = 0; i < g_gpl_parts.cap; i++) if (g_gpl_parts.vals[i] && g_gpl_parts.vals[i] != PIPE_FAILED) vkDestroyPipeline(g_vk.dev, (VkPipeline)g_gpl_parts.vals[i], NULL);
    for (uint32_t i = 0; i < g_gpl_ilay.cap; i++) if (g_gpl_ilay.vals[i]) vkDestroyPipelineLayout(g_vk.dev, (VkPipelineLayout)g_gpl_ilay.vals[i], NULL);
    for (uint32_t i = 0; i < g_layouts.cap; i++) if (g_layouts.vals[i]) vkDestroyPipelineLayout(g_vk.dev, (VkPipelineLayout)g_layouts.vals[i], NULL);
    for (uint32_t i = 0; i < g_cs_layouts.cap; i++) if (g_cs_layouts.vals[i]) vkDestroyPipelineLayout(g_vk.dev, (VkPipelineLayout)g_cs_layouts.vals[i], NULL);
    vk_hm_free(&g_gfx); vk_hm_free(&g_cs); vk_hm_free(&g_layouts); vk_hm_free(&g_cs_layouts);
    vk_hm_free(&g_gpl_parts); vk_hm_free(&g_gpl_ilay);
    memset(&g_gst, 0, sizeof g_gst);
    memset(&g_st, 0, sizeof g_st);
    manifest_close();
}
