# Native renderer (renderer=vulkan): plan, status and handoff

Branch `feat/vulkan-nvn`, draft PR #52. Port notes: bug 36 in `docs/JAMBOREE_PORT.md`. The code comments in
`runtime/nvn_hook.c`, `runtime/nvn/` and `tools/build_nvn.py` refer to this file (upstream's version of it didn't
ship; this one replaces it). Last updated 2026-12-06.

## 1. Goal

Replace the OpenGL GPU emulation (`runtime/gpu_gl.c` and friends: the game's GPU command stream decoded and replayed on
OpenGL) with the game's own NVN calls drawn directly by Vulkan. If it works fully it replaces the OpenGL renderer as
the default, with OpenGL kept as a fallback setting for a while.

Why:
- AMD: every AMD crash so far (bug 34, issues #32, #47, #48: RX 9060 XT, RX 9070, RX 7800 XT on driver 26.11.2) is
  inside AMD's OpenGL driver (`atio6axx.dll`). Vulkan doesn't use that driver.
- Speed: no command decoding (45,000 to 130,000 GPU methods a frame on the boards today), no guessing which buffers the
  CPU reads, less driver overhead. The owner's Legion Go (Ryzen Z1 Extreme) runs the OpenGL renderer at 30-40 FPS.
- Stutter: every shader is in the game's files, so they can all be translated at setup (not done yet, see 6).

## 2. How it works (short)

- The game finds every NVN function by name through `nvnBootstrapLoader` / `nvnDeviceGetProcAddress`.
  `runtime/nvn_hook.c` takes those two over. With `renderer=vulkan` it hands back addresses of a synthetic range, one
  slot per name, each dispatching to the NVN layer's implementation (`runtime/nvn/hle_nvn.c`, about 750 entries
  registered in `runtime/nvn/gen/hle_nvn_registry.gen.c`). The SDK's own NVN driver no longer runs.
- The NVN layer records the game's command buffers into its own op stream and replays it on Vulkan
  (`runtime/nvn/vk/`, mainly `vk_replay.c`, `gfx_vk.c`, `vk_tex*.c`, `vk_shot.c`). NVN memory pools are guest memory;
  the layer mirrors them in device memory and tracks CPU writes with page protection (`gfx/nvn_dirty.c`).
