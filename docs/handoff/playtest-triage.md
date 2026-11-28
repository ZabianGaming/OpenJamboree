# Next playtest investigations

Start from `perf/board-entry-stalls`, the branch for [PR #17](https://github.com/drewkellar/OpenJamboree/pull/17).
Read [the project rules](../../AGENTS.md) and use the [regression procedures](../../REGRESSION.md#cold-board-entry-timing).
Both issues below were reproduced on 2026-11-28 and remain open. Fixes have not been attempted.

## Reproducing cold loads

An empty runtime shader cache is not enough. NVIDIA's own disk cache keeps earlier compiles, which is why
earlier Raceway replays showed only 417-500 ms gaps. Give each replay an empty `nvcache` folder and launch
it with `__GL_SHADER_DISK_CACHE=1`, `__GL_SHADER_DISK_CACHE_PATH=<replay>\nvcache` and
`__GL_SHADER_DISK_CACHE_SKIP_CLEANUP=1`. Add `SWR_SLOW_FRAME_MS=50`, `SWR_GL_UPLOAD_MS=20`, `SWR_CMP_LOG=1`,
`SWR_SHOT8_FLAG=6` and `SWR_TEST_SHOT_LIMIT=240`. Create `burst.flag` in the replay to sample frames
about every 100 ms. The regression guide describes the new-party menu route from the `galleria-opening`
checkpoint. `_work/finish-replay.ps1` clears `nvcache` with the other generated files.

## 1. Raceway first-load blackout and lag (bug 29)

With both caches cold, a new Raceway party had gaps of 1.2, 2.4 and 4.2 s. The board then appeared with
the track, tire stacks and crowd black for about 0.5 s. Every slow compressed upload, up to 1,033 ms,
ended with an in-process shader compile. The NVIDIA worker context blocks driver calls on the GL thread.
With a warm driver cache, the same route peaked at 402 ms. Full helper mode (`SWR_SHADER_PROC=1`) reduced
the longest gap to 872 ms, but it left the screen black for several seconds while three helpers worked through 188 programs.

Next:
1. Prototype a scheduling change that keeps in-process compiles off the GL thread's critical path on NVIDIA.
   Options include more helper processes, giving required programs priority, and holding in-process compiles
   while uploads are queued. Compare each candidate with the cold baseline in the port notes, recording frame gaps
   and black-frame duration separately.
2. Trace a black frame (`SWR_TRACE_EVERY`, bounded) to find whether the black materials come from skipped
   programs or textures that are still pending.
3. Compare Raceway and the volcano board in both launch orders with separate empty caches.

## 2. First-hover character previews (bug 28)

Each character's preview needs two programs of its own. With cold caches, they took 0.3-0.9 s each, and
Boo stayed blank for 1.36 s and Spike for 0.93 s. The menu kept presenting at 60 FPS, and revisits were
immediate. With a warm driver cache, only Monty Mole's 817 ms compile showed a delay. The model appears
about 0.5 s after its second program finishes, and the cause is unknown.

Next: identify what happens between the compile and the visible model. Re-measure after the scheduling change above.

## Evidence

Logs are in the four `galleria-opening-20261128-13*` replays under `_work/save-library/runs`. The
sampled frames are under `_work/save-library/evidence/bug28-*` and `bug29-*`. The build snapshot is
`_work/triage-snap-179661b`. Route scripts are in `_work/board-entry-stalls/triage-2026-11-28`.
These are local only.
