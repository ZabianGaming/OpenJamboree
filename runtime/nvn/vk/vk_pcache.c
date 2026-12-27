// The pipeline cache, persisted incrementally (research/01 lesson 16: a cache written only at exit is never written when the process is terminated).
// A saver thread writes it while the game shows a loading screen or another picture with little to draw, because copying the cache holds a lock in the
// driver that drawing may need. It goes through a temporary file and an atomic replace, so a crash or a kill at any moment leaves either the previous
// file or the new one. What a killed run did not save is built again in the background. The file is checked against this device's pipelineCacheUUID
// before use.
#include "vk_internal.h"
#include <process.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#define _fseeki64 fseeko
#define _ftelli64 ftello
#endif

void vkpc_note_created(int n);
int vkpc_save_now(void);

static struct {
    wchar_t path[MAX_PATH], tmp[MAX_PATH];
    _Atomic uint64_t created, saved_at_count, last_created_ns, saves, bytes;
    uint64_t loaded;
    HANDLE thread, wake; _Atomic int stop;
    SRWLOCK lk;
    _Atomic int quiet;                    // frames in a row with little to draw
    uint64_t written_ns, hash; int parts; // hash: of what the file holds, as loaded or last written
} g_pc;
enum { QUIET_DRAWS = 30, QUIET_FRAMES = 12, SAVE_EVERY_S = 20 };
static uint64_t data_hash(const void *d, size_t n) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ n, w; const uint8_t *p = d;
    for (; n >= 8; n -= 8, p += 8) { memcpy(&w, p, 8); h = (h ^ w) * 0x9FB21C651E98DF25ull; h ^= h >> 32; }
    for (; n; n--, p++) h = (h ^ *p) * 1099511628211ull;
    return h;
}

static int cache_dir(wchar_t *out, size_t n) {
    const char *e = getenv("NXRT_VK_CACHE_DIR");
    if (e && *e) { MultiByteToWideChar(CP_UTF8, 0, e, -1, out, (int)n); CreateDirectoryW(out, NULL); return 0; }
    wchar_t *la = NULL;
    if (SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &la) != S_OK) return -1;
    _snwprintf(out, n, L"%ls\\pokopia-native", la); CreateDirectoryW(out, NULL);
    _snwprintf(out, n, L"%ls\\pokopia-native\\vulkan", la); CreateDirectoryW(out, NULL);
    CoTaskMemFree(la);
    return 0;
}

static unsigned __stdcall saver_main(void *arg) {
    (void)arg;
    SetThreadDescription(GetCurrentThread(), L"vk pipeline cache");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    while (!atomic_load(&g_pc.stop)) {
        WaitForSingleObject(g_pc.wake, INFINITE);   // a quiet moment (vkpc_frame)
        if (atomic_load(&g_pc.stop) || atomic_load(&g_pc.created) == atomic_load(&g_pc.saved_at_count)) continue;
        if (g_pc.written_ns && now_ns() - g_pc.written_ns < SAVE_EVERY_S * 1000000000ull) continue;
        vkpc_save_now();
    }
    return 0;
}

