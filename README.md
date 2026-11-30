<p align="center"><img src="docs/art/logo-512.png" alt="OpenJamboree logo" width="160"></p>

# OpenJamboree

An unofficial native PC port of **Super Mario Party Jamboree** (Nintendo Switch, v1.1.0) made by static
recompilation. The game's ARM64 code is translated to C and compiled into a Windows module on your own PC; a runtime
provides the Switch OS services, the GPU (as OpenGL), audio and video.

**You need your own dump of the game.** This repository contains no game code, assets, keys or firmware, and it never
downloads any. Everything the game needs is read from your dump at build time and run time, and the dump is never
copied into or merged with the project.

Built on **SwitchRecomp by MZ Labs** (AGPL v3), with fixes for this game. See [`NOTICE.txt`](NOTICE.txt).

## Status

| Area | State |
| --- | --- |
| Boot, intro movie, title screen | works |
| Saves | created and loaded; intro skippable once a save exists |
| Menus, Party Plaza hub, tutorial, balloon tour, mode list | works |
| Boards | all seven load and play their first turn; Mega Wiggler's Tree Party plays further (minigame and back, autosave), 55-60 FPS. Full 10-turn parties not played through yet |
| Minigames | 107 of 112 played to the results in Minigame Bay (the other 5 are locked on the test save) |
| Fast-forward | F8 cycles 1x, 2x and 4x on OpenGL, F10 goes back to 1x. Actual speed depends on the scene and hardware |
| Hotkeys | the F1 menu's Hotkeys tab lists the function keys and changes them (also `[Hotkeys]` in `Jamboree.ini`) |
| Motion minigames | play as one Joy-Con: press F9, then the right stick (IJKL) tilts and O shakes |
| Dialogs, text, dice counters, character previews | render (they were clipped away before) |
| Party Plaza flyover | continuous paving and softer fountain highlights on Windows OpenGL |
| Board spaces | render along the paths |
| Minigame select | roulette over the board (bonus, 1 vs 3, 2 vs 2 and 4-player rounds seen) |
| Button prompts | Follow the active Xbox or Nintendo Switch Pro Controller on Windows OpenGL, including the board turn menu and balloon destination selector |
| Known issues | first entry to some boards stalls for a few seconds; occasional small lag spikes; full parties and board events still to test (see the playtest log in the port notes) |

Full notes, every bug with its cause and fix, and the plan: [`docs/JAMBOREE_PORT.md`](docs/JAMBOREE_PORT.md).

## What you need

- Windows 10/11 x64, a GPU with OpenGL 4.6 (tested on an NVIDIA RTX 4060 Ti), about 15 GB free.
- Your own Super Mario Party Jamboree, dumped from your own Switch: the base game as a `.nsp` or `.xci` together with
  your `prod.keys`, or an unpacked folder with `exefs/` and `romfs/`. The port is made for the game as sold (its code
  reads 1.1.0, title version 0). Leave updates out: their code is different and isn't supported yet.

## Setup

**Release package (recommended).** Unzip `OpenJamboree-v<version>-Windows-x64.zip` and run `OpenJamboree.exe`. Its
start screen has **Play**, **Settings**, **Game files** and **Tools**, and works with the mouse, the keyboard or a
controller. The first time, **Set up the game** opens Game files: pick your game file and `prod.keys` (it finds
`prod.keys` where Ryujinx and the yuzu family keep it, and offers a Jamboree `.nsp`/`.xci` it finds in your usual
folders), then press **Set up**. It checks the copy in seconds, fetches GCC once (hash-checked), unpacks the game with
your keys and recompiles it (10 to 30 minutes the first time). After that, **Play** starts the game.

- **Settings**: fullscreen, console mode, language, resolution scale, texture filtering, shadows, the FPS limit and
  counter, the mouse and the button layout, saved to the game's `.ini` (most also change in game with F1).
- **Tools**: back up your saves, open the saves, game and log, create a desktop shortcut, check for updates, report a
  problem. A newer release is also offered at the top right of the start screen.
- Everything goes into `recompdata/` next to `OpenJamboree.exe`: the unpacked game in `dump/`, and the built game
  (`game/Jamboree.exe`) with its `.ini`, saves (`game/Jamboree_data/save/`), captures and caches in `game/`.
  `OpenJamboree.exe --play` starts the game without the start screen.

**Recomp Launcher.** The release carries [`recomplauncher.json`](recomplauncher.json): the launcher asks for the game
file (or folder) and your shared `prod.keys`, runs the same build as its setup step and plays the result. Keys and
the game stay on your PC.

