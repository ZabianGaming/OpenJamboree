// The run-time side of nxshader (nxs_rt.h).
#include "nxs_rt.h"
#include "dm.h"
size_t tinfl_decompress_mem_to_mem(void *out, size_t out_size, const void *in, size_t in_size, int flags);   // nxs_inflate.c
#ifdef _WIN32
#include <process.h>
#endif
#include <stdatomic.h>
#include <wchar.h>

static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static int g_on;
static char g_cache[1024], g_dump[1024], g_tool[2048], g_build[1024];
static nxs_counts g_n;
static SRWLOCK g_lk = SRWLOCK_INIT;
static int g_time_reads;
static _Atomic uint64_t g_cache_read_ns;
#ifdef _WIN32
static HANDLE g_prefetch;
static _Atomic int g_prefetch_stop;
static uint64_t g_prefetch_generation;   // g_lk held
#endif

static void wpath(const char *u8, wchar_t *w, int n) { if (!MultiByteToWideChar(CP_UTF8, 0, u8, -1, w, n)) w[0] = 0; }
static FILE *ufopen(const char *path, const wchar_t *mode) { wchar_t w[1100]; wpath(path, w, 1100); return _wfopen(w, mode); }
static int isdir(const char *path) { wchar_t w[1100]; wpath(path, w, 1100); DWORD a = GetFileAttributesW(w); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static int isfile(const char *path) { wchar_t w[1100]; wpath(path, w, 1100); DWORD a = GetFileAttributesW(w); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static void mkdirs(const char *path) { wchar_t w[1100]; wpath(path, w, 1100); for (wchar_t *p = w + 3; *p; p++) if (*p == L'\\' || *p == L'/') { wchar_t c = *p; *p = 0; CreateDirectoryW(w, NULL); *p = c; } CreateDirectoryW(w, NULL); }
static char *slurp(const char *path, size_t *n, int nul, size_t limit) {
    FILE *f = ufopen(path, L"rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = len >= 0 && (size_t)len < limit ? malloc((size_t)len + 1) : NULL;
    if (b && fread(b, 1, (size_t)len, f) != (size_t)len) { free(b); b = NULL; }
    fclose(f);
    if (b) { if (nul) b[len] = 0; *n = (size_t)len; }
    return b;
}

static void pack_open(void);
static BOOL CALLBACK init_once(PINIT_ONCE o, PVOID a, PVOID *c) {
    (void)o; (void)a; (void)c;
    const char *e = getenv("NXRT_SHADER_CACHE");
    const char *phases = getenv("NXRT_VK_PHASES");
    g_time_reads = phases && atoi(phases) > 0;
    char repo[1024] = "";
    {   // the executable lives in <repo>/build/<tree>/bin
        wchar_t w[1024]; DWORD n = GetModuleFileNameW(NULL, w, 1024);
        if (n && n < 1024 && WideCharToMultiByte(CP_UTF8, 0, w, -1, repo, sizeof repo, NULL, NULL)) {
            for (int up = 0; up < 4; up++) { char *s = strrchr(repo, '\\'); if (s) *s = 0; }
        }
    }
    if (e && *e) snprintf(g_cache, sizeof g_cache, "%s", e);
    else if (*repo) snprintf(g_cache, sizeof g_cache, "%s\\_local\\nxshader\\cache", repo);
    const char *d = getenv("NXRT_SHADER_DUMP"); snprintf(g_dump, sizeof g_dump, "%s", d && *d ? d : "");
    if (!*g_dump) snprintf(g_dump, sizeof g_dump, "%s\\dumps", g_cache);
    const char *b = getenv("NXRT_SHADER_BUILD"); snprintf(g_build, sizeof g_build, "%s", b ? b : "");
    const char *t = getenv("NXRT_SHADER_TOOL");
    char tool_py[1100]; snprintf(tool_py, sizeof tool_py, "%s\\src\\nxshader\\nxshader.py", repo);
    if (t && *t) snprintf(g_tool, sizeof g_tool, "%s", strcmp(t, "off") ? t : "");
    else if (*repo && isfile(tool_py)) snprintf(g_tool, sizeof g_tool, "py -3 -I \"%s\" --cache \"%s\"", tool_py, g_cache);
    if (*g_cache && getenv("SWR_NXS_LIVE")) mkdirs(g_cache);   // SWR: the live translator (nvn_hook.c) fills it while the game runs
    g_on = *g_cache && isdir(g_cache);
    if (g_on) LOG("[nxs] shader cache %s; dumps to %s; on-demand translation %s", g_cache, g_dump, *g_tool ? g_tool : "off (NXRT_SHADER_TOOL)");
    if (g_on) pack_open();
    return TRUE;
}
static void init(void) { InitOnceExecuteOnce(&g_once, init_once, NULL, NULL); }
int nxs_rt_enabled(void) { init(); return g_on; }
const char *nxs_rt_cache_dir(void) { init(); return g_cache; }

// ---------- the key table ----------
enum { E_UNKNOWN, E_FOUND, E_MISSING, E_PREFETCHED };
typedef struct ent { char key[17]; int state, requested, dumped, failed; uint64_t next_look, miss_t0; nxs_shader sh; struct ent *next; } ent;
enum { NB = 4096 };
static ent *g_tab[NB];
static ent *find(const char *key, int make) {   // g_lk held exclusively when make
    uint64_t h = 1469598103934665603ull; for (const char *k = key; *k; k++) h = (h ^ (uint8_t)*k) * 1099511628211ull;
    ent **e = &g_tab[h % NB];
    while (*e && strcmp((*e)->key, key)) e = &(*e)->next;
    if (!*e && make) { ent *n = calloc(1, sizeof *n); if (!n) die("shader table allocation failed"); snprintf(n->key, sizeof n->key, "%s", key); *e = n; }
    return *e;
}
static int chain_of(char *out, size_t n) {
    char p[1100]; snprintf(p, sizeof p, "%s\\vk\\CHAIN", g_cache);
    size_t len; char *c = slurp(p, &len, 1, SIZE_MAX); if (!c) return 0;
    size_t k = 0; while (k + 1 < n && c[k] && c[k] != '\n' && c[k] != '\r') { out[k] = c[k]; k++; } out[k] = 0;
    free(c); return k > 0;
}
static int chain_matches(const char *metadata) {
    char chain[64];
    const char *c = strstr(metadata, "\"chain\": \"");
    return c && chain_of(chain, sizeof chain) && !strncmp(c + 10, chain, strlen(chain)) && c[10 + strlen(chain)] == '"';
}
// Read a complete pair. A negative result marks files from an incompatible cache.
static int read_files(const char *key, nxs_shader *shader, size_t limit) {
    char base[1100], p[1200]; snprintf(base, sizeof base, "%s\\vk\\%s", g_cache, key);
    snprintf(p, sizeof p, "%s.json", base); size_t jn, sn; char *j = slurp(p, &jn, 1, limit);
    if (!j) return 0;
    snprintf(p, sizeof p, "%s.spv", base); char *s = slurp(p, &sn, 0, limit - jn - 1);
    if (!s || sn < 20 || (sn & 3) || !chain_matches(j)) {
        int stale = s && strstr(j, "\"chain\": \"");
        free(j); free(s); return stale ? -1 : 0;
    }
    *shader = (nxs_shader){{0}, (const uint8_t *)s, sn, j, jn, 0};
    snprintf(shader->key, sizeof shader->key, "%s", key);
    return 1;
}
// vk/shaders.pack (nxs_cache.py's Pack, written by setup): every prepared shader in one file. Tens of thousands of small files took over a
// minute to open. After mkw-recomp's shaders.pack. It serves while its chain is CHAIN's; shaders translated since are loose files beside it
typedef struct { char magic[8]; uint32_t version, count; char chain[64]; } pack_header;
typedef struct { uint64_t key, at; uint32_t size, spv, json, zero; } pack_entry;   // size: one zlib stream of the SPIR-V, the JSON and a NUL
_Static_assert(sizeof(pack_header) == 80 && sizeof(pack_entry) == 32, "shaders.pack layout");
static struct { const uint8_t *data; const pack_entry *entry; uint32_t count; } g_pack;
static const uint8_t *map_file(const char *path, size_t *size) {   // for the life of the process
#ifdef _WIN32
    wchar_t w[1100]; wpath(path, w, 1100);
    HANDLE f = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER n; HANDLE m = GetFileSizeEx(f, &n) && n.QuadPart ? CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL) : NULL;
    const uint8_t *p = m ? MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : NULL;
    if (m) CloseHandle(m);
    CloseHandle(f);
    *size = p ? (size_t)n.QuadPart : 0;
    return p;
#else
    return (const uint8_t *)slurp(path, size, 0, SIZE_MAX);
#endif
}
static void pack_open(void) {
    char p[1100], chain[64]; snprintf(p, sizeof p, "%s\\vk\\shaders.pack", g_cache);
    if (!isfile(p) || !chain_of(chain, sizeof chain)) return;
    size_t n = 0; const uint8_t *d = map_file(p, &n); const pack_header *h = (const void *)d;
    int ok = d && n >= sizeof *h && !memcmp(h->magic, "OJ_SHPAK", 8) && h->version == 1 && sizeof *h + (uint64_t)h->count * sizeof(pack_entry) <= n;
    if (ok && (h->chain[63] || strcmp(h->chain, chain))) { LOG("[nxs] shader pack is from other shader tools: not used"); return; }
    const pack_entry *e = (const void *)(d + sizeof *h);
    for (uint32_t i = 0; ok && i < h->count; i++)
        ok = e[i].spv >= 20 && !(e[i].spv & 3) && e[i].spv < 1u << 28 && e[i].json < 1u << 28 && e[i].at < n && e[i].size <= n - e[i].at && (!i || e[i - 1].key < e[i].key);
    if (!ok) { LOG("[nxs] shader pack %s is damaged: not used", p); return; }
    g_pack.data = d; g_pack.entry = e; g_pack.count = h->count;
    LOG("[nxs] shader pack: %u shaders, %zu MB", h->count, n >> 20);
}
static int pack_read(const char *key, nxs_shader *shader) {
    if (!g_pack.count) return 0;
    uint64_t k = strtoull(key, NULL, 16); uint32_t lo = 0, hi = g_pack.count;
    while (lo < hi) { uint32_t m = lo + (hi - lo) / 2; if (g_pack.entry[m].key < k) lo = m + 1; else hi = m; }
    const pack_entry *e = &g_pack.entry[lo];
    if (lo == g_pack.count || e->key != k) return 0;
    size_t n = (size_t)e->spv + e->json + 1; uint8_t *d = malloc(n);
    if (!d || tinfl_decompress_mem_to_mem(d, n, g_pack.data + e->at, e->size, 1 /* a zlib header */) != n || d[n - 1]) {
        static _Atomic int logged; if (!logged++) LOG("[RED] the shader pack is damaged (shader %s)", key);
        free(d); return 0;
    }
    *shader = (nxs_shader){{0}, d, e->spv, (const char *)d + e->spv, e->json, 0};   // one block, unlike a loose pair (nxs_reset)
    snprintf(shader->key, sizeof shader->key, "%s", key);
    return 1;
}
static int timed_read_files(const char *key, nxs_shader *shader, size_t limit) {
    uint64_t start = g_time_reads ? now_ns() : 0;
    int found = read_files(key, shader, limit);
    if (start) atomic_fetch_add_explicit(&g_cache_read_ns, now_ns() - start, memory_order_relaxed);
    return found;
}
static void store_shader(ent *e, const nxs_shader *shader) {  // g_lk held
    e->sh = *shader;
    e->state = E_FOUND;
    g_n.keys++;
}
static int load(ent *e) {  // g_lk held
    nxs_shader shader;
    int result = pack_read(e->key, &shader);
    if (!result) result = timed_read_files(e->key, &shader, SIZE_MAX);
    if (result > 0) store_shader(e, &shader);
    if (result < 0) g_n.stale++;
    return result > 0;
}
static void use_prefetched(ent *e) {  // g_lk held
    if (e->state != E_PREFETCHED) return;
    // The live translator may publish a new chain after the worker read this pair.
    uint64_t start = g_time_reads ? now_ns() : 0;
    int current = chain_matches(e->sh.json);
    if (start) atomic_fetch_add_explicit(&g_cache_read_ns, now_ns() - start, memory_order_relaxed);
    if (current) {
        e->state = E_FOUND;
        g_n.keys++;
    } else {
        free((void *)e->sh.spv);
        free((void *)e->sh.json);
        memset(&e->sh, 0, sizeof e->sh);
        e->state = E_UNKNOWN;
    }
}
int nxs_copy_prefetched(const char *key, nxs_shader *out) {
    const size_t max_bytes = 2u * 1024 * 1024;
    int copied = 0;
    AcquireSRWLockShared(&g_lk);
    ent *e = find(key, 0);
    if (e && e->state == E_PREFETCHED && e->sh.json_size < max_bytes &&
        e->sh.spv_size <= max_bytes - e->sh.json_size - 1) {
        uint8_t *spv = malloc(e->sh.spv_size);
        char *json = malloc(e->sh.json_size + 1);
        if (spv && json) {
            memcpy(spv, e->sh.spv, e->sh.spv_size);
            memcpy(json, e->sh.json, e->sh.json_size + 1);
            *out = e->sh;
            out->spv = spv;
            out->json = json;
            copied = 1;
        } else {
            free(spv);
            free(json);
        }
    }
    ReleaseSRWLockShared(&g_lk);
    return copied;
}

uint64_t nxs_cache_read_ns(void) { return atomic_load_explicit(&g_cache_read_ns, memory_order_relaxed); }

#ifdef _WIN32
static int prefetch_key(const wchar_t *file, char key[17]) {
    if (wcslen(file) != 21 || wcscmp(file + 16, L".json")) return 0;
    for (int i = 0; i < 16; i++) {
        wchar_t c = file[i];
        if (!(c >= L'0' && c <= L'9') && !(c >= L'a' && c <= L'f')) return 0;
        key[i] = (char)c;
    }
    key[16] = 0;
    return 1;
}

static unsigned __stdcall prefetch_main(void *arg) {
    (void)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    char pattern[1100]; wchar_t wide[1100];
    snprintf(pattern, sizeof pattern, "%s\\vk\\*.json", g_cache);
    wpath(pattern, wide, 1100);
    WIN32_FIND_DATAW file;
    HANDLE scan = FindFirstFileW(wide, &file);
    if (scan == INVALID_HANDLE_VALUE) return 0;
    const size_t limit = 160u * 1024 * 1024;
    size_t bytes = 0;
    unsigned attempted = 0, loaded = 0;
    do {
        if (atomic_load(&g_prefetch_stop) || attempted >= 3072 || bytes >= limit) break;
        char key[17];
        if ((file.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            !prefetch_key(file.cFileName, key)) continue;
        attempted++;
        AcquireSRWLockShared(&g_lk);
        int known = find(key, 0) != NULL;
        ReleaseSRWLockShared(&g_lk);
        if (known) continue;
        nxs_shader shader;
        // Keep filesystem work out of the replay's cache lock. A racing draw always wins publication.
        if (timed_read_files(key, &shader, limit - bytes) != 1) continue;
        AcquireSRWLockExclusive(&g_lk);
        int publish = !find(key, 0);
        if (publish) {
            ent *e = find(key, 1);
            e->sh = shader;
            e->sh.generation = ++g_prefetch_generation;
            e->state = E_PREFETCHED;
            bytes += shader.spv_size + shader.json_size + 2;
            loaded++;
        }
        ReleaseSRWLockExclusive(&g_lk);
        if (!publish) {
            free((void *)shader.spv);
            free((void *)shader.json);
        }
    } while (FindNextFileW(scan, &file));
    FindClose(scan);
    LOG("[nxs] shader file prefetch: %u cached pairs loaded (%zu MiB), %u examined",
        loaded, bytes / (1024 * 1024), attempted);
    return 0;
}

void nxs_prefetch_start(void) {
    if (g_prefetch || !nxs_rt_enabled()) return;
    atomic_store(&g_prefetch_stop, 0);
    g_prefetch = (HANDLE)_beginthreadex(NULL, 0, prefetch_main, NULL, 0, NULL);
}

void nxs_prefetch_stop(void) {
    if (!g_prefetch) return;
    atomic_store(&g_prefetch_stop, 1);
    WaitForSingleObject(g_prefetch, INFINITE);
    CloseHandle(g_prefetch);
    g_prefetch = NULL;
}
#else
void nxs_prefetch_start(void) {}
void nxs_prefetch_stop(void) {}
#endif

// ---------- on-demand translation: NXRT_SHADER_JOBS at a time (default 2, at most 4), at below-normal priority ----------
// M7: two at once halve a fresh build's first start, when the title screen and the first area ask for about a hundred run-time shaders at about 0.7 s each
typedef struct req { char key[17]; struct req *next; } req;
static req *g_q, **g_qt = &g_q; static SRWLOCK g_qlk = SRWLOCK_INIT; static CONDITION_VARIABLE g_qcv = CONDITION_VARIABLE_INIT;
static int g_qbusy, g_qthread;   // translations running, worker threads started
static DWORD WINAPI qthread(LPVOID a) {
    (void)a;
    for (;;) {
        AcquireSRWLockExclusive(&g_qlk);
        while (!g_q) { WakeAllConditionVariable(&g_qcv); SleepConditionVariableSRW(&g_qcv, &g_qlk, INFINITE, 0); }
        req *r = g_q; g_q = r->next; if (!g_q) g_qt = &g_q; g_qbusy++;
        ReleaseSRWLockExclusive(&g_qlk);
        char cmd[4096], logp[1200]; uint64_t t0 = now_ns();
        snprintf(cmd, sizeof cmd, "%s ondemand --dump \"%s\" --key %s%s%s%s", g_tool, g_dump, r->key, *g_build ? " --build \"" : "", g_build, *g_build ? "\"" : "");
        snprintf(logp, sizeof logp, "%s\\%s.log", g_dump, r->key);
#ifdef _WIN32
        wchar_t wcmd[4096], wlog[1200]; wpath(cmd, wcmd, 4096); wpath(logp, wlog, 1200);
        SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
        HANDLE lh = CreateFileW(wlog, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        STARTUPINFOW si = {sizeof si}; PROCESS_INFORMATION pi;
        si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = GetStdHandle(STD_INPUT_HANDLE); si.hStdOutput = si.hStdError = lh;
        DWORD code = 999;
        if (CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, BELOW_NORMAL_PRIORITY_CLASS | CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, INFINITE); GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
        if (lh != INVALID_HANDLE_VALUE) CloseHandle(lh);
#else
        DWORD code = 999; (void)cmd; (void)logp;   /* Linux: no external shader tool */
#endif
        AcquireSRWLockExclusive(&g_lk);
        ent *e = find(r->key, 1);
        int got = code == 0 && load(e);
        if (got) { g_n.arrived++; LOG("[nxs] shader %s translated on demand in %.1f s", r->key, (now_ns() - t0) / 1e9); }
        else { e->failed = 1; g_n.failed++; LOG("[RED] shader %s: on-demand translation failed (exit %lu; %s)", r->key, (unsigned long)code, logp); }
        ReleaseSRWLockExclusive(&g_lk);
        free(r);
        AcquireSRWLockExclusive(&g_qlk); g_qbusy--; WakeAllConditionVariable(&g_qcv); ReleaseSRWLockExclusive(&g_qlk);
    }
    return 0;
}
static void request(const char *key) {
    req *r = calloc(1, sizeof *r); if (!r) return;
    snprintf(r->key, sizeof r->key, "%s", key);
    AcquireSRWLockExclusive(&g_qlk);
    *g_qt = r; g_qt = &r->next;
    const char *j = getenv("NXRT_SHADER_JOBS"); int jobs = j && *j ? atoi(j) : 2; jobs = jobs < 1 ? 1 : jobs > 4 ? 4 : jobs;
    while (g_qthread < jobs) {
        g_qthread++; HANDLE h = CreateThread(NULL, 0, qthread, NULL, 0, NULL); if (h) { SetThreadPriority(h, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(h); }
    }
    WakeAllConditionVariable(&g_qcv);
    ReleaseSRWLockExclusive(&g_qlk);
}
void nxs_rt_wait_idle(uint64_t timeout_ns) {
    uint64_t t0 = now_ns();
    AcquireSRWLockExclusive(&g_qlk);
    while ((g_q || g_qbusy) && now_ns() - t0 < timeout_ns) SleepConditionVariableSRW(&g_qcv, &g_qlk, 100, 0);
    ReleaseSRWLockExclusive(&g_qlk);
}

// The dump in DM_NVN_SHDUMP's format (nvn_mtl.m): <key>.ctl, the 0x880-byte control section (a Switch 2 block is its 0xe0 bytes, the rest zeros), <key>.code, the code area
static int dump(const char *key, const NVNshaderData *sd) {
    if (!sd->control) return 0;
    const uint8_t *c = sd->control; uint32_t a, b, v, ncode; memcpy(&a, c + 4, 4); memcpy(&b, c + 8, 4); memcpy(&v, c + 0x18, 4); memcpy(&ncode, c + 0x704, 4);
    int s2 = a == 0xc9 && (b == 0x11 || b == 0xb);   // SWR: some games (Mario Kart World) leave +0x18 at 0, so the version word alone decides
    if (s2) memcpy(&ncode, c + 0x44, 4);
    if (!sd->data || !ncode || ncode >= (1u << 24)) return 0;
    uint8_t ctl[0x880] = {0}; memcpy(ctl, c, s2 ? 0xe0 : 0x880);
    mkdirs(g_dump);
    char p[1200]; FILE *f;
    snprintf(p, sizeof p, "%s\\%s.ctl", g_dump, key); if (!(f = ufopen(p, L"wb"))) return 0; fwrite(ctl, 1, sizeof ctl, f); fclose(f);
    snprintf(p, sizeof p, "%s\\%s.code", g_dump, key); if (!(f = ufopen(p, L"wb"))) return 0; fwrite((const void *)(uintptr_t)sd->data, 1, ncode, f); fclose(f);
    return 1;
}
static const nxs_shader *get(const char *key, const NVNshaderData *sd) {
    init();
    if (!g_on) return NULL;
    AcquireSRWLockExclusive(&g_lk);
    g_n.lookups++;
    ent *e = find(key, 1);
    use_prefetched(e);
    if (e->state == E_FOUND) { g_n.found++; ReleaseSRWLockExclusive(&g_lk); return &e->sh; }
    uint64_t now = now_ns();
    if (e->state == E_UNKNOWN || now >= e->next_look) {   // a missing entry is looked for again twice a second (on-demand results, a build run meanwhile)
        if (load(e)) { if (e->state == E_FOUND && e->miss_t0) LOG("[nxs] shader %s is in the cache now (%.1f s after it was missed)", key, (now - e->miss_t0) / 1e9); g_n.found++; ReleaseSRWLockExclusive(&g_lk); return &e->sh; }
        e->next_look = now + 500000000ull;
    }
    int first = e->state == E_UNKNOWN;
    if (first) { e->state = E_MISSING; e->miss_t0 = now; g_n.missing_keys++; }
    int dumped = 0;
    if (!e->dumped && sd && dump(key, sd)) { dumped = e->dumped = 1; g_n.dumped++; if (*g_tool) { e->requested = 1; g_n.requested++; } }
    ReleaseSRWLockExclusive(&g_lk);
    if (first || dumped) LOG("[RED] shader %s is not in the shader cache (%s)%s", key, g_cache,
                             dumped ? (*g_tool ? ": dumped, on-demand translation requested" : ": dumped (no on-demand translation: NXRT_SHADER_TOOL)") : sd ? ": could not be dumped" : "");
    if (dumped && *g_tool) request(key);
    return NULL;
}
const nxs_shader *nxs_get(const char *key) { return get(key, NULL); }
// M6 phase B: a quiet lookup for the pipeline prewarm (vk_pipe.c), whose lists may name another game version's shaders: the entry when the cache has it, else NULL, nothing
// logged and nothing marked missing (a real miss later is still logged, dumped and requested)
const nxs_shader *nxs_peek(const char *key) {
    init();
    if (!g_on || !key || strlen(key) != 16) return NULL;
    AcquireSRWLockShared(&g_lk);
    ent *e = find(key, 0); const nxs_shader *r = e && e->state == E_FOUND ? &e->sh : NULL;
    ReleaseSRWLockShared(&g_lk);
    if (r) return r;
    nxs_shader packed; int have = pack_read(key, &packed);   // unpacked without the lock: many threads build pipelines ahead
    AcquireSRWLockExclusive(&g_lk);
    e = find(key, 1);
    use_prefetched(e);
    if (have && e->state != E_FOUND) store_shader(e, &packed); else if (have) free((void *)packed.spv);
    if (e->state == E_FOUND || (e->state == E_UNKNOWN && load(e))) r = &e->sh;
    ReleaseSRWLockExclusive(&g_lk);
    return r;
}
// A caller's own copy of a prepared shader, outside the table: quiet, and free of its lock. The pipeline workers read thousands this way
int nxs_read(const char *key, nxs_shader *out) {
    init();
    return g_on && strlen(key) == 16 && (pack_read(key, out) || timed_read_files(key, out, SIZE_MAX) > 0);
}
void nxs_free(nxs_shader *s) {
    if (s->json != (const char *)s->spv + s->spv_size) free((void *)s->json);
    free((void *)s->spv); memset(s, 0, sizeof *s);
}
// The caller made its object from the entry: its text goes, and a later lookup would read it again
void nxs_release(const char *key) {
    AcquireSRWLockExclusive(&g_lk);
    ent *e = find(key, 0);
    if (e && e->state == E_FOUND) { nxs_free(&e->sh); e->state = E_UNKNOWN; }
    ReleaseSRWLockExclusive(&g_lk);
}
void nxs_reset(void) {   // forgets every shader read; nothing may still point to one (setup, between batches)
    AcquireSRWLockExclusive(&g_lk);
    for (int i = 0; i < NB; i++) for (ent *e = g_tab[i], *n = (g_tab[i] = NULL, e); e; e = n) {
        n = e->next;
        nxs_free(&e->sh); free(e);
    }
    ReleaseSRWLockExclusive(&g_lk);
}
int nxs_resolve(const prog_t *p, unsigned i, const nxs_shader **out) {
    uint8_t k[8]; char key[17];
    if (!prog_key(p, i, k)) return -1;
    for (int j = 0; j < 8; j++) snprintf(key + 2 * j, 3, "%02x", k[j]);
    *out = get(key, &p->sd[i]);
    return *out != NULL;
}
void nxs_counts_get(nxs_counts *c) { AcquireSRWLockShared(&g_lk); *c = g_n; ReleaseSRWLockShared(&g_lk); }
