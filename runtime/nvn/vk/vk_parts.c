// OpenJamboree - see LICENSE.txt and NOTICE.txt.
// The pipeline parts setup built, on disk. One VkPipelineCache with all of them would be 0.5 GB that the driver keeps in memory for as long as the
// game runs, though a part is needed only while its pipeline is made. So they are stored in groups, each a cache of its own: the parts of programs
// that the same game files use. Play loads a group when it needs a part of it and lets go once the loading is over.
// parts-<device>.bin has the groups end to end; parts-<device>.idx says where each is and which parts it has. Both are only appended to, data
// first, so a run that is killed keeps the groups it finished.
// NVIDIA's driver compresses what it saves with a 2 MB dictionary that it trains as it goes and adds to every cache, so groups should not be much
// smaller. It takes a dictionary only from a cache that is loaded before the first pipeline is made: loaded later, every part of it is quietly
// compiled again (610.88). So the group written last, which has the dictionary, is loaded at once and stays, in setup too: a continued run then
// goes on with the same dictionary.
#include "vk_parts.h"
#include "vk_hmap.h"
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

void vk_device_key(char out[96]);

typedef struct { char magic[8], device[96]; } parts_header;
enum { REC_GROUP = 1, REC_PART = 2, KEEP = 12, IDLE_S = 5 };   // KEEP: groups that stay loaded while nobody uses them, for so many seconds
typedef struct { uint32_t kind, size; uint64_t off; uint32_t check, pad[3]; } rec_group;
typedef struct { uint32_t kind, group; vkparts_name name; uint64_t pad; } rec_part;   // the group's record came before
typedef union { uint32_t kind; rec_group g; rec_part p; } record;
_Static_assert(sizeof(parts_header) == 104 && sizeof(rec_group) == 32 && sizeof(rec_part) == 32 && sizeof(record) == 32, "parts-*.idx layout");
typedef struct { rec_group r; VkPipelineCache cache; int refs, loading, bad; uint64_t used; } group_t;
typedef struct { VkPipelineCache cache; vkparts_name *name; uint32_t n, cap, left; int used; } open_t;   // setup: a group being built; left: programs not built yet

static struct {
    HANDLE data, index, warm; _Atomic int stop, failed;
    SRWLOCK lk; CONDITION_VARIABLE loaded; vk_hmap map;   // map: name -> its group's number + 1
    group_t *grp; uint32_t n, cap; size_t records; uint64_t end;
    open_t *open; uint32_t nopen;
    uint32_t held, held_max; _Atomic uint32_t loads, load_us;
} P = {.lk = SRWLOCK_INIT, .loaded = CONDITION_VARIABLE_INIT};

