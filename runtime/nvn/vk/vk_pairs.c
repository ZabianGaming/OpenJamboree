// OpenJamboree - see LICENSE.txt and NOTICE.txt.
// The game's own list of shader programs (pipeline-pairs.bin beside the driver cache, written by tools/nxshader/nxs_pairs.py): with NXRT_VK_GPL=1
// the shader parts of its programs are built on worker threads before the game draws them. The design follows mkw-recomp's
// runtime/gfx/vk/pipe/vk_pipe_pairs.c (MIT, docs/MKW_RECOMP_STUDY.md). The code is this project's own.
// Setup builds the parts of every program into parts-<gpu>.bin without a window (vkpairs_prepare, Jamboree.exe --prepare-vulkan-parts), with
// mkw-recomp's safety limits: a stall timeout, a list of programs that crashed or hung this driver, and a floor for free RAM.
// In play, the programs of the executable are loaded at the start and those of each archive when the game first reads it: a board's archive opens a second
// or more before its first draw. mkw-recomp loads everything before the game starts; this game has twice as many programs.
// NXRT_VK_PAIRS names other sources to load at the start: "all", or comma-separated beginnings of their names ("exefs/main,chara~,bd~bd04"). "off" loads
// none, then or later. NXRT_VK_PAIRS_THREADS sets the workers (default: half the logical processors, at most 8 in play).
#include "vk_pipe.h"
#include "vk_parts.h"
#include <process.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

void vkpairs_stop(void);
void vkp_parts_reset(void);
void vksh_reset(void);
void nxs_reset(void);

#define PAIRS_VERSION 2
#define PAIR_COMPUTE 1u
#define EXECUTABLE "exefs/main"
#define PAIRS_MAX_WORKERS 64
typedef struct { char magic[8]; uint32_t version, records, references, sources; } pairs_header;
typedef struct { uint64_t vs, gs, fs; uint32_t flags, outputs, first, count; } pair_rec;
_Static_assert(sizeof(pairs_header) == 24 && sizeof(pair_rec) == 40, "pipeline-pairs.bin layout");

static struct {
    void *file; const pair_rec *rec;
    uint32_t *job, jobs, limit;   // limit: the end of the batch being built
    _Atomic uint32_t next, missing, done; _Atomic int stop, left;
    _Atomic uint64_t *mark;       // setup: the program each worker is building, in a mapped file that outlives a crash
    HANDLE th[PAIRS_MAX_WORKERS]; int nth;
} g_pairs;

