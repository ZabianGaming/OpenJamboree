The first release of OpenJamboree: an unofficial native Windows port of **Super Mario Party Jamboree** made by static
recompilation, built on SwitchRecomp by MZ Labs.

**You need your own copy of the game**, dumped from your own Switch: the base game (1.1.0, no update) as a `.nsp` or
`.xci` with your `prod.keys`, or a folder with `exefs/` and `romfs/`. This download contains no game code, assets,
keys or firmware.

## Install

1. Download `OpenJamboree-v1.0.0-Windows-x64.zip` below and unzip it into a folder of its own, for example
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
