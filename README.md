# Dark Reign Advanced Renewal

A project to bring *Dark Reign: The Future of War* (and the *Rise of the Shadowhand* expansion) up to a modern play experience.

It is built on **GOG Dark Reign v1.4** and the core work of **DragDay7**'s C++ engine reconstruction, **[DragDay7/DarkReign](https://github.com/DragDay7/DarkReign)**.

| Main Menu | Gameplay |
| :---: | :---: |
| ![Dark Reign main menu](images/mainmenu.png) | ![Dark Reign gameplay](images/gameplay.png) |

## Goals

**The game's concept and balance stay as they are.** On top of that, the aim is a play experience on par with modern games:

- **Better in-game features and convenience:** controls, orders, production, unit management
- **Faster response:** input latency and rendering
- **Improved UI:** information display, menus, settings

Future goals:

- Higher-quality art and video
- A single settings collection for display, controls and game options

## Upstream

This repository is a fork of **[DragDay7/DarkReign](https://github.com/DragDay7/DarkReign)**. All of the work reconstructing the original v1.4 engine in C++ / SDL2 / OpenGL comes from DragDay7's project.

This fork has since moved the Windows build to **SDL3 / SDL3_mixer** and an **OpenGL 3.3 core** presenter.

- Preserving the original v1.4 experience faithfully is the role of DragDay7's repository; this repository adds improvements on top of it.
- Changes that also help the original project, such as bug fixes and compatibility work, are contributed back to DragDay7's repository separately.

## Build and play (Windows)

**Prerequisites:** Python 3.11+, CMake 3.24+, Visual Studio 2022 with C++ tools and Windows SDK (or Ninja), and an owned official GOG installation of *Dark Reign + Expansion* (v1.4).

Either the original packed v1.4 `dkreign.exe` or the unpacked executable from the GOG 1.4 hotfix is accepted.

```powershell
py -3 -B tools/project.py setup --install "C:\Games\Dark Reign" --target darkreign --parallel 1
```

Point `--install` to an unmodified GOG installation. Setup stages only the required game assets into `runtime/future-of-war` without modifying the original installation.

### Deploy to a play folder

Copy the build and the staged game data into a separate play folder. Only changed files are copied, and saves and settings in the play folder are never deleted or overwritten.

```powershell
py -3 -B tools/play_deploy.py --install "C:\Games\Dark Reign" --to "C:\Games\Dark Reign Advanced"
```

Then run `dkreign_Advanced.exe` from the play folder.

### Display & runtime options

Requires a desktop OpenGL 3.3+ driver (core profile).

- **Window & resolution:** Starts in a resizable 640×480 window by default. Press `Alt+Enter` to toggle borderless fullscreen.
- **CLI flags:** `--scale=1..4` (window size multiplier and gameplay pixel scale), `--fullscreen`, `--windowed`, `--borderless`, `--linear`, `--nearest`, `--no-mouse-capture`.
- **Mouse capture:** In windowed mode, middle-click releases the pointer and clicking inside the window captures it again.

### Test

```powershell
ctest --test-dir artifacts/build -C Release --output-on-failure
py -3 -B -m unittest discover -s tests
```

## Credits

- **DragDay7**: creator of the reconstructed engine, [DragDay7/DarkReign](https://github.com/DragDay7/DarkReign).
- **tacihon (Dowon)**: Dark Reign Advanced Renewal.
- Original *Dark Reign: The Future of War* created by Auran and published by Activision.

> Developed with AI assistance, with human direction, review, and testing.

## License and legal notice

The code, build system, tests, and tooling in this repository are licensed under the **GNU General Public License v3.0 or later** (`GPL-3.0-or-later`); see [LICENSE](LICENSE). Third-party notices (including vendored `zlib 1.0.4`) are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

*Dark Reign: The Future of War* is a trademark of its respective owners (Activision / Auran). This is an independent preservation and improvement project and is not affiliated with or endorsed by Activision or Auran. No commercial game assets, maps, audio, middleware DLLs, original binaries, or extracted binary data tables are distributed in this repository; a legitimately owned copy of the official GOG Dark Reign v1.4 release is required.
