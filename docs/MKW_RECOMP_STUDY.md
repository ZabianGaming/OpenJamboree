# How mkw-recomp is built, and what OpenJamboree takes from it

Study of [adriadam10/mkw-recomp](https://github.com/adriadam10/mkw-recomp) (Mario Kart World, Switch 2, MIT) at commit
`c092375` (2026-12-26), read against `feat/vulkan-nvn`. Written 2026-12-26 from both sources. Phases 1 to 4
of the plan are done; section 6 has the status of each phase.

**Decision (owner, 2026-12-26):** follow his foundation closely. A longer one-time setup is acceptable when it makes
play smoother. Replace the per-route fixes with one general flow.

Paths starting with `runtime/gfx/`, `tools/prepare/`, `tools/shaders/`, `recomp/` or `sm86/` are his. Paths starting with
`runtime/nvn/`, `tools/nxshader/` or `launcher/` are ours. "Measured" means measured on this project. "He reports" means
it comes from his code comments or changelog and was not checked here.

## 1. Summary

His design rests on one rule: **setup compiles everything the game's own files say it can draw, and play only joins
finished parts.** Five things make that work:

1. Setup reads every vertex + fragment pair from the game's shader archives. It does not depend on recorded play.
2. It compiles each shader once, as a reusable *library*. A library depends on almost nothing except its shader.
3. A windowless warm step compiles all libraries on every CPU core before the first launch.
4. Every launch loads them again from the driver cache, before the game starts.
5. If something is still missing, the draw is skipped while workers build it. The frame does not stop.

We have most of the ingredients: archive reading, translation ahead of time, pipeline libraries as an option, a windowless
pipeline build, a cache and a history. We lack the chain between them. We discard the pairs, compile pipelines for the
first time inside a draw, and rely on a history that a new player does not have. That is bug 64.

**One adaptation is needed.** Jamboree has more shaders than his game (section 4), so loading every library at every launch
costs more here. Compile everything in setup as he does, but load board and minigame libraries when their archive opens.

## 2. How his port works

### 2.1 Setup (once per game version)

`tools/prepare/prepare.py` runs keyed steps and resumes after the last finished one (`setup-state.json`).

| Step | What it does |
| --- | --- |
| check, copy | Identifies the version by build id. Refuses game files from another version |
| generate, compile | AArch64 to C, then a native library. Runs on all cores, limited by RAM |
| shaders | Extracts every stage, translates to SPIR-V, writes `pipeline-pairs.bin` and one `shaders.pack` |
| warm | `mkw --prewarm`: compiles all shader libraries, compute pipelines and known pipelines, with no window |
| cleanup | Removes work files, keeps object caches |

Details worth copying:

- **The warm step has its own key**, made from the GPU, driver and pipeline cache id (`tools/prepare/warmstep.py`,
  `mkw --gpu-key`). After a driver update the start screen offers to warm again. Otherwise the next launch would.
- **Failure is not fatal.** If the driver crashes or hangs in the warm step, setup still finishes and the game builds
  pipelines as it draws.
- **An update is prepared beside the installed version** (`prepare.py --next`), so the player can keep playing.
- **SPIR-V is compiled without optimization.** He reports 366 s down to 140 s for the shader step, about 27 s more in the
  warm step on RADV, and unchanged GPU time.
- **Time:** his release checks record whole setups of about 9 to 19 minutes on 12 and 6 threads. `ARCHITECTURE.md` puts
  the warm step at about a minute.

### 2.2 The pair list

`tools/shaders/pipeline_pairs.py` writes one record per vertex + fragment pair. It also includes:

- shaders that appear in no pair, alone, because full-screen passes combine a lone fragment shader with another
  program's vertex shader;
- every compute program, flagged;
- a flag on fragment shaders that may use the alpha test.

He started with recorded keys only, as we do now. A new place then drew with libraries still compiling. The comment at the
top of `vk_pipe_pairs.c` cites a report with 17,616 skipped draws despite 1,159 recorded keys (his #500). The pair list
replaced that as the foundation, and recorded keys became an extra.

### 2.3 Shader libraries

He uses `VK_EXT_graphics_pipeline_library` (`runtime/gfx/vk/pipe/vk_pipe_gpl.c`). Each pipeline is linked from four parts:

| Part | Depends on | Built |
| --- | --- | --- |
| Pre-rasterization | vertex shader, added outputs, depth mode (clamp and polygon mode only where not dynamic) | setup |
| Fragment shader | fragment shader, dual source, samples, alpha to coverage, alpha test function | setup |
| Vertex input | topology class (attributes only where not dynamic) | at the draw, no shader inside |
| Fragment output | target formats, blending, samples | at the draw, no shader inside |

Three choices keep the two expensive parts predictable without playing:

- **Everything the device allows is dynamic state.** It then drops out of the key.
- **The fragment library key has no attachment format in it.** Formats belong to the fragment output part.
- **Each vertex shader gets one output set covering all its fragment partners** (`vs_outs`, "union of paired fragment
  inputs"). All pairs are entered *before* any key is taken, so setup and the later draw compute the same key.

After a fast link, a low-priority worker builds the optimized whole pipeline and swaps it in.

### 2.4 Launch

`rt_boot()` (`runtime/core/boot/boot.c`) starts the prewarm thread while the game's modules load. **The guest does not
start until the prewarm ends.** He reports 1.9 to 11.8 s warm and 14 to 22 s cold on an RTX 4050 Laptop. After 250 ms a
window shows progress. Shaders come from one `shaders.pack` file. He reports 24.0 s down to 2.0 s with a cold file cache
compared with thousands of loose files.

Safety limits:

| Limit | Reason he gives |
| --- | --- |
| 20 s with nothing finished: start the game. 300 s in setup | AMD's Windows driver never finished some compute programs |
| Programs stuck on a driver are remembered and not queued again | Every launch paid the 20 s |
| Compute programs with 8 or more control barriers go last | They blocked every worker |
| Stop when free RAM is below 2 GiB or 1/8 of the total | About 1 MB per library on Intel's Linux driver, 26 GB in one report |
| After two launches that died in the prewarm, skip it until a new version | A crashing driver must not lock the player out |

### 2.5 A draw whose pipeline is missing

`vk_exec_draw.c` picks one of three answers:

| Draw | Answer |
| --- | --- |
| Ordinary | Skip it. Workers build it at normal priority |
| Full-screen (at most 6 vertices over half the target) | Wait, sharing a budget of 50 ms per frame |
| One-shot (a target drawn once and kept) | Wait up to 30 s, because skipping would leave it wrong for good |

A waiting draw queues its two libraries for parallel workers and never compiles on its own thread. Compute stays
synchronous, because a skipped dispatch can change what the game calculates.

### 2.6 Pipeline cache file

`vk_pipe_cache.c` keeps a large file that is rarely rewritten, a small file for new entries and an index. Lessons he
records:

- Do not save during a race. Copying the cache holds the driver's lock. He reports hitches of 0.3 to 1.1 s on a Steam Deck.
- Do not rewrite everything. He reports 140 to 160 MB every 20 s before the split.
- Do not trust an unchanged size. Some drivers change content without changing size, and entries were lost.
- Save what the prewarm built before the first frame, so an early crash does not repeat the work.

### 2.7 Frame time

A race frame of his has 2,500 to 3,100 draws, so recording Vulkan commands limits his frame rate. His chain is:

- The game thread only records operations and enqueues them. Replay, recording, submission, completion and present each have
  their own thread.
- A submission goes to the GPU in parts, every 64 draws or 2 ms, so the GPU starts early.
- With 4 or more physical cores, a light walk cuts the submission into chunks that several threads record
  (`vk_exec_par.c`). The first 256 draws stay on the replay thread. He measured worse frames until chunks were sent as
  soon as they were ready.
- Dynamic state is sent only when its value changes.
- Constant buffers are copied when recording starts. Uploads are tracked by written page.

### 2.8 Textures

ASTC is used directly where the GPU supports it. Otherwise a compute shader decodes it, and by default
re-encodes images of 256x256 or more as BC7. Deswizzle runs on CPU workers. Offline conversion exists but is off by default. Textures are his main remaining source of stutter:
his roadmap lists frames over 50 ms when a course needs many textures at once.

### 2.9 How he works

This may matter as much as the code.

- Capture and replay of graphics calls without the game, with image comparison (`mkw --replay`).
- A/B runs with named baselines, and changes removed when the repeat shows no gain. Several ideas are recorded as slower.
- Counters at exit: libraries built, links, average and maximum time, draws skipped, waits.
- One public table of real machines per release.

### 2.10 What his results do and do not show

His own `performance.md` tempers the picture. Player logs give an RTX 4060 Ti a median of 56 FPS with 1% lows of 26, and all
nine Steam Deck reviews reported a problem. The logs mix versions, settings and first runs. He moved compilation out of
play. He has not removed all stutter. Our bar should be our own frame-gap measurements, not his port's reputation.

## 3. Side by side

| Area | mkw-recomp | OpenJamboree Vulkan today | Gap |
| --- | --- | --- | --- |
| Shaders ahead of time | all, in setup | all, in setup, the executable's included (phase 3) | done |
| Shader pairs | `pipeline-pairs.bin` | the same, with the files that use each program | done |
| Unit compiled ahead | shader library | shader library (phase 3) | done |
| First visit, new player | libraries ready | libraries loaded when a place's archive opens (phase 4): 0.17 to 0.28 s | done on NVIDIA |
| Pipeline libraries | default | default once setup left a program list | done |
| Setup compile threads | every core | all but one | done |
| Launch compile threads | every core, game waits | up to 8, below normal priority, game runs. They follow the archives it opens | done |
| Missing pipeline | skip, or a bounded wait | the same three answers (phase 5). Full-screen draws share 33 ms per frame instead of 50 | done |
| Shader files at launch | one pack | one pack, `vk/shaders.pack` (phase 3) | done |
| Cache file | split and indexed, saved outside races | split: setup's parts are only read, play writes a small file of its own during loading screens (phase 6) | done |
| Recording thread | on | `NXRT_VK_DEFER=1`, off | measure |
| Parallel recording | on with 4+ cores | none | only if needed |
| Textures | converted at load | converted in setup for every board and minigame (bug 49) | **ours is ahead, keep it** |
| Replay without the game | yes | checkpoint replays of the real game | useful later |

## 4. What our game needs (measured 2026-12-26)

Read from all 949 `.bea` archives in 5.4 s, using the reader in `tools/nxshader/nxs_archive.py`:

| | Jamboree | mkw-recomp (he reports) |
| --- | ---: | ---: |
| Distinct programs | 20,201 | |
| Vertex shaders | 7,949 | |
| Fragment shaders | 17,162 | |
| Compute shaders in archives | 29 | 761 pipelines |
| **Libraries and compute pipelines to build** | **about 25,100** | **13,630** |

Where they are:

| Group | Programs | Shaders |
| --- | ---: | ---: |
| Minigames (`mg`) | 10,803 | 13,594 |
| Boards (`bd`) | 2,424 | 2,872 |
| Built-in post effects | 1,371 | 1,375 |
| Characters (`chara`) | 919 | 1,562 |
| Menus (`menu`) | 777 | 890 |

Groups overlap, so they do not add up to the total.

102 recorded histories with the current key format hold 2,445 distinct graphics pipelines:

- **Prediction is realistic.** 99.8% use the unmodified vertex shader and 99.5% the unmodified fragment shader. An
  earlier check on the same histories found the exact program for 97.6% of them in 258 of the archives.
- **State barely varies.** There are 18 render states. The most common covers 72%, the top two 87%. All use one sample.
- **Our fragment part key includes the depth format.** It split only 3 of 1,841 shaders, so it costs almost nothing in
  play. Setup cannot know the format, though, so the key must lose it before anything can be built ahead.
- **Not measured:** how often our vertex shaders need extra outputs for a partner (`vksh_varying_variant`). 63% of vertex
  shaders have one fragment partner, and one has 873. Count this in phase 1.

These histories come mostly from Galleria and Raceway on one GPU. Minigame coverage is still unproven.

### Phase 1 results (2026-12-26)

- **The executable has shaders too.** `exefs/main` holds 250 programs, 237 of them in no archive and 12 with a
  geometry shader. All 43 recorded shaders that the archives lack are there. The list now has 20,438 programs and 25,386 shaders.
- **Everything recorded is predicted:** 2,445 of 2,445 graphics pipelines and 14 of 14 compute pipelines. The archives alone
  gave 97.6%.
- **Extra vertex outputs are rare.** Of 16,125 pairs already translated, 22 need them, across 15 of 6,985 vertex shaders. None
  is near the limit of 8 variants. 7 of the 15 have partners that differ, which is what the output union solves. 4,133 pairs
  could not be checked because one of their shaders is not translated yet.
- **Places are self-contained so far.** In 78 replays, every pipeline first made during the run belongs to an archive that run
  opened, or to the executable. They cover five board archives and 12 minigames. How long before the draw each archive opened was
  not measured.
- **Setup misses the executable's shaders.** It translates archives only, so these are still translated during play.

### Phase 2 results (2026-12-26, RTX 4060 Ti, i7-13700F)

Longest frame gap in the 20 s after the place's archive opens. Background replays, diagnostics off, two runs per condition in
both orders, textures and shaders ready, no history. The driver's own cache was a new empty folder for every run.
"Prepared" runs got an application cache built beforehand from the files their route opens.

| Place | Whole pipelines (today) | Parts prepared ahead | Shader parts compiled during entry |
| --- | ---: | ---: | ---: |
| Raceway | 3,026 / 3,818 ms | **339 / 329 ms** | 0 / 0 |
| Minigame Bay | 4,642 / 4,630 ms | **213 / 328 ms** | 0 / 0 |
| Galleria | 5,346 / 5,348 ms | **610 / 626 ms** | 10 / 8 |

- **Preparing is what helps, not linking.** Raceway with linked parts and nothing prepared still paused for 3,284 ms.
- **Galleria's leftovers are shader variants:** seven or eight fragment shaders sampling integer textures, one writing an integer
  target, and one vertex shader with integer inputs. They depend on what is bound, so the list cannot name them. They cost
  0.2 to 0.3 s and keep Galleria above phase 4's 0.4 s target. The recorded history does name them.
- **Everything is cheaper than estimated.** All 25,351 parts built from cold in 48 s on 24 threads, in a 385 MB cache.
- **Reloading is fast in the driver and slow on disk.** Creating all parts again took 3.0 s of driver time, 0.12 ms each, which
  matches his figure. The whole pass took 75 s the first time and 12 s when Windows had the files in memory. The time goes
  into about 50,000 loose shader files. Beside a booting game, 2,700 to 3,100 programs took 25 to 31 s.
- Pictures matched at all three places, GPU time stayed in the same range, and validated replays of Raceway and Galleria logged
  no errors.

### Phase 3 results (2026-12-27, same computer)

A clean preparation of an installed game, from its own files, with 12 translation jobs:

| Step | Time | Disk |
| --- | ---: | ---: |
| Translate all 25,386 shaders (textures converted beside it) | 327 s | 516 MB pack, 674 MB of intermediate results, 689 MB of textures |
| Rest of the texture and packing steps, and the program list | about 20 s | 1 MB |
| Build the parts of all 20,438 programs | 59 s | 402 MB |
| **Whole step** | **409 s** | **2.3 GB** |

Since 2026-12-30 the parts are stored in groups, 978 MB for both kinds of texture reads, which makes the whole step 2.8 GB (port notes bug 79).

Running it again takes 1 s. Cancelled after 45 s, it continued from the 3,400 shaders it had.

- **One pack, compressed.** The translated modules take 1.7 GB, mostly loads and stores of variables, and shrink 3.3 times. Loading
  every part again fell from 12 to 75 s to 3.5 s. Setup writes one small pack per batch, which also made translation faster:
  12 jobs finish in half the time of 4.
- **Memory.** Holding everything took 8.9 GB. The step works through 1,024 programs at a time and lets go of them, for about 2.1 GB
  (measured while reloading).
- **Limits tested by causing each one:** a crash is retried, first with the suspects alone, so only the program at fault is left out. A
  hang ends the step after 300 s without progress. Low memory stops it early and keeps what is done. None of them stops Play.
- **Play, from exactly what setup made.** Longest entry gap, two runs each, empty driver cache: Raceway 611 / 726 ms, Minigame Bay
  676 / 565 ms, Galleria 1,106 / 1,085 ms. Raceway with the parts turned off: 2,820 ms. No run missed a shader. In the menus
  before Raceway the three longest gaps fell from 2.6 to 2.9 s to 0.3 to 0.6 s.
- These gaps are longer than phase 2's because nothing is loaded before the draw yet. That is phase 4.
- **Packaged preview.25:** first Play in 376 s, the next in 1 s, and only the pipeline step after a driver change.
- **Not measured:** other graphics cards and slower computers, and memory during play with the 400 MB cache loaded.

### Phase 4 results (2026-12-27, same computer)

Longest frame gap in the 20 s after the place's archive opens, two runs each, empty driver cache, no history:

| Place | Before the plan | Phase 3 | Phase 4 |
| --- | ---: | ---: | ---: |
| Raceway | 3,026 / 3,818 ms | 611 / 726 ms | **264 / 253 ms** |
| Minigame Bay | 4,642 / 4,630 ms | 676 / 565 ms | **169 / 173 ms** |
| Galleria | 5,346 / 5,348 ms | 1,106 / 1,085 ms | **281 / 275 ms** |

- **The loader follows the game.** Each archive's programs load when the game first reads it, about 1.5 s before a board's first
  draw. That covers boot and menus too, so nothing waits at launch: the title music starts at the same moment as before. The worst
  menu gap before Raceway fell from 564 ms to under 100 ms.
- **Loading parts alone was not enough.** It gave 398 / 435, 272 / 229 and 629 / 577 ms. Timers inside the worst frame then found:
  121 pipeline layouts nothing used (51 ms) and the ones a link needs (about 50 ms more, now made ahead); Windows calls asking
  whether memory was committed (53 ms, now answered from the runtime's own table); and texture pack reads during the frame (the
  existing prefetcher now runs when setup made the pack).
- **Integer textures are predictable after all.** 5,371 fragment shaders sample one texture by whole texels and may get an integer one.
  Setup builds that version too: 7 s and 134 MB more. Each run still compiled one or two vertex or fragment variants that depend on
  other bound state, 9 to 49 ms each.
- **Memory.** Shader code is now unloaded once its parts exist and read again if needed. The game used 5.1 to 5.4 GB, against 4.8 GB
  with the parts off and the same 535 MB cache loaded.
- About 180 ms of the worst frame is the game's own loading. Captures were right and a validated run at each place logged no errors.

### Phase 5 results (2026-12-27, same computer)

A test switch made one shader in ten count as not prepared, so 61 to 80 parts per run were compiled only when drawn.

| Raceway replay | Left out | Waits into one-time targets | Full-screen waits | Longest gap at entry |
| --- | ---: | ---: | ---: | ---: |
| Prepared, two runs | 6 / 8 | none | none | 326 / 248 ms |
| One shader in ten missing | 116 | 43 (876 ms in the whole run) | 13 (120 ms) | 430 ms |
| The same, every missing draw waits | 0 | 43 (870 ms) | 12 (145 ms) | 423 ms |
| The same, each build 300 ms longer | 813 | 43 (13.8 s) | 147 (2.0 s) | 2,853 ms |

- **In play, a missing part no longer stops the frame.** Outside the first frame of a scene, missing parts held a frame for at most
  32 ms, and 35 ms with the slow builds. In one frame where the comparison run waited 201 ms, the new path waited 0.
- **The first frame of a scene can still wait.** All its targets are new, so they count as one-time targets and wait, as in his
  design. One removed shader added 80 ms there. The frame already takes about 250 ms at a board. Leaving such a draw
  out could lose a picture for good, so this exception to the 50 ms rule is deliberate.
- **The one shader that every run compiled in the menus** (47 ms, a vertex format the files cannot predict) now costs 3 or 4 frames
  without its object and no pause.
- Captures of the opening, island map, Minigame Bay, Galleria and Raceway matched the prepared runs. Two validated runs logged no errors.
- Prepared entries stayed the same: 164 ms at Minigame Bay and 288 ms at Galleria.
- **Whole pipelines** (no library support) use the same path. Raceway entry still took 2.5 s, because its first frame waits for
  each draw in turn.

### Phase 6 results (2026-12-27, same computer)

Two complete 10-turn Raceway parties played themselves in the background, from the first turn to the results' Star Graph.

| Party | When it saved | Saves | Saves beside a frame over 25 ms |
| --- | --- | ---: | ---: |
| 1 | 8 frames into a loading screen | 34 | 24 |
| 2 | 12 frames into a loading screen | 30 | **0** |

- The slow frames in party 1 were the game's own: about 80 ms, 8 frames into most loading screens, with or without a save. Saving 4
  frames later avoids them.
- Copying the cache took 0.4 to 9.5 ms and writing the file 6 to 62 ms on another thread. The file grew to 35 to 39 MB in a party.
  This computer would hardly have noticed a save during play. The change matters for slower ones, which are still untested.
- Both parties ran without a missing shader. Three shader parts per party were compiled when drawn. All draws together waited 53 ms
  in the first party and 10 ms in the second.

### Estimates made before phase 2 (superseded by the results above)

- **Compile time:** 707 whole pipelines took 10.84 s on one thread, about 15 ms each. If a library costs about the same,
  25,100 take about 6.4 minutes of CPU time, so roughly 1 minute on 8 well-used cores. Drivers rarely scale perfectly.
- **Disk:** the same run saved 34 MB, about 48 KB each. That suggests up to 1.2 GB. Libraries hold less than whole
  pipelines, so it could be lower.
- **Translation:** 4,581 shaders took 113 s with 4 jobs. All of them would take roughly 10 minutes at that rate, less with
  more jobs. Translation, not pipeline compilation, will likely be the longest part.
- **RAM:** at 1 MB per library on a driver like Intel's, holding all 25,100 would need about 25 GB. Not acceptable.

## 5. Where we should differ from him

1. **Load by place, not all at launch.** Shared, menu, character and post-effect libraries load at launch, as his do. Board
   and minigame libraries load when their archive opens. Setup has already compiled them, so this is a cache read. He
   reports about 0.12 ms per library from the driver's disk cache, so a board of 600 would take under 0.1 s. Verify that
   first: the whole adaptation depends on it.
2. **Keep our texture pack.** It removed about 0.9 s from Raceway and Galleria entry. He still has that stutter.
3. **Do not port his frame-time work yet.** On the RTX 4060 Ti we hold 60 FPS with about 3 ms of GPU time in Galleria. His
   recording problem comes from much larger frames. Measure the Legion Go first.
4. **Skip carefully.** Jamboree draws many menus and one-time targets. Port all three answers from section 2.5 together. The
   skip alone would trade a pause for missing pictures.
5. **An FPS limit.** His game's own frame interval sets the pace, and players choose vsync, mailbox or immediate. Ours keeps the limit OpenGL
   already has and picks vsync up to 60 and mailbox above. As in his port, the menu is drawn in the window's own pass, not into the game's picture.
6. **The resolution scale stays in the renderer.** He makes the game itself render larger: patches to its code and a changed archive for each game version, plus a
   bigger memory pool, fixed before the start. Jamboree's setting changes while playing on OpenGL, and dynamic resolution needs that. So our replay
   gives the game's targets a larger or smaller image and converts sizes and positions (`runtime/nvn/vk/vk_scale.inc`). The game's code, memory and shaders stay as they are.
   Dynamic resolution (`scale_dynamic`) builds on it.

## 6. Plan

| Phase | State |
| --- | --- |
| 1. Pair list | **passed** 2026-12-26: 100% of recorded pipelines against a floor of 97% |
| 2. Predictable libraries | **passed** 2026-12-26: no shader part compiled during Raceway entry, longest gap 3.0–3.8 s → 0.33–0.34 s |
| 3. Warm step in setup | **passed** 2026-12-27: a clean setup takes 6.8 minutes and survives cancelling, a driver crash and a hang |
| 4. Load by place | **passed** 2026-12-27: longest entry gap 0.25–0.26 s at Raceway, 0.17 s at Minigame Bay, 0.28 s at Galleria |
| 5. Missing parts | **passed** 2026-12-27: missing parts hold a frame for at most 32 ms in play. The first frame of a scene still waits, by design |
| 6. Cache file | **passed** 2026-12-27: 30 saves in a full party, none beside a frame over 25 ms |
| 7. Frame time | waits for the Legion Go or another slow computer |

Each phase ends with a check. Do not start the next one until it passes. Use matched replays, two runs per condition in
both orders, an empty application cache and no history. Record whether the driver's own cache was isolated.

### Phase 1: the pair list

- Make `shader_programs()` yield the stages of one program together, and write `pipeline-pairs.bin` beside the shader cache.
- Per record: vertex key, fragment key, flags and the archives that contain it. The archive list is our addition for
  section 5.1.
- Add lone shaders and compute programs, as he does.
- Add a report that compares the list with recorded histories. Count the pairs that need extra vertex outputs.
- **Passes when** it covers at least 97% of recorded pipelines, and the misses are listed by cause.
- **Done:** `tools/nxshader/nxs_pairs.py` (`write` and `report`). The records also have a geometry slot, and `exefs/main` is a
  source beside the archives. Setup does not run it yet, because nothing reads the list before phase 2.

### Phase 2: libraries that setup can predict

- In `vk_pipe.c`, remove `dfmt`, `has_depth` and `has_stencil` from the fragment part's key and create info. Confirm with
  the validation layer.
- Use one output union per vertex shader, filled from the pair list before any key is taken. Today the variant depends on
  the partner, and a shader can hold only 8 variants.
- Give parts a "building" state, so two threads never compile the same one and a draw can see that it is on its way.
- Add the low-priority optimized build that replaces a fast link.
- **Passes when** a prepared Raceway entry compiles no shader part inside a draw, with no validation errors and matching
  captures.
- **Done.** Part keys hold the shader and static state only. Every layout has the same sets and push constants. The list carries
  each vertex shader's output union, so the renderer needs no partner to compute it. `vk_pairs.c` builds the parts.
- Deferred pipeline creation (`NXRT_VK_DEFER_PIPELINES`) stayed off with libraries. Phase 5 removed it.

### Phase 3: the warm step

- `--prepare-vulkan-pipeline-cache` with `NXRT_VK_GPL=1` already builds every library on worker threads (phase 2). Make it the
  full step: all cores, progress on stdout.
- Run it at the end of setup. Give it its own receipt keyed by GPU, driver, cache id and release.
- Include his limits from the start: stall timeout, stuck list, free RAM floor, crash mark, not fatal.
- Destroy each library once it is in the cache. Setup does not need them all alive, so RAM stays low.
- Translate the shaders in `exefs/main` in setup as well.
- Move board and minigame translation from the background into setup. Keep `shader_jobs()` tied to cores and RAM rather
  than a fixed maximum of 4.
- Pack SPIR-V and reflection into one file. Phase 2 measured loose files as the main cost of reloading, so do this first.
- **Passes when** a clean install completes, reports its real time and disk use, and survives a cancel and resume.
- **Done.** `launcher/prepare.py` runs it all before Play, and the background step is gone. The start screen asks the game for its
  graphics card and driver at each Play, so a change prepares the parts again. The parts have their own cache file, which play only
  reads: rewriting 400 MB whenever play made a pipeline would have stopped the driver. AMD and Intel are still untested.

### Phase 4: loading by place

- At launch, load the shared set, including everything from `exefs/main`, behind a progress window. The game waits, as his does.
  (Not needed: the shared archives are read during boot and load the same way as a board's.)
- When an archive opens, load its libraries on workers above the priority of optimized builds.
- Drop a place's libraries after it closes only if RAM requires it.
- **Passes when** first visits with no history stay under 0.4 s at Raceway, Galleria and Minigame Bay (3 to 6 s now), and
  a warm launch adds no more than 5 s.

### Phase 5: missing pipelines

- Add the three answers from section 2.5, with counters for skips and waits by reason.
- Never compile a shader on the replay or recorder thread.
- **Passes when** a deliberately removed library causes no pause over 50 ms, and menus and one-time targets still match.
- **Done.** `vkp_graphics_draw` and `vkp_graphics_wait` in `vk_pipe.c`, the choice in `draw_pipeline` in `vk_replay.c`. A draw
  takes a part that is made or can be read from a cache. Workers compile anything else, both shaders side by side.
- **Differences from his:** we use his strict rule (every target of the pass must be drawn regularly) because menus draw many
  portraits once. A draw that writes memory or is counted by a query also waits, because the game may read the result.
  The full-screen budget is 33 ms, so that it and a 60 Hz frame make 50 ms.
- Compute stays on the drawing thread, as his does. Setup prepares all 14 recorded compute programs.

### Phase 6: cache file

- Split the file into base and new parts with an index. Save when an archive opens or a menu is shown, not during play.
- Save once the launch load finishes.
- **Passes when** no save overlaps a frame over 25 ms in a full party replay.
- **Done** in `vk_pcache.c`. A save waits for 12 frames in a row with at most 30 draws, and 20 s since the last one. It is skipped when
  the driver's data equals the file. Closing the game saves too.
- **Differences from his:** he asks his game whether a race is on. This game has no such single state, so we count draws: its loading
  screens draw 4 things a frame, boards and minigames hundreds. We need no index, because play never adds to setup's file. A
  killed game loses only optimized builds, which are made again in the background.

### Phase 7: frame time, only if measurements ask for it

- Measure the Legion Go and one AMD desktop. Split the frame into game, replay, recording and GPU.
- If recording limits it: turn on the recorder thread, then submit in parts, then record in chunks.
- **Passes when** the chosen change wins in both run orders on the slow machine.

## 7. What this replaces

Phase 4 passed, so these are gone rather than kept as a second path (2026-12-27): the route profiles
(`--prewarm-vulkan-profile`, `--prewarm-vulkan`) and the hand-picked archive list, installing a recorded history as a setup seed
(`--prewarm-vulkan-pipelines`, `--compile-vulkan-pipelines`), and the background board and minigame shader step.

Phase 5 removed the experiments it replaces (2026-12-27): the shader file prefetch and object worker (`NXRT_VK_SHADER_PREFETCH`,
`NXRT_VK_SHADER_PREPARE`), and pipelines created by the recorder or its compiler thread (`NXRT_VK_DEFER_PIPELINES`,
`NXRT_VK_DEFER_PIPELINE_WORKER`).

Keep the recorded history as he does: an extra list for what the game files cannot predict, loaded after the
libraries. Nothing recorded so far needs it. Minigame coverage is thin, so keep it until a wider sweep agrees. Keep the live
translator for shaders that are in none of the files.

## 8. Risks

| Risk | How we would see it | Answer |
| --- | --- | --- |
| Cache reads are slower than he reports | phase 4 timing | start loading earlier, or put boards in the launch set |
| A minigame draws with programs from an archive it did not open | none in 12 minigames. Repeat over a full Free Play sweep | load that archive's set with it |
| Earlier library tests were mixed (0.86 s against 1.06 s, then 0.81 s against 0.71 s) | phase 2 repeat | expected: the parts were compiled inside the draw. If prebuilt parts do not win, stop and reconsider |
| Fast-linked pipelines run slower on the GPU | GPU time before and after the swap | optimized build first for what is on screen |
| AMD driver hangs or crashes in the warm step | stall log | limits in phase 3, tested on AMD before release |
| No pipeline library support on a device | startup log | whole pipelines for the common render states of each pair |

## 9. Credit and licence

mkw-recomp is MIT, Copyright (c) 2026 Adrià. OpenJamboree is AGPL v3, and MIT code can be included in it. If code is
copied or closely adapted, keep his copyright notice and licence text, name the source file and commit in a comment, and
add an entry to `NOTICE.txt`. Some of his files adapt other projects and name them at the top (LAS Recomp, MacNativeGames,
totk-pc-recomp, Ryujinx). Carry those notices too. This study copies no code.

## 10. Files to read first

| Topic | His file | Ours |
| --- | --- | --- |
| Why pairs, and the prewarm | `runtime/gfx/vk/pipe/vk_pipe_pairs.c` | `runtime/nvn/vk/vk_pipe.c` (`pw_main`, `vkpl_prepare_setup`) |
| Library keys and fast link | `runtime/gfx/vk/pipe/vk_pipe_gpl.c`, `vk_pipe_internal.h` | `runtime/nvn/vk/vk_pipe.c` (`gpl_link`) |
| Waits, jobs, launch prewarm | `runtime/gfx/vk/pipe/vk_pipe_keys.c` | `runtime/nvn/vk/vk_defer.c` |
| Skip or wait | `runtime/gfx/vk/exec/vk_exec_draw.c` (`ONESHOT_WAIT_MS`) | `runtime/nvn/vk/vk_replay.c` (`bind_draw_pipeline`) |
| Cache file | `runtime/gfx/vk/pipe/vk_pipe_cache.c` | `runtime/nvn/vk/vk_pcache.c` |
| Writing the pair list | `tools/shaders/pipeline_pairs.py` | `tools/nxshader/nxs_archive.py` (`shader_programs`), `tools/nxshader/nxs_pairs.py` |
| Warm step in setup | `tools/prepare/warmstep.py` | `launcher/prepare.py` (`finish_pipeline_setup`) |
| Parallel recording | `runtime/gfx/vk/exec/vk_exec_par.c` | none |
