OpenJamboree 1.0.4: a fix for the AMD crash at start, and support for launch copies of the game (1.0.0) with
their 1.1.0 update. OpenJamboree is an unofficial native Windows port of **Super Mario Party Jamboree** made by static
recompilation, built on SwitchRecomp by MZ Labs.

**You need your own copy of the game**, dumped from your own Switch, as a `.nsp` or `.xci` with your `prod.keys`, or
a folder with `exefs/` and `romfs/`. The port needs the game's 1.1.0 code: newer copies have it already, and a launch
copy (1.0.0) works together with its 1.1.0 update. This download contains no game code, assets, keys or firmware.

## Updating

- From 1.0.1 or later: press **Update** on the start screen (or **Tools > Update to v1.0.4**). Your game build, saves
  and settings stay; the next Play puts the new game runtime in, in seconds, without recompiling.
  **Tools > Undo the last update** goes back.
- From 1.0.0: close OpenJamboree, unzip this zip over your folder (replace all files), run `OpenJamboree.exe` and
  press **Play**.
- RecompLauncher installs it by itself. It needs **RecompLauncher 0.90.0-beta.68 or newer**.

## What's new in 1.0.4

**AMD graphics**
- AMD cards (reported on the RX 9070 and RX 7800 XT) crashed about 3 seconds after start. The cause was found and
  this release works around it. AMD still hasn't been tested here, so if it still happens on your card, please
  report it with the log (issue #32).

**Setup**
- Launch copies of the game (version 1.0.0) can be set up together with the game's **1.1.0 update**: on the start
  screen, Game files, "Add the 1.1.0 update...", or the new optional update row in RecompLauncher. A file that has
  the update inside works too. Setup checks your copy and update in seconds and says exactly what to add if
  something is missing.
- An unpacked 1.0.0 folder is told to use the `.nsp`/`.xci` with the update instead, since an update can't be added
  to a folder.

## Install

1. Download `OpenJamboree-v1.0.4-Windows-x64.zip` below and unzip it into a folder of its own, for example
   `C:\Games\OpenJamboree` (not inside Program Files).
2. Run `OpenJamboree.exe`. If Windows shows **Windows protected your PC**, choose **More info**, then **Run anyway**:
   the program isn't code-signed.
3. Press **Set up the game**, pick your game file and `prod.keys`, and press **Set up**. It unpacks your game, fetches
   the compiler once and recompiles the game on your PC (10 to 30 minutes the first time).
4. Press **Play**.

Keep your dump where it is: the game reads its data from it every time it runs. RecompLauncher can install it too,
through the `recomplauncher.json` in the zip.

## What's in it

- The start screen: Play, Settings (graphics, controls, display), Game files (setup from `.nsp`/`.xci` or a folder),
  Tools (save backups, desktop shortcut, updates, bug reports). Mouse, keyboard or controller.
- Xbox and Nintendo Switch Pro Controllers, with button prompts that follow the controller in use, and keyboard
  controls.
- The F1 menu in game: resolution scale up to 400%, texture filtering, shadows, an FPS limit (30, 60, 90, 120 or
  unlimited) and counter, mouse camera options, and a Hotkeys tab to change the function keys.
- Fast-forward (F8, back to 1x with F10), screenshots, video recording, and motion minigames as one Joy-Con (F9).
- All seven boards load and play; 107 of 112 minigames were played to their results in testing.

## Known issues

- Tested on Windows 11 with an NVIDIA RTX 4060 Ti only. The AMD fix above couldn't be tested on AMD hardware;
  reports from AMD and Intel are welcome.
- The first visit to some boards stalls for a few seconds, and new scenes can hitch once while their shaders compile.
- Full 10-turn parties and later board events haven't been played through in testing yet.
- Game updates 2.x aren't supported yet: setup needs the 1.1.0 code (a newer base game, or 1.0.0 plus the 1.1.0
  update).

Found a problem? Use **Tools > Report a problem** on the start screen and attach the log it shows.