static VkPipelineCache read_group(const rec_group *r);
static uint32_t check_of(const void *d, size_t n) { return (uint32_t)vk_hm_hash(d, (uint32_t)n); }
static int read_at(HANDLE h, uint64_t off, void *out, uint32_t n) {
    OVERLAPPED ov = {0}; DWORD got = 0; ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    return ReadFile(h, out, n, &got, &ov) && got == n;
}
static int write_at(HANDLE h, uint64_t off, const void *d, uint32_t n) {
    OVERLAPPED ov = {0}; DWORD put = 0; ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    return WriteFile(h, d, n, &put, &ov) && put == n;
}
static int note(const record *r, uint64_t file) {   // P.lk held, or nobody else is there yet. 0 for a record this code would not write
    if (r->kind == REC_GROUP) {
        if (!r->g.size || r->g.off > file || r->g.size > file - r->g.off) return 0;
        if (P.n == P.cap) { uint32_t c = P.cap ? P.cap * 2 : 256; group_t *g = realloc(P.grp, c * sizeof *g); if (!g) return 0; P.grp = g; P.cap = c; }
        P.grp[P.n++] = (group_t){.r = r->g};
        if (r->g.off + r->g.size > P.end) P.end = r->g.off + r->g.size;
    } else {
        if (r->kind != REC_PART || r->p.group >= P.n) return 0;
        vk_hm_put(&P.map, &r->p.name, (void *)(uintptr_t)(r->p.group + 1));
    }
    P.records++;
    return 1;
}
// Reads the file once from start to end at low priority, so that a hard disk does not seek for each part of the first board. It goes to Windows' file cache, which gives way
// to any program that wants the memory
static unsigned __stdcall warm_main(void *a) {
    (void)a;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    enum { STEP = 1 << 20 };
    void *b = malloc(STEP);
    for (uint64_t at = 0; b && at < P.end && !atomic_load(&P.stop); at += STEP) if (!read_at(P.data, at, b, P.end - at < STEP ? (uint32_t)(P.end - at) : STEP)) break;
    free(b);
    return 0;
}
int vkparts_open(const wchar_t *folder, int write) {
    wchar_t dp[MAX_PATH], ip[MAX_PATH];
    if (!folder[0] || (!write && !g_vk.f13.pipelineCreationCacheControl)) return -1;
    _snwprintf(dp, MAX_PATH, L"%ls\\parts-%04x-%04x.bin", folder, g_vk.props.vendorID, g_vk.props.deviceID);
    _snwprintf(ip, MAX_PATH, L"%ls\\parts-%04x-%04x.idx", folder, g_vk.props.vendorID, g_vk.props.deviceID);
    DWORD acc = GENERIC_READ | (write ? GENERIC_WRITE : 0), how = write ? OPEN_ALWAYS : OPEN_EXISTING;
    P.map.klen = sizeof(vkparts_name);
    P.data = CreateFileW(dp, acc, FILE_SHARE_READ, NULL, how, FILE_ATTRIBUTE_NORMAL, NULL);
    P.index = P.data == INVALID_HANDLE_VALUE ? INVALID_HANDLE_VALUE : CreateFileW(ip, acc, FILE_SHARE_READ, NULL, how, FILE_ATTRIBUTE_NORMAL, NULL);
    if (P.index == INVALID_HANDLE_VALUE) {
        if (P.data != INVALID_HANDLE_VALUE) CloseHandle(P.data);
        P.data = P.index = NULL;
        if (write) VKRED("pipeline parts: cannot write %ls", dp);
        return -1;
    }
    parts_header mine = {0}, h; memcpy(mine.magic, "OJPARTS1", 8); vk_device_key(mine.device);
    LARGE_INTEGER dn = {0}, in = {0}, z = {0}; GetFileSizeEx(P.data, &dn); GetFileSizeEx(P.index, &in);
    if (in.QuadPart >= (int64_t)sizeof h && read_at(P.index, 0, &h, sizeof h) && !memcmp(&h, &mine, sizeof h)) {
        size_t n = (size_t)(in.QuadPart - sizeof h) / sizeof(record); record *v = malloc((n + 1) * sizeof *v);
        if (v && (!n || read_at(P.index, sizeof h, v, (uint32_t)(n * sizeof *v)))) for (size_t i = 0; i < n && note(&v[i], (uint64_t)dn.QuadPart); i++) {}   // from a torn record on: made again
        free(v);
        if (write) { z.QuadPart = (int64_t)(sizeof h + P.records * sizeof(record)); SetFilePointerEx(P.index, z, NULL, FILE_BEGIN); SetEndOfFile(P.index); }
    } else if (write) {   // new, or from another device, driver or version
        SetFilePointerEx(P.data, z, NULL, FILE_BEGIN); SetEndOfFile(P.data); SetFilePointerEx(P.index, z, NULL, FILE_BEGIN); SetEndOfFile(P.index);
        if (!write_at(P.index, 0, &mine, sizeof mine)) atomic_store(&P.failed, 1);
    } else VKLOG("pipeline parts: %ls is from another device, driver or version: not used", ip);
    if (!write && !P.map.n) { vkparts_close(); return -1; }
    VKLOG("pipeline parts prepared by setup: %u in %u groups, %llu MB on disk", P.map.n, P.n, (unsigned long long)(P.end >> 20));
    if (P.n) { group_t *last = &P.grp[P.n - 1]; if ((last->cache = read_group(&last->r))) { last->refs = 1; P.held++; } }   // see above
    if (!write) P.warm = (HANDLE)_beginthreadex(NULL, 0, warm_main, NULL, 0, NULL);
    g_vk.parts = write ? 2 : 1;
    return 0;
}
void vkparts_close(void) {
    if (P.warm) { atomic_store(&P.stop, 1); WaitForSingleObject(P.warm, INFINITE); CloseHandle(P.warm); }
    if (P.data) { CloseHandle(P.data); CloseHandle(P.index); }
    for (uint32_t i = 0; i < P.n; i++) if (P.grp[i].cache) vkDestroyPipelineCache(g_vk.dev, P.grp[i].cache, NULL);
    for (uint32_t i = 0; i < P.nopen; i++) { if (P.open[i].cache) vkDestroyPipelineCache(g_vk.dev, P.open[i].cache, NULL); free(P.open[i].name); }
    free(P.grp); free(P.open); vk_hm_free(&P.map);
    P.data = P.index = P.warm = NULL; P.grp = NULL; P.open = NULL; P.n = P.cap = P.nopen = P.held = 0; P.records = 0; P.end = 0; atomic_store(&P.stop, 0);
    g_vk.parts = 0;
}
int vkparts_has(vkparts_name name) { AcquireSRWLockShared(&P.lk); int r = vk_hm_get(&P.map, &name) != NULL; ReleaseSRWLockShared(&P.lk); return r; }