static void *cache_read(const wchar_t *path, size_t *size, uint64_t limit) {   // NULL when missing or from another device or driver
    void *data = NULL; *size = 0;
    FILE *f = _wfopen(path, L"rb"); if (!f) return NULL;
    _fseeki64(f, 0, SEEK_END); int64_t n = _ftelli64(f); _fseeki64(f, 0, SEEK_SET);
    if (n > (int64_t)sizeof(VkPipelineCacheHeaderVersionOne) && (uint64_t)n < limit && (data = malloc((size_t)n)) && fread(data, 1, (size_t)n, f) == (size_t)n) *size = (size_t)n;
    fclose(f);
    const VkPipelineCacheHeaderVersionOne *h = data;
    if (*size && (h->headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE || h->vendorID != g_vk.props.vendorID || h->deviceID != g_vk.props.deviceID ||
                  memcmp(h->pipelineCacheUUID, g_vk.props.pipelineCacheUUID, VK_UUID_SIZE))) {
        VKLOG("%ls is from another device or driver: not used", path); *size = 0;
    }
    if (!*size) { free(data); data = NULL; }
    return data;
}
static VkResult cache_make(const wchar_t *path, VkPipelineCache *out, size_t *size, uint64_t *hash) {
    void *data = path[0] ? cache_read(path, size, 4ull << 30) : (*size = 0, NULL);
    VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, NULL, 0, *size, data};
    VkResult r = vkCreatePipelineCache(g_vk.dev, &ci, NULL, out);
    if (hash && *size) *hash = data_hash(data, *size);
    if (r != VK_SUCCESS && *size) { ci.initialDataSize = 0; ci.pInitialData = NULL; *size = 0; r = vkCreatePipelineCache(g_vk.dev, &ci, NULL, out); }
    free(data);
    return r;
}
// Two files. parts-<device>.bin has the parts setup built for every program (hundreds of MB): play loads it into g_vk.prepared and never writes it.
// pipelines-<device>.bin has what play itself made: small, in g_vk.pcache, saved as it grows. Writing both together stopped the driver for as long
// as copying all of it takes (mkw-recomp's vk_pipe_cache.c has the same split). parts: setup's own run, which fills and saves the parts file
int vkpc_open(int parts) {
    InitializeSRWLock(&g_pc.lk);
    g_pc.parts = parts;
    wchar_t dir[MAX_PATH], prepared[MAX_PATH] = L"";
    size_t size = 0;
    if (!cache_dir(dir, MAX_PATH)) {
        _snwprintf(prepared, MAX_PATH, L"%ls\\parts-%04x-%04x.bin", dir, g_vk.props.vendorID, g_vk.props.deviceID);
        if (parts) wcscpy(g_pc.path, prepared); else _snwprintf(g_pc.path, MAX_PATH, L"%ls\\pipelines-%04x-%04x.bin", dir, g_vk.props.vendorID, g_vk.props.deviceID);
        _snwprintf(g_pc.tmp, MAX_PATH, L"%ls.tmp", g_pc.path);
    }
    VkResult r = cache_make(g_pc.path, &g_vk.pcache, &size, parts ? NULL : &g_pc.hash);
    if (r != VK_SUCCESS) { VKRED("cannot create the pipeline cache (%d)", r); return -1; }
    g_pc.loaded = size;
    VKLOG("pipeline cache %ls: %zu bytes loaded", g_pc.path[0] ? g_pc.path : L"(no folder)", size);
    if (!g_pc.path[0] || parts) return 0;   // setup saves on its own (vkpairs_prepare)
    if (g_vk.f13.pipelineCreationCacheControl && GetFileAttributesW(prepared) != INVALID_FILE_ATTRIBUTES) {
        uint64_t t0 = now_ns();
        if (cache_make(prepared, &g_vk.prepared, &size, NULL) != VK_SUCCESS) g_vk.prepared = VK_NULL_HANDLE;
        else if (!size) { vkDestroyPipelineCache(g_vk.dev, g_vk.prepared, NULL); g_vk.prepared = VK_NULL_HANDLE; }
        else VKLOG("pipeline parts prepared by setup: %zu MB loaded in %.0f ms", size >> 20, (now_ns() - t0) / 1e6);
    }
    g_pc.wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    atomic_store(&g_pc.stop, 0);
    g_pc.thread = (HANDLE)_beginthreadex(NULL, 0, saver_main, NULL, 0, NULL);
    return 0;
}
int vkpc_init(void) { return vkpc_open(0); }

void vkpc_note_created(int n) { atomic_fetch_add(&g_pc.created, (uint64_t)n); atomic_store(&g_pc.last_created_ns, now_ns()); }

