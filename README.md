<img width="1072" alt="Screenshot 2025-05-14 at 11 52 25 AM" src="https://github.com/user-attachments/assets/32117233-1a84-4fb5-ba0b-d1c74ccb10da" />

# everscore
a network streaming score bug

This is a utility developed at The Evergreen State College to generate a responsive scorebug graphic for use in a livestreamed soccer, basketball, volleyball, and wrestling event. It enables a Daktronics All Sport 5000 scoreboard (in the hardware's Basketball mode) to drive a custom prerendered raytraced score bug. The graphics were rendered in Blender and then converted into filmstrips for display. In our current livestream configuration, the streaming computer and camera are situated at the top of the bleachers, while the scoreboard and game management computer are at the courtside game table. This distance is too long to run a physical cable, so we connect the scoreboard hardware controller to the game management computer via a serial to USB adapter (which requires a kernel driver), which is running an instance of everscore. This game management computer sends the current game state to a receiving instance of everscore over the network via UDP. Both instances display a visual score bug. Game state data can be entered manually if the automatic stream from the scoreboard is not available or is malfunctioning. This manually entered game state data can also be streamed to another everscore instance via UDP. Our goal is to make this a very flexible tool for our live sports production needs at the college, while being simple enough for students to be able to use easily.

# Building

everscore 2.0 is a native C++ app built on SDL3 (`src/`, `tests/`, `vendor/`, `cmake/`). Releases are self-contained. Building it needs CMake 3.24+, Ninja and Xcode's command line tools; Windows builds are cross-compiled from macOS with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (expected at `~/Code/llvm-mingw`, or set `LLVM_MINGW`).

```sh
./build.sh                          # macOS: deps (first time), build, tests, ad hoc signature
./build.sh windows                  # Windows x64
./build.sh all --package            # both, plus release .zips in out-rel/package and out-win/package

./build.sh --sign auto --package    # macOS signed with the keychain's Developer ID
./build.sh --sign auto --dmg --notarize        # ...plus everscore.dmg, both notarized by Apple and stapled
./build.sh windows --win-cert cert.pfx         # Windows Authenticode (osslsigncode; EVERSCORE_WIN_CERT_PASSWORD)

./cleanup.sh                        # remove PyInstaller and native build output (--all: dependencies too)
```

Notarizing uses the `EVERSCORE_NOTARY` keychain profile, created once with the `updatepassword.sh` notary script (project name `everscore`, an app-specific password), or `--notarize OTHER_PROFILE`. The build directories are `out*/` because PyInstaller uses `build/` and `dist/`. Both apps use the same icon (`icon.icns`, `icon.ico`).

- **Validating a build** on another Mac or a Windows PC: `docs/VALIDATION.md` (also inside each package).
- **Logs**: each run writes `everscore.log` beside its settings (macOS `~/Library/Application Support/The Evergreen State College/everscore/`, Windows `%APPDATA%\The Evergreen State College\everscore\`).
- **NDI**: the runtime is loaded at run time. On macOS the build copies `libndi.dylib` into the app when the NDI SDK for Apple is installed. On Windows, install the NDI Runtime (or put `Processing.NDI.Lib.x64.dll` next to `everscore.exe`); without it the NDI button is disabled.
- **Console check**: `everscore_probe` lists serial ports; `everscore_probe auto --clock --record game.esr` shows how evenly the console sends the clock and records it; `everscore_probe --replay game.esr --clock` replays a recording.
- **Screenshots**: `everscore --screenshot out.png [--manual] [--send] [--settings-page] [--settings s.json] [--state g.json] [--packets p.txt] [--click x,y]` renders one frame offscreen.

# Python version (1.x)

The original PySide6/QML app (`everscore.py`, `main.qml`, `projection.qml`, the PyInstaller `.spec` files) is still in the repository root for reference. It speaks the same network protocol, so 1.x and 2.0 copies can send to each other, but only 2.0-to-2.0 links get direct delivery, which keeps the clock even over Wi-Fi. To run or package it you need these packages, ideally in a Python 3.13 environment:

- pyside6 (qt6)
- pyserial
- scorebox-consoles
- pyinstaller
