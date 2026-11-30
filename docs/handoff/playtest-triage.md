# Next playtest investigations

Start from `perf/board-entry-stalls`, the branch for [PR #17](https://github.com/ZabianGaming/OpenJamboree/pull/17).
Read [the project rules](../../AGENTS.md) and use the [regression procedures](../../REGRESSION.md#cold-board-entry-timing).

## Status (2026-11-28)

- **Bug 29, Raceway first-load blackout and lag:** fixed on the tested NVIDIA driver. In NVIDIA auto mode, every
  skippable compile goes to helper processes, with up to six helpers by core count. Full-screen passes get priority, and a
  required draw that needs a queued shader compiles it in the game. With both caches empty, the longest gap fell from 4.2 s
  to about 0.57 s, and the board is complete about 5 s after entry. The ground can still be black for about 1 s.
- **Bug 28, first-hover previews:** improved but limited by the driver. A cold preview waits for one 0.8 s driver
  compile plus a 0.2 s first-draw stall. With a warm runtime cache, a preview appears within about 0.3 s.
- **Side effect:** rebuilding the shader pack after a driver update no longer drops the game to 1-2 FPS.
- **Shader preloading (option A):** `shader_cache/shader_inputs_v1.bin` saves each shader's translation inputs.
  At startup they are retranslated with the current runtime and precompiled, so a runtime update no longer makes
  known shaders cold. In tests, 100% of saved shaders matched and the first board entry had no black assets. With an
  empty NVIDIA cache, frame gaps still reach about 0.8-1.1 s because of the driver's first in-process binary load.
  Shaders never seen on the machine would need option B (precompile from the dump's shader archives).

## Reproducing cold loads

An empty runtime shader cache is not enough: NVIDIA keeps its own disk cache. Give each replay an empty
`nvcache` folder and launch it with `__GL_SHADER_DISK_CACHE=1`, `__GL_SHADER_DISK_CACHE_PATH=<replay>\nvcache` and
`__GL_SHADER_DISK_CACHE_SKIP_CLEANUP=1`. Add `SWR_SLOW_FRAME_MS=50`, `SWR_GL_UPLOAD_MS=20`, `SWR_CMP_LOG=1`,
`SWR_SHOT8_FLAG=6` and `SWR_TEST_SHOT_LIMIT=240`, and create `burst.flag` to sample about every 100 ms. The
regression guide describes the new-party route. `tools/dev/finish-replay.ps1` clears `nvcache`.

## Next

1. Owner check M13: after the playtest update, start a new Raceway party with a fresh cache and hover new characters.
2. Recheck the older first-entry gaps on the other boards and the Galleria `bd05` stall with the fix. Compare
   Raceway and the volcano board in both launch orders.
3. Find why skipped materials leave black silhouettes rather than nothing (bounded `SWR_TRACE_EVERY` on a cold frame).

## Evidence (local only)

Logs from the baseline and each fix step are in `_work/save-library/runs/galleria-opening-20261128-13*` and
`-14*`. Sampled frames are under `_work/save-library/evidence/bug28-*` and `bug29-*`. Build snapshots are in
`_work/triage-snap-179661b` (baseline) and `_work/fix-snap-6` (final). Route scripts are in
`_work/board-entry-stalls/triage-2026-11-28`.
