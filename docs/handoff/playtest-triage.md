# Next playtest investigations

Start from `perf/board-entry-stalls`, the branch for [PR #17](https://github.com/drewkellar/OpenJamboree/pull/17).
It has upload timing diagnostics and the report details. Both issues below are open.
Read [the project rules](../../AGENTS.md) and use the [regression procedures](../../REGRESSION.md#cold-board-entry-timing).

## 1. Raceway first-load blackout and lag

The owner saw several assets appear black for about a second on first entry to Roll 'em Raceway.
They saw no similar visual issue on the volcano board. In the owner session, Raceway's `bd04`
archive opened at 113.60 s and frame gaps of 1.86 s and 3.80 s followed. Texture and buffer
work took 1.75 s and 1.63 s on the GPU thread in the longest frame. The number of draws skipped
while shaders compiled rose around that interval. The affected draw or material is unknown.
See [bug 29](../JAMBOREE_PORT.md#bug-29-assets-briefly-black-on-first-raceway-entry-open).

1. Build the branch into an isolated Windows OpenGL replay. Start a **new party** on Roll 'em
   Raceway and verify `/Archive/bd~bd04.nx.bea` in `Recomp.log`. Earlier Raceway resume runs
   had 417–500 ms gaps and did not capture the blackout.
2. Use `SWR_SLOW_FRAME_MS=50`, `SWR_GL_UPLOAD_MS=20`, and `SWR_CMP_LOG=1`. Keep a short sample
   around the first visible board frames and correlate those frames with the timing and compiler logs.
3. Compare the bad frames with an immediate re-entry under the same settings. If the blackout
   recurs, identify a draw, texture, or material that changes as the assets become visible.
   Compare Raceway and the volcano board in both launch orders using separate runtime shader caches.
   Record frame gaps and the duration of the blackout separately.

## 2. First-hover character previews

On a fresh start the owner estimated about 700 ms from first hover to a visible 3D model.
Revisiting the same character appeared immediate. The screenshot shows Boo selected with an
empty model area. The earlier NVIDIA shader-helper change addressed frame stalls on character
switches. This report concerns preview latency, which that test did not measure.
See [bug 28](../JAMBOREE_PORT.md#bug-28-character-preview-is-blank-on-first-hover-open).

1. In a fresh background launch, highlight Boo and then a second previously unseen character.
   Move away and revisit each in the same session.
2. Measure from the visible highlight or name change to the first frame with the 3D model.
   Record the largest frame gap in that interval and correlate it with `SWR_CMP_LOG=1` output.
   Check model preparation and draw readiness if the menu continues presenting while the model is blank.
3. Record first-hover and revisit timings and note the runtime shader cache state. The driver's
   cache can stay warm even when the runtime cache starts empty.

Update the bug entries and playtest log with the reproduction results, including any difference
between the owner's run and the replay. Keep the timing logs and the smallest useful visual sample.
Use `_work/finish-replay.ps1` to clear generated test captures and caches after retaining that evidence.
