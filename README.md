<p align="center">
  <img src="docs/logo.png" alt="Project Kida" width="560">
</p>

# Project Kida

An unofficial native PC port of **Disney's Atlantis: The Lost Empire** (PlayStation, 2001, European version SCES-03533), built by **static recompilation** with the open-source [psxrecomp](https://github.com/RetroPortingToolKit/psxrecomp) toolkit, the same way as [Shaolin Recomp](https://github.com/Hotwire114/shaolin-recomp) and [Jailbreak Recomp](https://github.com/Hotwire114/jailbreak-recomp). The PlayStation game code is translated into C ahead of time and compiled for Windows. It isn't an emulator running the game image: the game runs as native code, which is what makes widescreen, high resolutions, a longer draw distance and the PC features below possible.

**You need your own copy of the game.** This repository contains no game code, no game assets and no Sony BIOS. The launcher reads your disc image, checks it's the supported European release, and compiles the native game on your PC from it. Nothing from the game is ever downloaded or distributed.

## Screenshots

| | |
| --- | --- |
| ![Outer Atlantis in 16:9](docs/screenshots/outer-atlantis.jpg) | ![Whitmore's Mansion in 16:9](docs/screenshots/mansion.jpg) |
| *Outer Atlantis in 16:9 at 1080p* | *Whitmore's Mansion: the 16:9 view shows more of the room, not a stretched picture* |
| ![The Cove](docs/screenshots/cove.jpg) | ![An achievement card in the Ice Trial](docs/screenshots/achievement-card.jpg) |
| *The Cove* | *An achievement card as you earn it* |
| ![The title menu with soft sides](docs/screenshots/title.jpg) | ![PC OPTIONS inside the game's Options screen](docs/screenshots/pc-options.jpg) |
| *The title menu stays 4:3, with a soft blur of itself at the sides* | *PC OPTIONS on Whitmore's chalkboard, inside the game's own Options screen* |
| ![The launcher](docs/screenshots/launcher.jpg) | ![The launcher's Achievements page](docs/screenshots/launcher-achievements.jpg) |
| *The launcher* | *Achievements in the launcher* |

### Draw distance: the PlayStation (top) and Project Kida (bottom)

![Draw distance comparison: Fire Trial, Ice Trial and Outer Atlantis](docs/screenshots/drawdist-comparison.jpg)

*The same moment in the Fire Trial, the Ice Trial and Outer Atlantis. Top: the PlayStation's own draw distance and detail. Bottom: **Draw distance Farthest** and **Detail Highest**. Scenery that used to fade out is drawn to the horizon, and distant buildings keep their textures instead of switching to flat, simple shapes.* Full-size pairs: [Fire](docs/screenshots/drawdist-fire.jpg), [Ice](docs/screenshots/drawdist-ice.jpg), [Outer Atlantis](docs/screenshots/drawdist-outer.jpg).

## Download and play

Get the latest **ProjectKida_x.y.z.zip** from the [Releases](../../releases) page, unzip it, and run `ProjectKida.exe`.

1. Optional: **Install folder** picks where the game goes (about 5 GB), on any drive. The default is `%LOCALAPPDATA%\ProjectKida`.
2. **Find your game (.cue)**: pick your own disc image (the .cue with its two .bin tracks, European version). A modified copy or a different game is turned away, and until your disc passes the check the launcher uses nothing from the game.
3. The first setup downloads the pinned build tools (about 210 MB from the psxrecomp project's public releases), then compiles the game on your PC's cores. This takes several minutes depending on your PC, only the first time. Keep the window open.
4. Press **Play**.

Requirements: Windows 10 or 11 (64-bit), about 5 GB of disk space, and an internet connection for the first setup. After that the game runs offline. Your saves are in the game folder's `saves\`. To move an installed game to another folder or drive later, choose **Game installation > Game folder**: saves, settings and build tools go with it.

Some antivirus programs (Norton, for example) hold a newly built, unsigned exe on its first launch, so the game looks frozen. Wait, or close it and press Play again, or add an exclusion for your game folder.

## What's new compared with the PlayStation version

### Frame rate and loading
- **60 Hz timing.** The European disc runs at 50 Hz, which gives 25 game frames a second. Project Kida runs it at 60 Hz, so the game draws 30 frames a second, as on a 60 Hz PlayStation.
- **Fast loading.** A level used to take about 10 seconds to load; now it's about 2.5. Music, speech and movies still play at normal speed. Can be switched off.
- **Smooth stage intros.** The camera fly-overs at the start of each level no longer stutter. The game gets extra CPU time for its heaviest frames and its sound uploads finish sooner.
- **Straight to the game.** The PlayStation's start-up screen is skipped, and **Intro** in the launcher skips the publisher logos (the default) or the opening film as well. With **Straight to title**, the title menu is up about 11 seconds after you press Play. The film is still in Special Features.

### Picture
- **Widescreen 16:9 and 21:9.** A real wider view of each level (not stretched): the scenery and characters at the sides are drawn, and the HUD keeps its shape. The pause and backpack screens fill the width too. The title and menus are painted for 4:3, so they stay 4:3 with a soft blur of themselves at the sides, and movies are enlarged to fill as much of the screen as they can.
- **Draw distance and detail.** **Draw distance** (Original, Far, Farthest) draws scenery up to four times further away, and **Detail** (Original, High, Highest) keeps objects' full, textured shapes much further from the camera instead of swapping them for flat, simpler ones. Far and Highest are the defaults. On a slow processor, setting both to Original gives about 15% more speed. See the comparison above.
- **Render resolution** from native up to 4K, **anti-aliasing** (FXAA, FXAA HQ) and **texture filters** (Sharp, Smooth, xBR). Window, borderless or fullscreen, and V-Sync.
- **Precise 3D.** Polygons keep their exact positions instead of the PlayStation's whole-pixel wobble, and textures no longer warp across walls and floors.
- **Sharp pause and backpack screens.** The game's frozen picture behind them is kept at your resolution instead of dropping to the PlayStation's.

### Controls
- **Button pictures that match what you play with.** The game's on-screen buttons (in hints and menus) follow the last thing you used: an Xbox-style controller shows A, B, X and Y, a PlayStation 4 or 5 controller its own shapes, and the keyboard the keys you've bound. Or pick one style in **Button pictures**. They're drawn by the launcher's own code, not taken from any game or controller maker.
- **Controllers.** Any Xbox-style or PlayStation controller works in the launcher and the game; the keyboard works alongside it.
- **Keyboard and mouse.** A PC keyboard layout out of the box (WASD), a classic layout (arrows), or your own keys. In the game's menus, point with the mouse, click to choose and right-click to go back.

### Achievements
- **18 achievements, 255 points.** One for each of the 13 levels, from Whitmore's training to saving Kida at the end of the story, plus finding a level's hidden green crystal, the green crystals of 7 levels and all 13 (which also opens the Model Viewer in Special Features), finding a hidden extra life, and **Crystal Charged**: combine a weapon with a crystal in the backpack, Milo's boomerang or Kida's staff.
- A small card at the top left of the game shows each one as you earn it, and **Pop-ups** under **Achievements** in the launcher turns the cards off. **Achievements** in the launcher lists them all with your progress and the date you earned each one. They're kept in `achievements.ini` in the game folder, and `achievements.json` there lists them with their points for other launchers.

### Quality of life
- **PC OPTIONS** inside the game's own Options screen, written on Whitmore's chalkboard: screen shape, resolution, smoothing, filter, draw distance, detail, button pictures and loading, all applied without leaving the game.
- **Install anywhere.** Choose the game's folder and drive before you install, or move it later from Game installation. A folder that already holds the game (after reinstalling Windows, say) is simply picked up.
- **Automatic updates.** The launcher checks GitHub for a new version when it starts, updates itself and rebuilds your game if the new version needs it. Your saves and settings are left alone. Turn it off in **Game installation > Automatic updates**.
- **Report a problem.** **Game installation > Report a problem** saves a zip to your Desktop with a picture of the launcher, the recent logs and your settings (no game data), to attach to a bug report. Nothing is sent anywhere by itself.

## Known limitations

- This is a public beta (0.9). Every level has been loaded and played, but the whole story hasn't yet been played through from start to finish on PC. Please report anything that goes wrong.
- Windows only, and only the European release (SCES-03533).
- The game's logic moves a fixed step every frame, so at 60 Hz timing it plays about a fifth quicker than on a European PlayStation (30 frames a second instead of 25), music included.
- The title, menus and loading cards are 4:3 pictures; at 16:9 they have blurred sides rather than more picture.
- The achievement card sits over the air and health display for the four seconds it's shown.
- 21:9 hasn't been fully tested.
- Some antivirus programs flag the launcher when it updates itself, because it is a new, unsigned program replacing itself. If yours does, allow the Project Kida folder.

## How it works (for the curious)

| Piece | What it does |
| --- | --- |
| `source/launcher.c` | The launcher: disc check, first-run setup, options, achievements, updates, Play. Its look is drawn in code (no game art). |
| `tools/setup_game.py`, `tools/stage_overlay_toolchain.py` | Verifies and unpacks the pinned psxrecomp framework and builds the generic recompiler. |
| `tools/install_game.py` | Recompiles `SCES_035.33` and the `OVERLAY.BIN` modules from your disc and builds the game. |
| `tools/disc.py` | Reads the disc image: the data track and the CD audio track. |
| `tools/overlay_profile.py`, `recipe/overlays.json` | Where each `OVERLAY.BIN` module is linked (addresses and SHA-256 digests only). |
| `recipe/widescreen-cull.toml` | Which of the game's off-screen checks are widened so the sides of a wide picture are drawn. |
| `source/atlantis_pc.c` | 60 Hz timing, fast loading, CPU time for heavy frames, widescreen pause and backpack screens, movies filling the screen, draw distance and detail, intro skip. |
| `source/at_window.cpp` | The window's shape and the mouse. |
| `source/at_pcmenu.c` | The PC OPTIONS page inside the game, and the mouse in the game's menus. |
| `source/at_prompts.c` | The button pictures: drawn in code at start, then swapped in for the game's own. |
| `source/at_achievements.c`, `at_achievements.h` | Achievements: what the game is watched for, the card, and `achievements.ini` / `achievements.json` (the list and points are shared with the launcher). |
| `source/at_recomplauncher.c`, `at_recomplauncher.h` | Reports achievements to RecompLauncher when it started the game (`RL_SESSION`); does nothing otherwise. Its list is `achievements-list.json`. |
| `source/at_pgxp_fast.h` | Speed: picks the runtime's Precise 3D routine for each instruction when the game is built instead of while it runs. Same results. |
| `source/runtime-CMakeLists.txt` | Builds the game; patches copies of the runtime's renderer and DMA files, turns on Precise 3D for the 3D routines and, for player builds, leaves out the developer debug port. |
| `recipe/toolkit.json` | The pinned build tools (URL, size, SHA-256). |

Building the launcher: `powershell -File Build-Launcher.ps1` (uses the clang that setup installs).

## Licence

The launcher and tools are LGPL-2.1-or-later; the Project Kida logo (`docs/logo.png`, `source/logo.png`) and icon are the project's artwork (see `LICENSE`). psxrecomp, SDL3 and zlib keep their own licences (`licences/`). Disney's Atlantis: The Lost Empire is © 2001 Disney; the PlayStation game was developed by Eurocom and published by Sony Computer Entertainment. This project is not affiliated with or endorsed by any of them.