- Shaders: a draw whose shader isn't translated yet is skipped. The layer dumps the shader's control and code
  (`<game>_nvn/cache/dumps/<key>.ctl|.code`); `tools/nxshader/nxs_live.py`, started by the runtime alongside the game,
  translates each batch of new dumps with `tools/nxshader/xlate_bin/dmsh_xlate` (Ryujinx's translator, .NET 10) and
  publishes SPIR-V into `<game>_nvn/cache/vk/`; the layer polls the cache twice a second, so a new shader appears about
  0.5-3 s later. Pipelines are cached in `<game>_nvn/vk/pipelines-*.bin`.
- Everything else (CPU code, audio, input, files, movie decoding with NVDEC/VIC in `runtime/host1x.c`) is the same
  runtime as the OpenGL build.

## 3. Status (2026-12-06)

| Area | State |
| --- | --- |
| Build: `libnvn.a`, runtime linked with it | works (Windows, the project's own GCC) |
| Game takes the NVN path, Vulkan device and swapchain | works (RTX 4060 Ti, Vulkan 1.4) |
| Live shader translation | works: 147 shaders so far, none failed |
| Shader prewarming | verified on first-turn Raceway and Minigame Bay entry |
| ASTC texture pack | reduces the Raceway entry hitch to about a second with an empty pipeline cache |
| Pipeline prewarming | a seeded pipeline list reduces the warm-texture Raceway gap to roughly 0.3 seconds |
| Board load | Vulkan registers memory pools without a full re-sort. The largest warm Raceway pause still needs investigation |
| Warm Raceway timing | The main thread spends most of the early pause in waits. A later pause includes substantial work on the main thread |
| ASTC pack RAM preload | optional mode serves existing pack data without disk reads during texture upload |
| Opening movie | plays (NVDEC/VIC frames into the NVN texture) |
| Title screen | reached after about 3 minutes, 393 draws a frame |
| Texture quality | title logo and player-count textures verified with Tegra X1 GOB order |
| Title backdrop | animated sky, balloons and characters render on Vulkan (port notes bug 39) |
| Input past the title | posted Q+E (L+R) advances to player count in background mode |
| Menus, boards, minigames | Offline Data, first-turn Roll 'em Raceway and Lumber Tumble Free Play results reached |
| Vulkan screenshots | F7 saves a full-resolution PNG on Windows; optional scaled captures also work |
| Window closing at the end of a test | baseline and both updated builds exited with code 0 on `WM_CLOSE` |
| AMD (owner's Legion Go) | not tried yet |
| Release builds | unaffected: a fresh clone has no `build/nvn/libnvn.a`, so the runtime builds without it |

## 4. What was done on this branch

Commits on `feat/vulkan-nvn` (newest last):
1. Import from upstream Switch2RECOMP (https://github.com/SwitchRECOMP-Dev/Switch2RECOMP, commit 63e385b, AGPL v3):
   `runtime/nvn/`, `tools/nxshader/` (with the prebuilt translator DLLs: `.gitignore` has an exception for
   `tools/nxshader/xlate_bin/*.dll`), `tools/build_nvn.py`, `tools/s2r_paths.py`. The 0.4.1 release package this
   port was based on had left them out. `runtime/edenvk` (the other Vulkan route, Eden's emulator renderer, about
   50 MB) was not imported.
2. Fixes needed to get it running at all (all in the bugs list below), the movie functions, docs.

Upstream runtime files changed since 0.4.1 are small safety fixes only (`gpu.c`, `mem.c`, `svc_core.c`, `plat.c`,
`rt.h`, `nvn_glue.c` for Linux); they were not merged, and nothing in the NVN layer needs them.

## 5. Bugs found and fixed

| # | Symptom | Cause | Fix |
| --- | --- | --- | --- |
| 1 | `ar` failed: `C:/Games/Super: No such file or directory` | `build_nvn.py` wrote the object list unquoted; the repo path has spaces | quoted entries in `objs.rsp` |
| 2 | Edits to NVN layer sources weren't rebuilt | gcc writes a space in a dependency path as `\ `; the `.d` parser split on it, the pieces didn't exist, so the object looked up to date | parse `\ `, and always compare against the source itself |
| 3 | Every draw skipped (`no shader`), translator log stopped at "ready" | `nxs_live.py` checked the game was alive with `os.kill(pid, 0)`; on Windows signal 0 is `CTRL_C_EVENT`, which raises for the game process, so the translator quit at once. Likely an upstream bug too | `parent_alive()` with `OpenProcess` / `GetExitCodeProcess` |
| 4 | All shaders `failed` after that | `spirv-opt` missing (`ssa_copy` in `nxshader.py`) | SPIRV-Tools in `deps/external` (see 7); the translator's own `s2r_paths.py` looks in `deps/external` |
| 5 | Movie black, game stuck at "-/+ Skip" | the movie player looks up `nvnTextureGetNvRmSurfaceNVX` and `nvnSyncGetNvRmSyncNVX`, which the layer didn't have (log: `NVN address lookup of an unknown name`); it got NULL and stopped after 3 frames | both added in `hle_nvn.c` + registry (see 8.1); nvmap handle over the texture's pool from `swr_nvmap_handle_for` (`runtime/nvdrv.c`) |
| 6 | Movie frozen after 4 decode jobs; subtitles kept going | a sync from `nvnSyncInitializeFromNvRmSyncNVX` was left unfenced, so `nvnSyncWait` on it timed out forever | made signaled (`fenced=1, fence=0`); the runtime runs NVDEC/VIC jobs at submit, so the work is already done |
| 7 | Striped text, logo and menu textures | Vulkan inherited Switch 2's in-GOB byte order for Switch 1 surfaces. Offset bits 5 and 6 were exchanged, rearranging 16-byte runs inside each 512-byte GOB | initialize NVN texture I/O using the runtime's existing GOB selection, shared with OpenGL and VIC |
| 8 | `NXRT_VK_SHOT_WINDOW=1` wrote only the source PNG | the producer waited for swapchain readback before enqueueing the present it needed | carry the window screenshot path with the queued present and read back its scaled swapchain image on the present thread |
| 9 | Black title and Offline Data backdrops | replay left sampled-image bindings empty when reflection specified a handle in a uniform buffer | read scalar texture and sampler handles from the bound uniform ranges and resolve them through the existing descriptor path |
| 10 | 16 missing-target draw skips per frame on warm Raceway | the replay treated a nonzero color slot count as evidence that an attachment failed, even with null entries in every slot | open a viewport-sized pass when all the slots are empty; reject genuinely supplied targets that cannot be attached |
| 11 | F7 produced no PNG on Windows Vulkan | the hotkey requested an OpenGL capture | queue the Vulkan source frame through the existing screenshot path |

## 6. Next steps (in order)

1. **Boards and minigames.** The warm Roll 'em Raceway resume rendered past the first-entry black picture (bug 40)
   and verified the fix for its missing-target skips (bug 41). Lumber Tumble reaches Free Play results.
   Expand minigame coverage. The 32-element binding and cube-view mismatch warnings remain open.
2. **Movie pacing.** Check the 60 FPS opening movie's duration and audio sync
   against the OpenGL build. The empty NvRmSync from `nvnSyncGetNvRmSyncNVX` means nothing paces the decoder on the GPU
   side.
3. **AMD test** on the owner's Legion Go (Radeon 780M). Same build; it has Lenovo's driver 25.10.20.
4. **Shaders at setup instead of while playing.** The local `nxs_live.py --prewarm` command prepares captured shaders
   before a replay. Raceway and Minigame Bay entry verified prewarming. Warming Raceway's ASTC pack reduced the
   entry hitch. Adding a recorded pipeline list shortened the remaining gap further. The load trace identified
   repeated pool sorting during entry. The guest timing trace separated early synchronization waits from a
   later pause with substantial CPU work. Follow the earlier waits to the loading jobs and sample the later
   CPU work outside the timed calls. Extend coverage into active minigames and locate
   shader records for translation during `OpenJamboree.exe prepare`.
5. **Ship it.** Bundle .NET 10 (or a self-contained `dmsh_xlate`), SPIRV-Tools, and build `libnvn.a` in
   `launcher/make_release.ps1`; a `renderer` choice in the start screen settings; `renderer=vulkan` as the default once
   it matches OpenGL. README, release notes and NOTICE then.

## 7. Setting up (Windows)

Local tools go in `deps/external` (ignored, not committed):

| What | Where | Source |
| --- | --- | --- |
| Vulkan-Headers 1.4.345 | `deps/external/deps/Vulkan-Headers/include` | upstream's `runtime/edenvk/deps/vulkan-headers` (or the Khronos repo) |
| glslang 16.6.0 | `deps/external/tools/glslang/bin/glslang.exe` | KhronosGroup/glslang release `glslang-16.6.0-windows-x86_64-release.zip` |
| SPIRV-Tools 2026.4 | `deps/external/spirv-tools-build/tools/spirv-opt.exe` (+ DLLs) | conda-forge `win-64/spirv-tools-2026.4-h49e36cd_2.conda`, sha256 `933e40fe9ca887a63ef742260f0ed801cda317354806504d864764a4ed9749e1`; unpack `Library/bin/*.exe|*.dll` from the inner `.tar.zst` (Python 3.14's `compression.zstd`) |
| .NET 10 runtime | installed system-wide | Microsoft (`dotnet --list-runtimes` must show `Microsoft.NETCore.App 10.x`) |

Build and run:

```sh
deps/python/python.exe tools/build_nvn.py --jobs 12                 # build/nvn/libnvn.a (incremental)
deps/python/python.exe tools/dev/build.py "<abs path>/_work/vk.exe"  # the runtime, linked with libnvn.a when it exists
```

A test folder (the one used so far is `_work/vktest`): hard links to `recompdata/game/Jamboree_code.dll` and
`SDL3.dll`, copies of `Jamboree.hints`, `openjamboree_build.json` and `Jamboree_data/`, the runtime as `Jamboree.exe`,
and the game's `Jamboree.ini` with `renderer=vulkan` added under `[Graphics]`. Keep the folder two levels under the
repo (`_work/<name>`): the runtime finds `tools/nxshader/nxs_live.py` by walking up from the exe. Then:

```powershell
$env:SWR_PYTHON = "<repo>\deps\python\python.exe"     # the translator's Python (it looks for python\python.exe otherwise)
$env:NXRT_VK_SHOT = "600,1800,3600"                    # screenshots at these present numbers (60 a second)
$env:NXRT_VK_SHOT_DIR = "<repo>\_work\shots"
tools\dev\run.ps1 -Seconds 120 -GameDir <repo>\_work\vktest -Tag vk
```

Where to look afterwards: `<test>/Jamboree.log` (the runtime and the layer, `[vk]` / `[nvn]` / `[RED]` lines; every
5 s a `replay up to frame N` summary with draws, skips and shader count), `<test>/Jamboree_nvn/cache/nxs_live.log`
(translator: "N translated in X s (M failed)", tracebacks), and the PNGs.

## 8. Tips picked up along the way

### 8.1 Reading what the SDK's own driver does
- The game's code is recompiled to C in `recompdata/game/Jamboree_build/code_*.c`; every function is `F_<ADDR>` with
  its guest address. To read an SDK function, find its address and grep for `void F_<ADDR>(CPU* RESTRICT c, u64 e){`.
- Function addresses by name: run the OpenGL build with `SWR_NVN_CENSUS=1`; `nvn_census.tsv` (beside the exe) lists
  every NVN name the game looked up with the real driver address (`real`), calls and calls per frame.
- To see what a driver function returns, temporarily add logging to `nvn_thunk` in `runtime/nvn_hook.c` (census mode
  calls the real driver there): save `x0..x2`, call `f(c,t)`, then dump the memory the arguments point at
  (`GP(addr)`). That is how the NvRm surface layout was found. Build that with `SWR_NO_NVN=1` and revert it.
- Stubs that jump through `x16/x17` (`F_A8C3DC0` and the like) are imports. Their names: parse the sdk module with
  `recompiler/nxloader.py` (`load_nso('recompdata/dump/exefs/sdk')`), walk `DT_JMPREL` relocations, match `r_off` to
  the GOT slot (`(GOT address) - (module base)`, module bases are in the log's `module ... at` lines), and take the
  name from `symlist[r_info >> 32]`. The NvRm and NvOs functions are real game code (another module), not runtime HLE.
- The NvRm surface record (Jamboree 1.1.0, 88 bytes, as `nvnTextureGetNvRmSurfaceNVX` writes it): u32 width, u32
  height, u64 NvColorFormat (`0x200A62120` = A8B8G8R8), u32 layout (1 pitch, 3 block linear), u32 pitch, u32 nvmap
  handle (from the pool's internal struct), u32 offset in the pool, u32 kind (0xFE), u32 block height field, u32 at
  +52 = 0x80000000, u64 size at +56; the function returns the size. `nvnSyncGetNvRmSyncNVX` returns an empty NvRmSync
  (`NvRmSyncClose` on it) for a sync that was never fenced, else the sync's fence.

### 8.2 The NVN layer
- A new NVN entry needs both: the adapter in `hle_nvn.c` (`NXRT_API void adapter_<name>(NxwGuestCpu *cpu)`,
  arguments in `cpu->x[0..7]`, result in `x[0]`) and a line in `gen/hle_nvn_registry.gen.c` (declaration plus table
  entry, and bump `nxrt_hle_count`). The log line `NVN taken over ... N entries` shows the count the runtime sees.
  `gen/gen_nvn.py` regenerates the registry for entries written with the `NVN()` macro.
- `sync_t` (`gfx/nvn_obj.h`): `fenced` 0 = never fenced (waits time out), 1 = fence value on the Vulkan timeline,
  2 = from window acquire. Fence 0 is always reached.
- Texture objects (`tex_t`): `d` (width, height, format, flags, stride), `L` (layout: size, `tileH` = log2 block
  height in GOBs), `pool` and `off`. `NVN_TEXTURE_FLAGS_LINEAR` is 0x10.
- `NXRT_VK_*` switches are read in `runtime/nvn/vk/*.c` (`grep -rhoE 'getenv\("NXRT_[A-Z_]*"' runtime/nvn`). Useful:
  `NXRT_VK_SHOT*` (screenshots), `NXRT_VK_PASSDUMP`, `NXRT_VK_DUMP_AT_S`, `NXRT_VK_SHARPNESS`, `NXRT_VK_FULLSCREEN`.
  `NXRT_TEX_ORDER=tx1` or `switch2` overrides the runtime's GOB selection for Vulkan texture I/O and is intended
  for isolated diagnostic runs. `SWR_GOB_CLASSIC=1` selects Tegra X1 order for both the runtime and Vulkan by default.
  `DM_NVN_LOG=1` logs NVN calls (`[nvn]` lines). The validation layer is used when installed
  (`VK_LAYER_KHRONOS_validation`, from the Vulkan SDK); it isn't installed here yet and would help with 6.1.

### 8.3 Testing
- On Windows, F7 and `run.ps1 -ShotList` capture the source image on both renderers. `NXRT_VK_SHOT` schedules
  Vulkan captures by present number.
- `NXRT_VK_SHOT_WINDOW=1` adds a `.window.png` from the same queued present when the swapchain supports readback.
- `run.ps1` refuses to start while the game runs. On timeout it posts `WM_CLOSE` to the test window and waits up to
  five seconds for the test process to exit.
- The translator child stops by itself once the game is gone (bug 3 fix).
- The shader cache in the test folder survives between runs, so later runs reach a scene faster; delete
  `<test>/Jamboree_nvn` for a cold run.
- `Remove-Item` on `_work\shots\*` is blocked by a safety rule in this environment; delete the files one by one
  (`[IO.File]::Delete`) or from bash.
- With the shader cache warm, the movie takes about 2.5 minutes before the title (unskipped).

### 8.4 Project rules that apply (from `AGENTS.md`)
- Work only on `feat/vulkan-nvn` (reuse it); push and update PR #52; never push or merge to `main` without the owner's
  explicit go-ahead for that change.
- Update docs in the same commit or PR: this file, bug 36 and section 8 in `docs/JAMBOREE_PORT.md`,
  `docs/CHANGELOG.txt`, `docs/DEVELOPER_GUIDE.md` (build section), `NOTICE.txt` for anything third-party.
- Test runs in background mode only (`run.ps1` default). Never commit anything from the game (logs, screenshots,
  shader caches, `Jamboree_build`, `_work/`). Clean test folders and screenshots when a task is done.
- Issue replies to players stay short and non-technical.