static VkPipelineCache make_cache(const void *d, size_t n) {
    VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, NULL, 0, n, d}; VkPipelineCache c = VK_NULL_HANDLE;
    return vkCreatePipelineCache(g_vk.dev, &ci, NULL, &c) == VK_SUCCESS ? c : VK_NULL_HANDLE;
}

static VkPipelineCache read_group(const rec_group *r) {
    void *d = malloc(r->size); VkPipelineCache c = VK_NULL_HANDLE;
    if (d && read_at(P.data, r->off, d, r->size) && check_of(d, r->size) == r->check) c = make_cache(d, r->size);
    free(d);
    return c;
}

// ---------- Play ----------
static int drop_oldest(uint64_t before) {   // P.lk held: one group nobody uses, last used before that time
    group_t *o = NULL;
    for (uint32_t i = 0; i < P.n; i++) { group_t *g = &P.grp[i]; if (g->cache && !g->refs && g->used < before && (!o || g->used < o->used)) o = g; }
    if (!o) return 0;
    vkDestroyPipelineCache(g_vk.dev, o->cache, NULL); o->cache = VK_NULL_HANDLE; P.held--;
    return 1;
}
VkPipelineCache vkparts_get(vkparts_name name, int wait, uint32_t *group) {
    uint32_t at = (uint32_t)(uintptr_t)vk_hm_get(&P.map, &name); if (!at) return VK_NULL_HANDLE;   // the map and the number of groups do not change in play
    group_t *g = &P.grp[*group = at - 1]; VkPipelineCache c = VK_NULL_HANDLE;
    AcquireSRWLockExclusive(&P.lk);
    while (g->loading && wait) SleepConditionVariableSRW(&P.loaded, &P.lk, INFINITE, 0);
    if (!g->cache && !g->bad && !g->loading && wait) {
        g->loading = 1;
        ReleaseSRWLockExclusive(&P.lk);
        uint64_t t0 = now_ns(); c = read_group(&g->r);
        if (!c) VKLOG("pipeline parts: group %u could not be read; its parts are compiled again", at - 1);
        atomic_fetch_add(&P.loads, 1); atomic_fetch_add(&P.load_us, (uint32_t)((now_ns() - t0) / 1000));
        AcquireSRWLockExclusive(&P.lk);
        g->loading = 0; g->cache = c; g->bad = !c;
        if (c && ++P.held > P.held_max) P.held_max = P.held;
        WakeAllConditionVariable(&P.loaded);
    }
    if ((c = g->cache)) { g->refs++; g->used = now_ns(); }
    while (P.held > KEEP && drop_oldest(~0ull)) {}
    ReleaseSRWLockExclusive(&P.lk);
    return c;
}
void vkparts_release(uint32_t group) { AcquireSRWLockExclusive(&P.lk); P.grp[group].refs--; ReleaseSRWLockExclusive(&P.lk); }
void vkparts_tick(void) {
    static uint32_t tick; if (g_vk.parts != 1 || ++tick % 30) return;
    AcquireSRWLockExclusive(&P.lk); if (P.held) drop_oldest(now_ns() - IDLE_S * 1000000000ull); ReleaseSRWLockExclusive(&P.lk);
}
void vkparts_log(void) {
    if (g_vk.parts == 1) VKLOG("pipeline part groups: %u loads so far, %.0f ms in all; %u held now, %u at most", atomic_load(&P.loads), atomic_load(&P.load_us) / 1e3, P.held, P.held_max);
}