static void key_text(uint64_t k, char out[17]) { snprintf(out, 17, "%016llx", (unsigned long long)k); }
static const vks_shader *by_key(uint64_t k, VkShaderStageFlagBits stage, int *missing) {
    if (!k) return NULL;
    char key[17]; key_text(k, key);
    const vks_shader *s = vksh_by_key(key);
    if (!s || vksh_stage_bit(s) != stage) { *missing = 1; return NULL; }
    return s;
}
// Programs this driver crashed or hung on. parts-inflight.bin has what each worker was building when a run ended early; setup adds those to
// parts-skip.txt. One line makes a program a suspect: the next run builds the suspects first and one at a time, and clears the innocent ones. Two lines
// keep it out.
// Both files begin with the device and driver they are about
static uint64_t program_id(const pair_rec *r) {
    uint64_t h = 1469598103934665603ull; const uint64_t k[3] = {r->vs, r->gs, r->fs};
    for (int i = 0; i < 3; i++) h = (h ^ k[i]) * 0x9E3779B97F4A7C15ull, h ^= h >> 29;
    return h ? h : 1;
}
void vk_device_key(char out[96]) {   // what the prepared parts depend on
    int n = snprintf(out, 96, "%04x-%04x-%08x-", g_vk.props.vendorID, g_vk.props.deviceID, g_vk.props.driverVersion);
    for (int i = 0; i < VK_UUID_SIZE; i++) n += snprintf(out + n, 96 - (size_t)n, "%02x", g_vk.props.pipelineCacheUUID[i]);
}
static struct { uint64_t id; int n; } *g_skip; static int g_nskip;
static void skip_add(uint64_t id) {
    for (int i = 0; i < g_nskip; i++) if (g_skip[i].id == id) { g_skip[i].n++; return; }
    void *p = realloc(g_skip, (size_t)(g_nskip + 1) * sizeof *g_skip); if (!p) return;
    g_skip = p; g_skip[g_nskip].id = id; g_skip[g_nskip++].n = 1;
}
static int strikes(uint64_t id) { for (int i = 0; i < g_nskip; i++) if (g_skip[i].id == id) return g_skip[i].n; return 0; }
static void skip_read(void) {
    wchar_t path[MAX_PATH]; char line[128], key[96]; vk_device_key(key);
    FILE *f = vkpl_file_path(path, MAX_PATH, L"parts-skip.txt") ? NULL : _wfopen(path, L"rb"); if (!f) return;
    if (fgets(line, sizeof line, f) && !strncmp(line, key, strlen(key))) while (fgets(line, sizeof line, f)) { uint64_t id = strtoull(line, NULL, 16); if (id) skip_add(id); }
    fclose(f);
}
static void skip_write(void) {
    wchar_t path[MAX_PATH]; char key[96]; vk_device_key(key);
    FILE *f = vkpl_file_path(path, MAX_PATH, L"parts-skip.txt") ? NULL : _wfopen(path, L"wb"); if (!f) return;
    fprintf(f, "%s\n", key);
    for (int i = 0; i < g_nskip; i++) for (int j = 0; j < g_skip[i].n && j < 2; j++) fprintf(f, "%016llx\n", (unsigned long long)g_skip[i].id);
    fclose(f);
}
#ifdef _WIN32   // setup runs on Windows only
typedef struct { char key[96]; _Atomic uint64_t slot[PAIRS_MAX_WORKERS]; } inflight;
static inflight *inflight_open(void) {   // the marks a crashed or killed run left count as one strike each
    wchar_t path[MAX_PATH]; if (vkpl_file_path(path, MAX_PATH, L"parts-inflight.bin")) return NULL;
    HANDLE f = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    HANDLE m = CreateFileMappingW(f, NULL, PAGE_READWRITE, 0, sizeof(inflight), NULL);
    inflight *v = m ? MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(inflight)) : NULL;
    if (m) CloseHandle(m);
    CloseHandle(f);
    if (!v) return NULL;
    char key[96] = ""; vk_device_key(key); int found = 0;
    if (!strncmp(v->key, key, sizeof key)) for (int i = 0; i < PAIRS_MAX_WORKERS; i++) { uint64_t id = v->slot[i]; if (id) { skip_add(id); found++; } }
    memset(v, 0, sizeof *v); memcpy(v->key, key, sizeof key);
    if (found) { skip_write(); VKLOG("pipeline parts: the last run ended while it was building %d programs", found); }
    return v;
}
static void test_fault(uint32_t job) {   // NXRT_VK_PARTS_FAULT=crash:<program> or hang:<program>, to test the limits
    static int kind = -1; static uint32_t at;
    if (kind < 0) { const char *e = getenv("NXRT_VK_PARTS_FAULT"); kind = !e ? 0 : !strncmp(e, "crash:", 6) ? 1 : !strncmp(e, "hang:", 5) ? 2 : 0; if (kind) at = (uint32_t)strtoul(strchr(e, ':') + 1, NULL, 10); }
    if (!kind || job != at) return;
    if (kind == 1) TerminateProcess(GetCurrentProcess(), 0xC0000005);
    Sleep(INFINITE);
}
#else
static void test_fault(uint32_t job) { (void)job; }
#endif
static int build_one(uint32_t record) {   // 0 when a shader is missing
    const pair_rec *r = &g_pairs.rec[record]; int missing = 0;
    if (r->flags & PAIR_COMPUTE) {
        const vks_shader *cs = by_key(r->vs, VK_SHADER_STAGE_COMPUTE_BIT, &missing);
        if (cs) vkp_prepare_compute(cs);
    } else {
        const vks_shader *vs = by_key(r->vs, VK_SHADER_STAGE_VERTEX_BIT, &missing), *gs = by_key(r->gs, VK_SHADER_STAGE_GEOMETRY_BIT, &missing);
        const vks_shader *fs = by_key(r->fs, VK_SHADER_STAGE_FRAGMENT_BIT, &missing);
        if (!missing) vkp_prepare_parts(vs, gs, fs);
    }
    return !missing;
}
static unsigned __stdcall pairs_main(void *a) {   // setup's workers
    int slot = (int)(intptr_t)a;
    SetThreadDescription(GetCurrentThread(), L"vk pipeline parts");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (uint32_t i; !atomic_load(&g_pairs.stop) && (i = atomic_fetch_add(&g_pairs.next, 1)) < g_pairs.limit;) {
        uint64_t id = program_id(&g_pairs.rec[g_pairs.job[i]]);
        uint32_t group = i / VKPARTS_GROUP, first = group * VKPARTS_GROUP;
        vkparts_enter(group, g_pairs.jobs - first < VKPARTS_GROUP ? g_pairs.jobs - first : VKPARTS_GROUP);
        if (g_nskip && strikes(id) >= 2) { vkparts_leave(); atomic_fetch_add(&g_pairs.missing, 1); atomic_fetch_add(&g_pairs.done, 1); continue; }
        if (g_pairs.mark) { atomic_store(&g_pairs.mark[slot], id); test_fault(g_pairs.job[i]); }
        if (!build_one(g_pairs.job[i])) atomic_fetch_add(&g_pairs.missing, 1);
        vkparts_leave();
        if (g_pairs.mark) atomic_store(&g_pairs.mark[slot], 0);
        atomic_fetch_add(&g_pairs.done, 1);
    }
    atomic_fetch_sub(&g_pairs.left, 1);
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
// Reads the list and tells the shaders their outputs. Before any pipeline key is taken. 1 when there is a list to use
int vkpairs_load(void) {
    wchar_t path[MAX_PATH];
    if (g_pairs.file || vkpl_file_path(path, MAX_PATH, L"pipeline-pairs.bin") || !(g_pairs.file = pairs_read(path))) return g_pairs.file != NULL;
    const pairs_header *h = g_pairs.file; const pair_rec *rec = g_pairs.rec = (const void *)(h + 1);
    // Outputs for every program: a shader built now may be drawn with a partner from another place later
    uint32_t added = 0;
    for (uint32_t i = 0; i < h->records; i++) if (rec[i].outputs && !(rec[i].flags & PAIR_COMPUTE)) {
        char key[17]; key_text(rec[i].vs, key); vksh_set_outputs(key, rec[i].outputs); added++;
    }
    VKLOG("pipeline pairs: %u programs listed, %u with extra vertex outputs", h->records, added);
    return 1;
}
static uint8_t *g_queued;   // by record: in the queue or past it
static uint32_t choose(const char *list, int exact) {   // queues every program of the sources that list names, once each. exact: list is one whole name
    const pairs_header *h = g_pairs.file; const pair_rec *rec = g_pairs.rec;
    const uint16_t *ref = (const void *)(rec + h->records); const char *name = (const char *)(ref + h->references);
    if (!g_pairs.job && !(g_pairs.job = malloc(h->records * sizeof *g_pairs.job))) return 0;
    if (!g_queued && !(g_queued = calloc(h->records, 1))) return 0;
    uint8_t *use = calloc(h->sources, 1); uint32_t sources = 0, before = g_pairs.jobs;
    for (uint32_t i = 0; use && i < h->sources; i++, name += strlen(name) + 1) sources += use[i] = (uint8_t)(exact ? !strcmp(name, list) : wanted(name, list));
    for (uint32_t i = 0; sources && i < h->records; i++) if (!g_queued[i])
        for (uint32_t j = 0; j < rec[i].count; j++) if (use[ref[rec[i].first + j]]) { g_queued[i] = 1; g_pairs.job[g_pairs.jobs++] = i; break; }
    free(use);
    return g_pairs.jobs - before;
}
// Setup builds in the order of the game's files, so that a group of parts (vk_parts.c) is mostly one place of the game: by the last file that uses a
// program, since the first is often one that everything shares
static uint32_t last_source(uint32_t record) {
    const pairs_header *h = g_pairs.file; const uint16_t *ref = (const void *)(g_pairs.rec + h->records); const pair_rec *r = &g_pairs.rec[record];
    uint32_t m = 0; for (uint32_t j = 0; j < r->count; j++) if (ref[r->first + j] > m) m = ref[r->first + j];
    return m;
}
static int by_source(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; const pair_rec *p = &g_pairs.rec[x], *q = &g_pairs.rec[y];
    if (p->count != q->count && (p->count > 8 || q->count > 8)) return p->count > q->count ? -1 : 1;   // the widely shared ones together, first
    uint32_t s = last_source(x), t = last_source(y);
    return s != t ? (s < t ? -1 : 1) : x < y ? -1 : x > y;
}
static int workers(void) {
#ifdef _WIN32
    SYSTEM_INFO si; GetSystemInfo(&si); int cpus = (int)si.dwNumberOfProcessors;
#else
    int cpus = (int)sysconf(_SC_NPROCESSORS_ONLN);
#endif
    const char *t = getenv("NXRT_VK_PAIRS_THREADS"); int n = t && atoi(t) > 0 ? atoi(t) : g_pairs.mark ? cpus - 1 : cpus / 2 > 8 ? 8 : cpus / 2;
    return n < 1 ? 1 : n > PAIRS_MAX_WORKERS ? PAIRS_MAX_WORKERS : n;
}
static void launch(uint32_t limit, int n) {
    g_pairs.limit = limit; atomic_store(&g_pairs.left, n); g_pairs.nth = n;
    for (int i = 0; i < n; i++) if (!(g_pairs.th[i] = (HANDLE)_beginthreadex(NULL, 0, pairs_main, (void *)(intptr_t)i, 0, NULL))) atomic_fetch_sub(&g_pairs.left, 1);
}
static void join(void) {
    for (int i = 0; i < g_pairs.nth; i++) if (g_pairs.th[i]) { WaitForSingleObject(g_pairs.th[i], INFINITE); CloseHandle(g_pairs.th[i]); g_pairs.th[i] = NULL; }
    g_pairs.nth = 0;
}
// Play's workers sleep until the game reads an archive
static struct { SRWLOCK lk; CONDITION_VARIABLE wake; int on, off, busy; uint32_t at, first; uint64_t since; char early[128][64]; int nearly; } g_live;
static unsigned __stdcall live_main(void *a) {
    (void)a;
    SetThreadDescription(GetCurrentThread(), L"vk pipeline parts");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    AcquireSRWLockExclusive(&g_live.lk);
    for (;;) {
        while (!atomic_load(&g_pairs.stop) && g_live.at == g_pairs.jobs) SleepConditionVariableSRW(&g_live.wake, &g_live.lk, INFINITE, 0);
        if (atomic_load(&g_pairs.stop)) break;
        uint32_t record = g_pairs.job[g_live.at++]; g_live.busy++;
        ReleaseSRWLockExclusive(&g_live.lk);
        if ((g_nskip && strikes(program_id(&g_pairs.rec[record])) >= 2) || !build_one(record)) atomic_fetch_add(&g_pairs.missing, 1);
        AcquireSRWLockExclusive(&g_live.lk);
        if (!--g_live.busy && g_live.at == g_pairs.jobs) {
            VKLOG("pipeline pairs: %u programs ready %.0f ms after they were asked for (%u in all, %u of them not translated or on this driver's skip list)", g_pairs.jobs - g_live.first,
                  (now_ns() - g_live.since) / 1e6, g_pairs.jobs, atomic_load(&g_pairs.missing));
            g_live.first = g_pairs.jobs;
        }
    }
    ReleaseSRWLockExclusive(&g_live.lk);
    return 0;
}
static void want_l(const char *list, int exact) {   // g_live.lk held
    if (g_live.at == g_pairs.jobs && !g_live.busy) g_live.since = now_ns();
    uint32_t n = choose(list, exact);
    if (n) { VKLOG("pipeline pairs: loading %u programs of %s", n, list); WakeAllConditionVariable(&g_live.wake); }
}
void vkpairs_open(const char *archive) {   // the game reads this file of romfs/Archive for the first time. Any thread, also before the renderer is up
    AcquireSRWLockExclusive(&g_live.lk);
    if (g_live.on) want_l(archive, 1);
    else if (!g_live.off && g_live.nearly < 128 && strlen(archive) < 64) strcpy(g_live.early[g_live.nearly++], archive);
    ReleaseSRWLockExclusive(&g_live.lk);
}
void vkpairs_start(void) {
    const char *list = getenv("NXRT_VK_PAIRS"); if (!list || !*list) list = EXECUTABLE;
    AcquireSRWLockExclusive(&g_live.lk);
    g_live.off = !vkp_parts_on() || !strcmp(list, "off") || !vkpairs_load();
    if (!g_live.off) {
        skip_read();
        g_live.on = 1;
        want_l(list, 0);
        for (int i = 0; i < g_live.nearly; i++) want_l(g_live.early[i], 1);
        g_pairs.nth = workers();
        for (int i = 0; i < g_pairs.nth; i++) g_pairs.th[i] = (HANDLE)_beginthreadex(NULL, 0, live_main, NULL, 0, NULL);
    }
    ReleaseSRWLockExclusive(&g_live.lk);
}

#ifdef _WIN32
static uint64_t env_or(const char *name, uint64_t otherwise) { const char *e = getenv(name); return e && *e ? strtoull(e, NULL, 10) : otherwise; }
// Setup, without a window: the parts of every listed program into this device's parts file. Progress on stdout. Works in batches and lets go of
// everything between them, because the whole set takes 9 GB. Saves as it goes, so a cancelled run continues where it was.
// 0 done, 2 stopped for low RAM, 3 stopped because the driver hung, 1 nothing could be done
int vkpairs_prepare(void) {
    enum { BATCH = 1024 };
    if (!vkp_parts_on() || !vkpairs_load()) { VKRED("pipeline parts: no usable pipeline-pairs.bin, or no pipeline libraries on this device"); return 1; }
    skip_read();
    inflight *marks = inflight_open();
    static _Atomic uint64_t none[PAIRS_MAX_WORKERS];
    g_pairs.mark = marks ? marks->slot : none;
    const char *list = getenv("NXRT_VK_PAIRS");
    if (!choose(list && *list ? list : "all", 0)) return 1;
    VKLOG("pipeline parts: preparing %u programs", g_pairs.jobs);
    qsort(g_pairs.job, g_pairs.jobs, sizeof *g_pairs.job, by_source);
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    uint64_t total = ms.ullTotalPhys >> 20, floor_mb = env_or("NXRT_VK_RAM_FLOOR_MB", total / 16 > 1024 ? total / 16 : 1024), stall_ns = env_or("NXRT_VK_STALL_S", 300) * 1000000000ull;
    uint64_t t0 = now_ns(), saved = t0, moved = t0; uint32_t last = 0; int shown = -1, low = 0;
    uint32_t suspects = 0;   // to the front of the list
    for (uint32_t i = 0; g_nskip && i < g_pairs.jobs; i++) if (strikes(program_id(&g_pairs.rec[g_pairs.job[i]])) == 1) {
        uint32_t j = g_pairs.job[i]; g_pairs.job[i] = g_pairs.job[suspects]; g_pairs.job[suspects++] = j;
    }
    for (uint32_t at = 0, end; at < g_pairs.jobs && !low; at = end) {
        end = at < suspects ? suspects : at + BATCH < g_pairs.jobs ? at + BATCH : g_pairs.jobs;
        atomic_store(&g_pairs.next, at);
        launch(end, at < suspects ? 1 : workers());
        while (atomic_load(&g_pairs.left)) {
            Sleep(20);
            uint32_t done = atomic_load(&g_pairs.done); uint64_t now = now_ns();
            if (done != last) { last = done; moved = now; }
            int pct = (int)(done * 200ull / g_pairs.jobs);
            if (pct != shown) { shown = pct; printf("progress %.3f Preparing graphics for this PC (%u of %u)\n", done / (double)g_pairs.jobs, done, g_pairs.jobs); fflush(stdout); }
            if (now - moved > stall_ns) {   // threads inside the driver cannot be stopped: keep what is done and leave
                int n = 0;
                for (int i = 0; i < PAIRS_MAX_WORKERS; i++) { uint64_t id = atomic_load(&g_pairs.mark[i]); if (id) { skip_add(id); skip_add(id); atomic_store(&g_pairs.mark[i], 0); n++; } }
                skip_write(); vkparts_flush(0);
                printf("pipeline parts: the graphics driver stopped answering on %d programs; they will be skipped\n", n); fflush(stdout);
                TerminateProcess(GetCurrentProcess(), 3);
            }
            if (now - saved > 20000000000ull) { saved = now; vkparts_flush(0); }
            if (!low && GlobalMemoryStatusEx(&ms) && (ms.ullAvailPhys >> 20) < floor_mb) { low = 1; atomic_store(&g_pairs.next, g_pairs.jobs); }
        }
        join();
        vkp_parts_reset(); vksh_reset(); nxs_reset();
        if (at < suspects && !low) { for (int i = 0; i < g_nskip; i++) if (g_skip[i].n == 1) g_skip[i].n = 0; skip_write(); }
    }
    if (marks) memset((void *)marks->slot, 0, sizeof marks->slot);
    uint32_t done = atomic_load(&g_pairs.done), skip = atomic_load(&g_pairs.missing);
    printf("pipeline parts: %u of %u programs prepared in %.1f s, %u skipped%s\n", done - skip, g_pairs.jobs, (now_ns() - t0) / 1e9, skip, low ? "; stopped because memory ran low" : ""); fflush(stdout);
    return low ? 2 : done > skip ? 0 : 1;
}
#else
int vkpairs_prepare(void) { return 1; }
#endif
void vkpairs_stop(void) {
    AcquireSRWLockExclusive(&g_live.lk); atomic_store(&g_pairs.stop, 1); g_live.on = 0; g_live.off = 1; ReleaseSRWLockExclusive(&g_live.lk);
    WakeAllConditionVariable(&g_live.wake);
    join();
    free(g_pairs.file); free(g_pairs.job); free(g_skip); free(g_queued); g_skip = NULL; g_nskip = 0; g_queued = NULL;
    memset(&g_pairs, 0, sizeof g_pairs);
}
