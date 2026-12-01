OpenJamboree 1.0.1: an in-place Update button on the start screen, a download half the size, and a fix for updating
by unzipping over your folder. OpenJamboree is an unofficial native Windows port of **Super Mario Party Jamboree**
made by static recompilation, built on SwitchRecomp by MZ Labs.

**You need your own copy of the game**, dumped from your own Switch: the base game (1.1.0, no update) as a `.nsp` or
`.xci` with your `prod.keys`, or a folder with `exefs/` and `romfs/`. This download contains no game code, assets,
keys or firmware.

## What's new in 1.0.1

- **Update button.** From this version on, the start screen installs new releases itself: when one is out, press
  **Update** at the top right (or **Tools > Update to ...**). It downloads the release, checks it against the SHA-256
  GitHub publishes, installs it over your folder and restarts. Your game build, saves, settings and the compiler stay.
  **Tools > Undo the last update** goes back to the version it replaced.
- **Smaller download:** 36 MB instead of 65 MB.
- **Updating by unzipping now works:** Play sees the game was built by another release and brings it up to date
  first (seconds when only the game runtime changed).
- **Recomp Launcher:** Play waits for the game, so the launcher times sessions, backs up saves and sees crashes; launch
  options are passed on, and the game's page shows its settings and requirements.
- The FPS limit is always written as `fps_limit=60` (an old `1` is read as 60). Create a desktop shortcut works
  without Windows Script Host.

## Updating from 1.0.0

1.0.0 can't install updates itself, so this one time: close OpenJamboree, unzip the 1.0.1 zip over your existing
folder (replace all files), then run `OpenJamboree.exe` and press **Play**. It updates the game build from the copy it
kept (no need to pick your game file again) and starts the game. Later releases install with the Update button.

## Install

1. Download `OpenJamboree-v1.0.1-Windows-x64.zip` below and unzip it into a folder of its own, for example
   `C:\Games\OpenJamboree` (not inside Program Files).
2. Run `OpenJamboree.exe`. If Windows shows **Windows protected your PC**, choose **More info**, then **Run anyway**:
   the program isn't code-signed.
3. Press **Set up the game**, pick your game file and `prod.keys`, and press **Set up**. It unpacks your game, fetches
   the compiler once and recompiles the game on your PC (10 to 30 minutes the first time).
4. Press **Play**.

Keep your dump where it is: the game reads its data from it every time it runs. The Recomp Launcher can install it
too, through the `recomplauncher.json` in the zip.

## What's in it

- The start screen: Play, Settings (graphics, controls, display), Game files (setup from `.nsp`/`.xci` or a folder),
  Tools (save backups, desktop shortcut, update check, bug reports). Mouse, keyboard or controller.
- Xbox and Nintendo Switch Pro Controllers, with button prompts that follow the controller in use, and keyboard
  controls.
- The F1 menu in game: resolution scale up to 400%, texture filtering, shadows, an FPS limit (30, 60, 90, 120 or
  unlimited) and counter, mouse camera options, and a Hotkeys tab to change the function keys.
- Fast-forward (F8, back to 1x with F10), screenshots, video recording, and motion minigames as one Joy-Con (F9).
- All seven boards load and play; 107 of 112 minigames were played to their results in testing.

## Known issues

- The first visit to some boards stalls for a few seconds, and new scenes can hitch once while their shaders compile.
- Full 10-turn parties and later board events haven't been played through in testing yet.
- Tested on Windows 11 with an NVIDIA RTX 4060 Ti only. AMD and Intel graphics are untested: reports are welcome.
- Game updates (2.x) aren't supported yet; setup uses the base game even if your file includes an update.

Found a problem? Use **Tools > Report a problem** on the start screen and attach the game's log.

## Credits

SwitchRecomp by MZ Labs (AGPL v3, see `NOTICE.txt`). The start screen is modelled on the launcher of
[mkw-recomp](https://github.com/adriadam10/mkw-recomp) by adriadam10, and the `.nsp`/`.xci` setup and Recomp Launcher
support started from the [Fulixts/OpenJamboree](https://github.com/Fulixts/OpenJamboree) fork.

Not affiliated with or endorsed by Nintendo.
