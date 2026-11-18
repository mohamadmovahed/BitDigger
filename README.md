# BitDigger

Bit-level analyzer for large binary files, for Linux and Windows.

BitDigger memory-maps files of any size (tested with 100 GB) and shows them as binary, hex, octal or ASCII
with a row width of any number of bits — useful for finding frame structure in captured bit streams.
Search, sort, BCD, descramblers, Viterbi decoding and a plugin system are planned; see [docs/PLAN.md](docs/PLAN.md).

## Current features (milestones 0–1)

- Opens files of any size instantly (read-only memory mapping, 64-bit offsets throughout).
- One display format at a time: **Binary, Hex, Octal, ASCII** (`Ctrl+1` … `Ctrl+4`).
- Row width in bits, any value (`Ctrl+[` / `Ctrl+]` to adjust by 1, with `Shift` by 8); each format remembers its own width.
- Grouping (space every N bits) and bit shift (start rows at any bit) for frame alignment.
- Column ruler, offset gutter as hex byte offset, decimal bit offset or row number.
- Keyboard and mouse selection, click the gutter to select a row; selection length and value in the status bar.
- Go to offset (`Ctrl+G`): decimal, hex (`0x400`, `400h`) and byte.bit (`0x400.3`).
- Copy selection as displayed text, recent files, drag and drop, zoom (`Ctrl+=` / `Ctrl+-`, `Ctrl`+wheel).

## Building

Requirements: CMake 3.21+, Ninja, a C++20 compiler (GCC 13+, Clang 17+ or MSVC 2022) and Qt 6.4 or newer.
Catch2 v3 is used if installed, otherwise downloaded automatically.

### Linux (Ubuntu 24.04)

```sh
sudo apt install build-essential cmake ninja-build qt6-base-dev libgl-dev catch2
cmake --preset release
cmake --build --preset release
ctest --preset release
./build/release/src/app/BitDigger [file]
```

### Windows

Install Visual Studio 2022 (C++ workload) and Qt 6.8 for MSVC 2022 64-bit, then from a
*x64 Native Tools Command Prompt*:

```bat
set CMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
cmake --preset release
cmake --build --preset release
ctest --preset release
build\release\src\app\BitDigger.exe
```

`cpack --config build/release/CPackConfig.cmake` creates a ZIP with the Qt runtime included.

## Layout

```
src/core   Pure C++ core (no Qt): bit sources, memory mapping, formats, layout
src/gui    Qt Widgets UI: BitView (virtualized view), main window, dialogs
src/app    Executable entry point
tests      Catch2 unit tests and offscreen GUI tests
docs       Project plan
```

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).
