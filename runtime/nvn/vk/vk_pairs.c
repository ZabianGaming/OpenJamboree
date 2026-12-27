// OpenJamboree - see LICENSE.txt and NOTICE.txt.
// The game's own list of shader programs (pipeline-pairs.bin beside the driver cache, written by tools/nxshader/nxs_pairs.py): with NXRT_VK_GPL=1
// the shader parts of its programs are built on worker threads before the game draws them. The design follows mkw-recomp's
// runtime/gfx/vk/pipe/vk_pipe_pairs.c (MIT, docs/MKW_RECOMP_STUDY.md). The code is this project's own.
// NXRT_VK_PAIRS picks the programs to build at start: "all", or comma-separated beginnings of source names ("exefs/main,chara~,bd~bd04").
// NXRT_VK_PAIRS_THREADS sets the workers (default: half the logical processors).
#include "vk_pipe.h"
#include <process.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void vkpairs_stop(void);

#define PAIRS_VERSION 2
#define PAIR_COMPUTE 1u
#define PAIRS_MAX_WORKERS 64
typedef struct { char magic[8]; uint32_t version, records, references, sources; } pairs_header;
typedef struct { uint64_t vs, gs, fs; uint32_t flags, outputs, first, count; } pair_rec;
_Static_assert(sizeof(pairs_header) == 24 && sizeof(pair_rec) == 40, "pipeline-pairs.bin layout");

static struct {
    void *file; const pair_rec *rec;
    uint32_t *job, jobs;
    _Atomic uint32_t next, missing; _Atomic int stop, left;
    HANDLE th[PAIRS_MAX_WORKERS]; int nth;
    uint64_t t0;
} g_pairs;

static void key_text(uint64_t k, char out[17]) { snprintf(out, 17, "%016llx", (unsigned long long)k); }
static const vks_shader *by_key(uint64_t k, VkShaderStageFlagBits stage, int *missing) {
    if (!k) return NULL;
    char key[17]; key_text(k, key);
    const vks_shader *s = vksh_by_key(key);
    if (!s || vksh_stage_bit(s) != stage) { *missing = 1; return NULL; }
    return s;
}
static unsigned __stdcall pairs_main(void *a) {
    (void)a;
    SetThreadDescription(GetCurrentThread(), L"vk pipeline parts");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (uint32_t i; !atomic_load(&g_pairs.stop) && (i = atomic_fetch_add(&g_pairs.next, 1)) < g_pairs.jobs;) {
        const pair_rec *r = &g_pairs.rec[g_pairs.job[i]]; int missing = 0;
        if (r->flags & PAIR_COMPUTE) {
            const vks_shader *cs = by_key(r->vs, VK_SHADER_STAGE_COMPUTE_BIT, &missing);
            if (cs) vkp_prepare_compute(cs);
        } else {
            const vks_shader *vs = by_key(r->vs, VK_SHADER_STAGE_VERTEX_BIT, &missing), *gs = by_key(r->gs, VK_SHADER_STAGE_GEOMETRY_BIT, &missing);
            const vks_shader *fs = by_key(r->fs, VK_SHADER_STAGE_FRAGMENT_BIT, &missing);
            if (!missing) vkp_prepare_parts(vs, gs, fs);
        }
        if (missing) atomic_fetch_add(&g_pairs.missing, 1);
    }
    if (atomic_fetch_sub(&g_pairs.left, 1) == 1 && !atomic_load(&g_pairs.stop)) {
        VKLOG("pipeline pairs: %u programs prepared in %.2f s, %u skipped (shaders not translated)", g_pairs.jobs - atomic_load(&g_pairs.missing),
              (now_ns() - g_pairs.t0) / 1e9, atomic_load(&g_pairs.missing));
        vkp_gpl_report();
    }
    return 0;
}