// ---------- Setup ----------
static __thread uint32_t t_group;   // + 1
static void write_group(open_t *o) {   // P.lk not held; nobody builds in this group any more
    size_t n = 0; void *d = NULL;
    if (o->n && vkGetPipelineCacheData(g_vk.dev, o->cache, &n, NULL) == VK_SUCCESS && n && n < 1u << 30 && (d = malloc(n)) && vkGetPipelineCacheData(g_vk.dev, o->cache, &n, d) == VK_SUCCESS) {
        record *v = calloc(o->n + 1, sizeof *v);
        AcquireSRWLockExclusive(&P.lk);
        int ok = v != NULL;
        if (ok) {
            v[0].g = (rec_group){REC_GROUP, (uint32_t)n, P.end, check_of(d, n)};
            for (uint32_t i = 0; i < o->n; i++) v[i + 1].p = (rec_part){REC_PART, P.n, o->name[i]};
            ok = write_at(P.data, P.end, d, (uint32_t)n) && write_at(P.index, sizeof(parts_header) + P.records * sizeof *v, v, (o->n + 1) * (uint32_t)sizeof *v);
            for (uint32_t i = 0; ok && i <= o->n; i++) ok = note(&v[i], ~0ull);
        }
        if (!ok) atomic_store(&P.failed, 1);
        ReleaseSRWLockExclusive(&P.lk);
        free(v);
    } else if (o->n) atomic_store(&P.failed, 1);
    free(d);
    vkDestroyPipelineCache(g_vk.dev, o->cache, NULL); free(o->name);
    o->cache = VK_NULL_HANDLE; o->name = NULL; o->n = o->cap = 0;
}
void vkparts_enter(uint32_t group, uint32_t programs) {
    AcquireSRWLockExclusive(&P.lk);
    if (group >= P.nopen) {
        open_t *v = realloc(P.open, (group + 16) * sizeof *v);
        if (v) { memset(v + P.nopen, 0, (group + 16 - P.nopen) * sizeof *v); P.open = v; P.nopen = group + 16; }
    }
    if (group < P.nopen) { open_t *o = &P.open[group]; if (!o->used) { o->used = 1; o->left = programs; o->cache = make_cache(NULL, 0); } t_group = group + 1; }
    ReleaseSRWLockExclusive(&P.lk);
}
VkPipelineCache vkparts_cache(void) {
    if (!t_group) return VK_NULL_HANDLE;
    AcquireSRWLockShared(&P.lk); VkPipelineCache c = P.open[t_group - 1].cache; ReleaseSRWLockShared(&P.lk);
    return c;
}
void vkparts_add(vkparts_name name) {
    if (!t_group) return;
    AcquireSRWLockExclusive(&P.lk);
    open_t *o = &P.open[t_group - 1];
    if (o->n == o->cap) { uint32_t c = o->cap ? o->cap * 2 : 256; vkparts_name *v = realloc(o->name, c * sizeof *v); if (v) { o->name = v; o->cap = c; } }
    if (o->n < o->cap) o->name[o->n++] = name;
    ReleaseSRWLockExclusive(&P.lk);
}
void vkparts_leave(void) {
    if (!t_group) return;
    open_t done = {0};
    AcquireSRWLockExclusive(&P.lk);
    open_t *o = &P.open[t_group - 1]; if (!--o->left) { done = *o; o->cache = VK_NULL_HANDLE; o->name = NULL; o->n = o->cap = 0; }
    ReleaseSRWLockExclusive(&P.lk);
    t_group = 0;
    if (done.cache) write_group(&done);
}
int vkparts_flush(int all) {
    for (uint32_t i = 0; all && i < P.nopen; i++) if (P.open[i].cache) write_group(&P.open[i]);   // the workers are gone
    return P.data && FlushFileBuffers(P.data) && FlushFileBuffers(P.index) && !atomic_load(&P.failed) ? 0 : -1;
}
