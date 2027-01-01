# OpenJamboree: project rules

Static recompilation of Super Mario Party Jamboree for Windows, built on SwitchRecomp by MZ Labs.
Public repo: https://github.com/ZabianGaming/OpenJamboree (remote name `github`). Port notes: `docs/JAMBOREE_PORT.md`.

These rules apply to every AI coding agent and person working in this repo (Claude Code, Codex/GPT, others).
`CLAUDE.md` only points here, so keep the rules in this one file.

## Git workflow (required)

- **Never push to `main`.** Not directly, not by force, not by merging a PR. The only exception is when the owner
  explicitly says to push or merge to main for that specific change. Approval for one change doesn't carry over.
- Every change goes on a **feature branch**, never on `main`. Reuse the branch that fits: while a development branch
  is active (its PR open or not yet opened), follow-on work for it goes on that same branch, across as many sessions
  and requests as it takes. Don't start a new branch per request.
- Start a new branch only when no open branch fits the work (all merged, or the work is a separate topic). Base it
  on the latest `main`: `git fetch github && git switch -c <type>/<short-name> github/main`
  (types: `fix/`, `feat/`, `docs/`, `chore/`, `perf/`). Before starting, check `git branch` and `gh pr list` for
  one to reuse.
- **Always push finished work.** When a change is done and verified, commit it, push the feature branch to `github`
  and open a pull request against `main` (`gh pr create --base main`) for the owner's manual review. Report the PR link.
  Don't leave finished work only on the local machine.
- GitHub branch protection on `main`: changes only through a pull request, applies to admins too, no force pushes,
  no deletion, review conversations must be resolved. Don't change these settings unless the owner asks. Even an
  owner-approved change to main goes in through its PR (`gh pr merge` only after the owner says to merge).
- A local `pre-push` hook (`.git/hooks/pre-push`) also rejects pushes to `main`. Don't bypass it, and never set
  `ALLOW_MAIN_PUSH=1` unless the owner explicitly approved that push.
- A branch can carry a broad topic (e.g. a round of playtest fixes). New commits on a branch with an open PR update
  that PR; push them and say so. Once a branch's PR is merged, don't reuse it: start a fresh one off `main`.
- Branches stacked on an unmerged branch are allowed when the work depends on it; say so in the PR, and merge in order.
- Commit messages: what changed and why. If your tool or session specifies attribution lines (a co-author trailer
  for commits, a footer for PR descriptions), add them.
- Never push the local branch `old-local-history`: it holds pre-publication history, including game logs.

## Documentation (required, every change)

Docs are updated in the same commit (or at least the same PR) as the change they describe, never "later". Before
every commit, check each of these and update what the change affects:
- `docs/JAMBOREE_PORT.md`:
  - section 1 **Status** table and its "Last updated" date: any area whose state changed;
  - section 2 **Bugs**: each bug fixed or investigated, with its evidence, cause and fix (new number for a new bug);
  - sections 3/4 **Features** and **Diagnostic switches**: every new key, `.ini` option or `SWR_*` variable;
  - section 7 **Playtest log** and **Owner manual checks**: everything seen in play, fixed or not, and the owner's
    verdicts when they come back;
  - section 8 **Next steps**: remove what is done, add what was found; sections 9/10 when coverage changes.
- `docs/CHANGELOG.txt`, OpenJamboree section at the top: one user-facing line per change.
- `README.md` (status table, setup, controls, hotkeys, options) when what a player sees or presses changes. It is
  the only readme; third-party licences go in `NOTICE.txt`.
- `docs/DEVELOPER_GUIDE.md` / `docs/REGRESSION.md` when a workflow, tool or regression check changes.
- This file when a rule changes.

A PR description lists which docs it updated. At the end of each request, report what the docs now say has
changed, so the owner can see they're current.