// The whole file, checked: every reference in range and every name terminated. NULL when it cannot be used
static void *pairs_read(const wchar_t *path) {
    FILE *f = _wfopen(path, L"rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = n > (long)sizeof(pairs_header) && n < 256 << 20 ? malloc((size_t)n) : NULL;
    int ok = d && fread(d, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    const pairs_header *h = (const void *)d;
    if (ok) {
        ok = !memcmp(h->magic, "OJ_PAIRS", 8) && h->version == PAIRS_VERSION;
        uint64_t names = sizeof *h + (uint64_t)h->records * sizeof(pair_rec) + (uint64_t)h->references * 2;
        ok = ok && names < (uint64_t)n && !d[n - 1];
        uint32_t found = 0;
        for (uint64_t i = names; ok && i < (uint64_t)n; i++) found += !d[i];
        ok = ok && found == h->sources;
        const pair_rec *r = (const void *)(h + 1); const uint16_t *ref = (const void *)(r + (ok ? h->records : 0));
        for (uint32_t i = 0; ok && i < h->records; i++) ok = (uint64_t)r[i].first + r[i].count <= h->references;
        for (uint32_t i = 0; ok && i < h->references; i++) ok = ref[i] < h->sources;
    }
    if (!ok) { VKLOG("pipeline pairs: %ls is damaged or from another version: ignored", path); free(d); return NULL; }
    return d;
}
static int wanted(const char *name, const char *list) {
    if (!strcmp(list, "all")) return 1;
    for (const char *p = list; *p;) {
        size_t n = strcspn(p, ",");
        if (n && !strncmp(name, p, n)) return 1;
        p += n; p += *p == ',';
    }
    return 0;
}
static void start(const char *fallback) {
    wchar_t path[MAX_PATH];
    if (!vkp_parts_on() || vkpl_file_path(path, MAX_PATH, L"pipeline-pairs.bin") || !(g_pairs.file = pairs_read(path))) return;
    const pairs_header *h = g_pairs.file; const pair_rec *rec = g_pairs.rec = (const void *)(h + 1);
    const uint16_t *ref = (const void *)(rec + h->records); const char *name = (const char *)(ref + h->references);
    // Outputs first, for every program: a shader built now may be drawn with a partner from another place later
    uint32_t added = 0;
    for (uint32_t i = 0; i < h->records; i++) if (rec[i].outputs && !(rec[i].flags & PAIR_COMPUTE)) {
        char key[17]; key_text(rec[i].vs, key); vksh_set_outputs(key, rec[i].outputs); added++;
    }
    const char *list = getenv("NXRT_VK_PAIRS"); if (!list || !*list) list = fallback;
    uint8_t *use = list ? calloc(h->sources, 1) : NULL; uint32_t sources = 0;
    for (uint32_t i = 0; use && i < h->sources; i++, name += strlen(name) + 1) sources += use[i] = (uint8_t)wanted(name, list);
    g_pairs.job = sources ? malloc(h->records * sizeof *g_pairs.job) : NULL;
    for (uint32_t i = 0; g_pairs.job && i < h->records; i++)
        for (uint32_t j = 0; j < rec[i].count; j++) if (use[ref[rec[i].first + j]]) { g_pairs.job[g_pairs.jobs++] = i; break; }
    free(use);
    VKLOG("pipeline pairs: %u programs listed, %u with extra vertex outputs; preparing %u from %u sources", h->records, added, g_pairs.jobs, sources);
    if (!g_pairs.jobs) return;
    SYSTEM_INFO si; GetSystemInfo(&si);
    const char *t = getenv("NXRT_VK_PAIRS_THREADS"); int n = t && atoi(t) > 0 ? atoi(t) : (int)si.dwNumberOfProcessors / 2;
    if (n < 1) n = 1;
    if (n > PAIRS_MAX_WORKERS) n = PAIRS_MAX_WORKERS;
    g_pairs.t0 = now_ns(); atomic_store(&g_pairs.left, n); g_pairs.nth = n;
    for (int i = 0; i < n; i++) if (!(g_pairs.th[i] = (HANDLE)_beginthreadex(NULL, 0, pairs_main, NULL, 0, NULL))) atomic_fetch_sub(&g_pairs.left, 1);
}
void vkpairs_start(void) { start(NULL); }
// Setup without a window: every listed program (or NXRT_VK_PAIRS'), into the pipeline cache. Returns how many were prepared
unsigned vkpairs_prepare(void) {
    start("all");
    for (int i = 0; i < g_pairs.nth; i++) if (g_pairs.th[i]) WaitForSingleObject(g_pairs.th[i], INFINITE);
    return g_pairs.jobs - atomic_load(&g_pairs.missing);
}
void vkpairs_stop(void) {
    atomic_store(&g_pairs.stop, 1);
    for (int i = 0; i < g_pairs.nth; i++) if (g_pairs.th[i]) { WaitForSingleObject(g_pairs.th[i], INFINITE); CloseHandle(g_pairs.th[i]); }
    free(g_pairs.file); free(g_pairs.job);
    memset(&g_pairs, 0, sizeof g_pairs);
}