**From source (developers).**

1. Run `recompiler\Install.bat` once. It downloads Python and GCC (hash-checked) into `deps\`. Then run
   `deps\python\python.exe _work\get_gxx.py` to add the C++ compiler the runtime needs, and build the runtime with
   `deps\python\python.exe recompiler\switchrecomp.py --build-runtime --cc deps\gcc\Library\bin\x86_64-w64-mingw32-gcc.exe`.
2. Build the start screen into this folder with `launcher\build_launcher.ps1` (needs the .NET 10 SDK).
3. Run `OpenJamboree.exe` and set up the game from Game files, the same as a release. A checkout works as a release:
   everything goes into `recompdata/`.

Saves go to `recompdata/game/Jamboree_data/save/`. Controls and options: [`README.txt`](README.txt) (F1 in game opens the settings menu: control options, the key list, and resolution and graphics settings that apply while playing).
Keyboard: arrows = D-pad, WASD = left stick, IJKL = right stick, U/O = stick clicks, X/Space = A, Z = B, C = X, V = Y,
Q = L, E = R, Enter = +, Backspace = -. F9 switches player 1 between a Pro Controller and one Joy-Con (motion games).
A confirms the selected Dice Block or balloon destination, X opens Look Around, and Y opens Board.
The keyboard equivalents are X/Space, C, and V. Press a button or move a stick to switch the active controller.
`pad_buttons=1` forces Switch positions on any controller. Setup supplies SDL3 for native controller detection.
F5 traces a frame, F6 records video, F7 captures a full-resolution PNG, F8 changes play speed on OpenGL and F10
returns to 1x. The window title shows the speed target. Starting a recording returns it to 1x. These are the defaults:
the F1 menu's Hotkeys tab changes them (F2 to F12, Insert, Delete, Home, End, Page Up/Down, Pause, Scroll Lock).
Hold Esc for 1.5 s to quit (a tap does nothing).

If the F1 menu has no Hotkeys tab, the game is launching an older runtime. Update the game executable
with the rebuilt runtime as described in the [developer guide](docs/DEVELOPER_GUIDE.md#2-building).

## Never commit or share

The `.gitignore` blocks these, but check `git status` before every push:

- the dump (`exefs/`, `romfs/`, `control.nacp`, any `.nsp/.xci/.nca/.nso/.nro`), keys, firmware
- anything under `recompdata/` or `games/`: the built game, `*_code.dll`, `*_build/` (the game's code as C), `*_data/`, saves
- shader caches, captures, screenshots, logs, `threads.txt`, `.hints`, the `_work/` symbol caches
- tokens or credentials of any kind

## What's in this folder

| | |
| --- | --- |
| `OpenJamboree.exe` | the start screen: Play, Settings, Game files, Tools |
| `recompdata/` | everything made for you: the unpacked game, the built game (`game/Jamboree.exe`), saves, settings, backups |
| `docs/` | port notes, the developer guide, regression checks, the logo |
| `launcher/` | the start screen's source (`app/`) and the setup, build and release scripts |
| `recompiler/` | the recompiler (SwitchRecomp) and the runtime it puts in each game (`bin/`) |
| `runtime/` | the runtime's source |
| `tools/` | helpers: the pinned downloads (`get_deps.py`), the shader translator, `replay.c` (offline draw replay) |
| `deps/` | downloaded tools: GCC, Python, SDL3 (not in git) |
| `_work/` | developer test scripts and the save library |

## Credits and licence

- SwitchRecomp by MZ Labs: recompiler, runtime and tools, AGPL v3 with the additional terms in `NOTICE.txt`. The
  SwitchRECOMP startup screen and notice stay as they are.
- The `OpenJamboree.exe` start screen is based on the launcher of [mkw-recomp](https://github.com/adriadam10/mkw-recomp)
  by adriadam10 (MIT): its layout and pages are the model for ours, rewritten in C#. The start screen links to it too.
- The `.nsp`/`.xci` setup and the Recomp Launcher manifest started from the
  [Fulixts/OpenJamboree](https://github.com/Fulixts/OpenJamboree) fork.
- Third-party components keep their own licences (listed in `README.txt` and next to each component).
- Upstream SwitchRecomp readme: [`docs/SWITCH2RECOMP_README.md`](docs/SWITCH2RECOMP_README.md).

Not affiliated with or endorsed by Nintendo. Super Mario Party Jamboree and all related names are trademarks of
Nintendo. This project contains none of Nintendo's code or assets.
