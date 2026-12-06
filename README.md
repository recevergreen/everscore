<img width="1072" alt="Screenshot 2025-05-14 at 11 52 25 AM" src="https://github.com/user-attachments/assets/32117233-1a84-4fb5-ba0b-d1c74ccb10da" />

# everscore
a network streaming score bug

This is a utility developed at The Evergreen State College to generate a responsive scorebug graphic for use in a livestreamed soccer, basketball, volleyball, and wrestling event. It enables a Daktronics All Sport 5000 scoreboard (in the hardware's Basketball mode) to drive a custom prerendered raytraced score bug. The graphics were rendered in Blender and then converted into filmstrips for display. In our current livestream configuration, the streaming computer and camera are situated at the top of the bleachers, while the scoreboard and game management computer are at the courtside game table. This distance is too long to run a physical cable, so we connect the scoreboard hardware controller to the game management computer via a serial to USB adapter (which requires a kernel driver), which is running an instance of everscore. This game management computer sends the current game state to a receiving instance of everscore over the network via UDP. Both instances display a visual score bug. Game state data can be entered manually if the automatic stream from the scoreboard is not available or is malfunctioning. This manually entered game state data can also be streamed to another everscore instance via UDP. Our goal is to make this a very flexible tool for our live sports production needs at the college, while being simple enough for students to be able to use easily.

# Requirements
Releases do not have any required packages, but to edit the source code yourself you will need these python packages, ideally in a Python 3.13 environment:

- pyside6 (qt6)
- pyserial
- scorebox-consoles
- pyinstaller

# Native build (C++ / SDL3)

The C++ port lives alongside the Python app (`src/`, `tests/`, `vendor/`, `cmake/`). It needs CMake 3.24+, Ninja and a C++20 compiler; Windows builds are cross-compiled from macOS with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (expected at `~/Code/llvm-mingw`, or set `LLVM_MINGW`).

```sh
vendor/build_deps.sh macos            # once: SDL3, SDL3_image, FreeType, HarfBuzz, SDL3_ttf (static)
cmake -S . -B out-rel -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out-rel                 # -> out-rel/everscore.app

vendor/build_deps.sh windows-x64
cmake -S . -B out-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/llvm-mingw.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build out-win                 # -> out-win/everscore.exe + media/

ctest --test-dir out-rel              # headless tests (protocol, packets, settings, session)
```

The build directories are `out*/` because PyInstaller uses `build/` and `dist/`.

- **NDI**: the runtime is loaded at run time. On macOS the build copies `libndi.dylib` into the app when the NDI SDK for Apple is installed. On Windows, install the NDI Runtime (or put `Processing.NDI.Lib.x64.dll` next to `everscore.exe`); without it the NDI button is disabled.
- **Hardware check**: `everscore_probe` lists serial ports; `everscore_probe auto --record game.bin` reads the console and records raw bytes; `everscore_probe --replay game.bin` replays a recording.
- **Screenshots**: `everscore --screenshot out.png [--manual] [--send] [--settings-page] [--settings s.json] [--state g.json]` renders one frame offscreen.