// Every present, with how much its frame drew. Loading screens and black transitions draw next to nothing, whatever place they lead to. mkw-recomp asks
// its game whether a race is on; this game has no such single state. The game's own loading hitch comes about 8 frames in, so the save waits for 12;
// the shortest loading screens last 17
void vkpc_frame(uint64_t draws) {
    if (draws > QUIET_DRAWS) { atomic_store(&g_pc.quiet, 0); return; }
    if (atomic_fetch_add(&g_pc.quiet, 1) + 1 >= QUIET_FRAMES && g_pc.wake && atomic_load(&g_pc.created) != atomic_load(&g_pc.saved_at_count)) SetEvent(g_pc.wake);
}
// Writes the cache now, unless the file has the same already (temporary file, flush, atomic replace); 0 on success
int vkpc_save_now(void) {
    if (!g_vk.pcache || !g_pc.path[0]) return -1;
    AcquireSRWLockExclusive(&g_pc.lk);
    uint64_t c = atomic_load(&g_pc.created), t0 = now_ns(), copied = 0, hash = 0;
    size_t n = 0; void *d = NULL; int ok = 0, same = 0;
    if (vkGetPipelineCacheData(g_vk.dev, g_vk.pcache, &n, NULL) == VK_SUCCESS && n && (d = malloc(n)) && vkGetPipelineCacheData(g_vk.dev, g_vk.pcache, &n, d) == VK_SUCCESS) {
        copied = now_ns();
        if (!g_pc.parts) ok = same = (hash = data_hash(d, n)) == g_pc.hash;
        HANDLE h = same ? INVALID_HANDLE_VALUE : CreateFileW(g_pc.tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD w = 0; ok = WriteFile(h, d, (DWORD)n, &w, NULL) && w == n && FlushFileBuffers(h);
            CloseHandle(h);
            ok = ok && MoveFileExW(g_pc.tmp, g_pc.path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }
    }
    free(d);
    g_pc.written_ns = now_ns();
    if (!g_pc.parts) VKLOG("pipeline cache %s: %zu KB, copy %.1f ms, check and write %.1f ms", same ? "unchanged" : ok ? "saved" : "could not be saved", n >> 10, copied ? (copied - t0) / 1e6 : 0.0, copied ? (g_pc.written_ns - copied) / 1e6 : 0.0);
    if (ok) { g_pc.hash = hash; atomic_store(&g_pc.saved_at_count, c); atomic_fetch_add(&g_pc.saves, 1); atomic_store(&g_pc.bytes, n); }
    ReleaseSRWLockExclusive(&g_pc.lk);
    return ok ? 0 : -1;
}

void vkpc_closing(void) { if (g_pc.thread && atomic_load(&g_pc.created) != atomic_load(&g_pc.saved_at_count)) vkpc_save_now(); }
void vkpc_shutdown(void) {
    if (g_pc.thread) { atomic_store(&g_pc.stop, 1); SetEvent(g_pc.wake); WaitForSingleObject(g_pc.thread, 5000); CloseHandle(g_pc.thread); g_pc.thread = NULL; CloseHandle(g_pc.wake); }
    if (atomic_load(&g_pc.created) != atomic_load(&g_pc.saved_at_count)) vkpc_save_now();
    if (g_vk.pcache) vkDestroyPipelineCache(g_vk.dev, g_vk.pcache, NULL);
    if (g_vk.prepared) vkDestroyPipelineCache(g_vk.dev, g_vk.prepared, NULL);
    g_vk.pcache = g_vk.prepared = VK_NULL_HANDLE;
}

void vkpc_stats(uint64_t *created, uint64_t *saves, uint64_t *bytes, uint64_t *loaded) {
    *created = atomic_load(&g_pc.created); *saves = atomic_load(&g_pc.saves); *bytes = atomic_load(&g_pc.bytes); *loaded = g_pc.loaded;
}
const wchar_t *vkpc_path(void) { return g_pc.path; }
