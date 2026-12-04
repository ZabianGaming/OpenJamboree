OpenJamboree 1.0.3: clearer setup and crash messages, better bug reports, and RecompLauncher fixes. OpenJamboree is
an unofficial native Windows port of **Super Mario Party Jamboree** made by static recompilation, built on
SwitchRecomp by MZ Labs.

**You need your own copy of the game**, dumped from your own Switch: the base game (1.1.0, no update) as a `.nsp` or
`.xci` with your `prod.keys`, or a folder with `exefs/` and `romfs/`. This download contains no game code, assets,
keys or firmware.

## Updating

- From 1.0.1 or 1.0.2: press **Update** on the start screen (or **Tools > Update to v1.0.3**). Your game build, saves
  and settings stay; the next Play puts the new game runtime in, in seconds, without recompiling.
  **Tools > Undo the last update** goes back.
- From 1.0.0: close OpenJamboree, unzip this zip over your folder (replace all files), run `OpenJamboree.exe` and
  press **Play**.
- RecompLauncher installs it by itself. It needs **RecompLauncher 0.90.0-beta.68 or newer**: older versions stop
  setup after 5 minutes ("Its setup step took too long"), and setup now tells you to update the launcher right away.

## What's new in 1.0.3

**Setup**
- A copy whose game code OpenJamboree doesn't support is turned down in seconds, before the 5 GB unpack, and the
  message says which version of the game your copy is.
- If the game's data (romfs) is incomplete (a wrong folder, a half unpacked package), the game says what's missing
  and to set it up again, instead of closing with "svcBreak".
- Setup writes `recompdata\setup.log`, so a failed install leaves a file to attach to a report.

**RecompLauncher**
- Easy Setup asks for `prod.keys` as a file for this game (RecompLauncher 0.95 no longer shares one across games),
  and offers `title.keys`, only needed when a `.nsp` has no ticket.
- Easy Setup checks that the picked game is Super Mario Party Jamboree by its title ID, which also gives it the
  launcher's Verified Copies mark.
- Launchers older than 0.90.0-beta.68 get a message to update straight away instead of a 5-minute wait.

**Crashes and bug reports**
- **Tools > Report a problem** fills in your OpenJamboree version, graphics card and Windows version, and opens the
  folder with the log selected, ready to attach.
- The game log now starts with your PC, the build and any settings you changed, and logs the video driver's own
  warnings. Starting the game again keeps the run before as `Jamboree.prev.log`.
- A crash inside the graphics driver now says so and names the driver file.
- `crash_dump=1` under `[Debug]` in `Jamboree.ini` (off by default) writes a small `crash_*.dmp` on a crash, for
  the rare report the log alone can't explain. It holds call stacks, not the game's memory.
- **AMD and Intel graphics** haven't been tested yet. On those cards the game says so once; if something goes
  wrong, a report with the log is the best way to get it fixed.

## Install

1. Download `OpenJamboree-v1.0.3-Windows-x64.zip` below and unzip it into a folder of its own, for example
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

- Tested on Windows 11 with an NVIDIA RTX 4060 Ti only. An AMD Radeon RX 9070 crashed about 3 seconds in for one
  player (issue #32); this release's crash report is meant to find out why. Reports from AMD and Intel are welcome.
- The first visit to some boards stalls for a few seconds, and new scenes can hitch once while their shaders compile.
- Full 10-turn parties and later board events haven't been played through in testing yet.
- Only the base game 1.1.0 is supported. Game updates (2.x) and other base builds aren't yet; setup uses the base
  game even if your file includes an update.

Found a problem? Use **Tools > Report a problem** on the start screen and attach the log it shows.

## Credits

SwitchRecomp by MZ Labs (AGPL v3, see `NOTICE.txt`). The start screen is modelled on the launcher of
[mkw-recomp](https://github.com/adriadam10/mkw-recomp) by adriadam10, and the `.nsp`/`.xci` setup and RecompLauncher
support started from the [Fulixts/OpenJamboree](https://github.com/Fulixts/OpenJamboree) fork. Thanks to Xarishark
for the RecompLauncher per-game keys update.

Not affiliated with or endorsed by Nintendo.