After each major Vulkan iteration, update the [Vulkan progress scorecard](docs/PLAN_NATIVE_GPU.md#61-progress-scorecard)
and its progress history. Give the owner the rough percentage, the verified milestone or finding, the main
open item and the next step. Report progress even when the percentage stays the same.

On `feat/vulkan-nvn`, treat "continue", "continue the next batch", and similar requests as instructions
to resume the next [milestone batch](docs/PLAN_NATIVE_GPU.md#milestone-batches). Carry the batch through
implementation, validation, and the branch update in the same turn where possible.

## What must never be committed (public repo)

`.gitignore` blocks these; still check `git status` and the staged file list before every commit:
- The owner's dump next to the repo (`../exefs`, `../romfs`, `../control`): never copy, commit or upload it.
- Nintendo data: the dump (`exefs/`, `romfs/`, control files), any Switch container/asset format, keys, firmware.
- Anything made from the game: `games/` (built exe/dll, `*_build/` C code, `*_data/` with dump copy and saves),
  shader caches, captures, screenshots, logs, `threads.txt`, `.hints`, and anything in `_work/`, which is local scratch and ignored as a whole.
- Secrets: API tokens, credentials, `.env`, keys/certificates.
- Personal data: the owner's email, Windows user name, local absolute paths. Scripts use paths relative to themselves.
- Game code quoted in docs (function names/addresses as facts are fine; generated C or disassembly is not).

## Vulkan renderer design (required for work under `runtime/nvn/`, `tools/nxshader/` and Vulkan setup)

Owner decision, 2026-12-26: the Vulkan renderer follows mkw-recomp's design (Mario Kart World,
https://github.com/adriadam10/mkw-recomp). `docs/MKW_RECOMP_STUDY.md` holds the design, the phases and what each must prove.
- **Setup compiles what the game's own files say it can draw. Play only joins finished parts.** Don't compile a shader
  inside a draw, and don't depend on a recorded history for something the files can predict.
- Before designing a change to shaders, pipelines, caches, uploads or command recording, read how mkw-recomp does it. Follow
  it, or write down in the study why this game needs something else.
- Fix the general flow. Don't add per-board or per-route profiles or fixes for loading pauses.
- Work through the study's phases in order. A phase starts only after the one before it passes its check.
- A longer one-time setup is acceptable when it makes play smoother. Measure on our own replays; his numbers are not proof.
- Keep his MIT notice when copying or closely adapting code, name the file and commit, and update `NOTICE.txt`.

## Build and test

- For an owner playtest update, run `tools/dev/playtest-build.ps1` on the source checkout they want to test. It applies a
  successful build when the game is closed and stages it when it is running. Use `-ApplyPending` after exit.
  To build for an isolated test, use `deps/python/python.exe tools/dev/build.py <output>`.
- Each feature branch has one playable install in the shared repository's `recompdata/branches/<branch>/`.
  Replace slashes in the branch name with hyphens (for example, `feat-vulkan-nvn`). The playtest build and run
  scripts use the current branch's folder by default, including from linked worktrees. Keep the branch executable,
  saves, configuration and caches there.
- Test builds stay in their own test folders, never in a branch's playable install or `recompdata/game`, and run with
  `-GameDir`. Use copies or versioned snapshots. The owner works on several parts of the project at once, and this
  keeps one branch's tests from overwriting another's.
- Test folders are temporary: test data can bloat the project past 50 GB. Delete one once its test is finished and the
  result is in the docs, and at the latest when its branch is merged. Keep one longer only while a test or an open bug
  needs it, and name it in that bug's entry. Delete only your own branch's test folders.
- Before deleting, check for links to shared folders (`deps`, `runtime`, `tools`) and remove the link itself first.
  Never delete live data: playable installs, saves (a `save-library`'s `checkpoints/` and the `playthrough/` copy the replay
  script uses), or tools and setup copies that current tests use. The rest of a `save-library`, such as `runs/`, is
  test output like any other.
  Move a worktree's own saves to the shared library before removing the worktree.
- Test from the source checkout and the branch's playable install; that is the main testing environment. Don't build release
  packages (`launcher/make_release.ps1`, output in `dist/`) as part of normal work. Build one only when setup or packaging
  changes, when the owner asks, or to test the full release process (install, setup, first Play) before a large feature
  branch goes to `main`. Delete the package and its unpacked folder once that test's result is recorded.
- `recompdata/game/` is the launcher install for `main`. Refresh it from `main` after an owner-approved merge.
  Retire the merged branch's playtest folder after the main build and any release steps succeed.
- Layout: `OpenJamboree.exe` and the docs at the top; `recompiler/` (switchrecomp.py, bin/ runtimes),
  `runtime/`, `launcher/` (start screen source in `app/`, setup and release scripts), `tools/` (developer build and test
  scripts in `tools/dev/`), `docs/`. Downloaded tools go in `deps/`, everything made for the player in `recompdata/`, and
  test output, logs and the save library in `_work/`; none of the three is committed. Keep new files in
  these folders rather than the top level.
- Run with `tools/dev/run.ps1 -Seconds N -Keys "t:vk,t:vk+vk@ms"`. Add `-ShotList "a,b" -Tag t` for specific F7
  captures. Usually one to three screenshots cover a visual check. Path to a board with a save: see `docs/JAMBOREE_PORT.md`.
- Test runs use background mode (the default in `run.ps1`, `SWR_BACKGROUND=1`): off-screen, never focused, muted,
  the owner's pad and keyboard ignored, so tests don't interrupt someone using the PC. Don't launch the game in the
  foreground (`-Foreground`, or `Recomp.exe` directly) unless the owner says it's fine at that time.
- Record each bug's evidence, cause and fix in `docs/JAMBOREE_PORT.md` in the same PR as the fix.
- Test in batches, at two levels (owner decision, 2027-01-01). Group related changes, each in its own commit:
  - After each change: build it, run the unit tests that cover it, and do one short background run that shows it works.
  - After each batch: one full pass over the boards, menus and minigames the changes can affect, on both renderers where it
    matters, with validation on for Vulkan. Write up the results, scorecard and PR text, and clean up, once for the batch.
  - Changes to shaders, pipeline caches, memory or saves get a full pass of their own, because their faults look like
    something else's. If a batch fails, its separate commits show which change did it.
  - Docs a change makes wrong (controls, options, rules) still go in that change's commit. Report a change as tested only after
    the batch pass.
- The docs in the repo are the lasting record; local test output is not. Write what a screenshot, log or measurement showed
  into the docs (scene, renderer, build, result), then delete the file in the same iteration. Don't make archive or
  evidence folders. Keep a file only while an open bug or an open owner check needs it, name it in that entry, and delete it when the
  entry closes.
- Compare against a fresh capture from the current build, never an old saved screenshot. An old one shows an old version, and
  using it can hide something that has broken since.
- When staging multiple replays of one build, share its binary snapshot on the same volume. Give each replay
  its own working saves and logs. Use a fresh shader cache for cold-load comparisons. See the developer guide.
- End each completed iteration with a [scratch cleanup pass](docs/DEVELOPER_GUIDE.md#end-of-iteration-scratch-cleanup).
  Record the result in the docs first. Preview and clear expendable replay artifacts, package
  staging folders, and temporary builds from the iteration. Check any older scratch folders used in the batch
  and clear artifacts that have been superseded. Keep checkpoints, saves, files an open bug names, and
  caches or builds the next batch needs. Record any large retained files and why they are still useful.
