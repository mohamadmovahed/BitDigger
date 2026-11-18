# BitDigger — Project Plan

BitDigger is a cross-platform (Linux and Windows) desktop tool for analyzing large binary files at the bit level.
It shows data as binary, hex, ASCII and BCD, with adjustable column widths, and provides analysis tools
(search, sort, and later descrambling, Viterbi decoding and more) through a plugin system.

## 1. Decisions

| Topic | Decision | Why |
|---|---|---|
| Language | **C++20** | Bit-level work on 100 GB files needs native speed, SIMD and threads. |
| GUI | **Qt 6.8 LTS (Widgets)** | Mature, native look on Linux and Windows, and custom-painted views scale to huge data. |
| Docking UI | **Qt Advanced Docking System** (LGPL) | Lets users arrange views, tool panels and results in tabs or side by side. |
| Build | **CMake + Ninja**, dependencies via **vcpkg** (manifest mode) | One build description for both OSes, reproducible dependency versions. |
| Compilers | GCC 13+ / Clang 17+ on Linux, MSVC 2022 on Windows | Full C++20 support. |
| File size target | **2–100 GB** | Requires 64-bit offsets, memory-mapping, background jobs with progress/cancel, and disk-backed results. |
| File access | **Read-only**; tool outputs go to new tabs or exported files | The source file is never modified. |
| Extensibility | **C++ plugins** (shared libraries) + **embedded Python** (pybind11 + NumPy) | Speed for built-in tools; quick scripting for one-off analyses. |
| Tests | **Catch2** (unit), **Google Benchmark** (performance), Qt Test (GUI smoke tests) | |
| Logging | **spdlog** | |
| CI | **GitHub Actions**: Ubuntu + Windows build, test, package on each push | Catches platform breakage early. |
| Packaging | Windows: **NSIS/WiX installer** via CPack + `windeployqt`. Linux: **AppImage** (plus `.deb` later) | Single-download install on both OSes. |
| License | Open source. Recommended: **GPL-3.0-or-later** (MIT also works) | All dependencies (Qt LGPL, ADS LGPL, pybind11 BSD, Catch2 BSL) are compatible with either. |

## 2. Architecture

```
┌────────────────────────────── GUI (Qt Widgets) ──────────────────────────────┐
│  BitView (binary/hex/ASCII/BCD panes)  │  Tool panels  │  Results tables     │
│  Ruler/offset gutter · minimap         │  Job progress │  Bookmarks/annot.   │
└───────────────▲───────────────────────────────▲────────────────▲─────────────┘
                │ reads visible bits            │ params         │ results
┌───────────────┴───────────────────────────────┴────────────────┴─────────────┐
│ core (no Qt GUI dependency)                                                  │
│  BitSource ── FileSource (mmap) · DerivedSource (tool output, temp file)     │
│            ── ViewSource (bit shift, reversal, inversion, row permutation)   │
│  Codecs: Binary · Hex · Octal · ASCII/encodings · BCD (configurable)         │
│  JobRunner: thread pool, chunking, progress, cancel                          │
│  ResultStore: disk-backed vectors of hits/indices                            │
│  Plugin API (ITool) ◄── C++ plugins (.so/.dll)  ◄── Python bridge (pybind11) │
└──────────────────────────────────────────────────────────────────────────────┘
```

### 2.1 Core data model
- Everything is a **bit stream**. Positions are `uint64_t` **bit offsets** (100 GB = 8×10¹¹ bits, well within 64 bits).
- `BitSource` interface: `bitLength()`, `readBits(offset, count, dst)`, `readBytesAligned(...)` fast path.
- `FileSource` memory-maps the file read-only (`mmap` / `CreateFileMapping`). On 64-bit systems the whole file is mapped;
  the OS page cache handles memory, so a 100 GB file does not need 100 GB of RAM.
- `ViewSource` applies cheap, non-copying transforms: start bit offset, MSB/LSB-first bit order, bit inversion,
  and row permutations (used by sort).
- Tools that create new data (descrambler, decoder) write a `DerivedSource` to a temp file that is itself memory-mapped,
  so any tool can run on the output of another. That gives pipelines such as *descramble → Viterbi → search*.

### 2.2 Display (BitView)
- Custom `QAbstractScrollArea` that paints **only the visible rows**, so rendering cost doesn't depend on file size.
- **Row width in bits**, any value (e.g. 7, 204, 1023). Not limited to multiples of 8, which matters for frame analysis.
- Configurable **group size** (spacing every N bits), **start offset** (bit shift), and synchronized panes:
  Binary · Hex · Octal · ASCII · BCD, any combination side by side.
- Bitmap mode: each bit shown as a black/white pixel at adjustable width. Frame structure and sync words show up
  as vertical stripes, which makes it the fastest way to find the frame length.
- Scrollbar workaround: `QScrollBar` uses 32-bit ints but a 100 GB file at 8 bits/row has ~10¹¹ rows,
  so the scrollbar position is scaled to a 64-bit row index.
- Selection by bit, copy as bin/hex/C array, bookmarks, colored annotations (search hits, fields).
- Status bar: offset as bit, byte+bit, and hex. Value of the selection as uint/int (BE/LE), float, BCD.

### 2.3 BCD codec (all variants selectable)
One configurable codec instead of hard-coded variants:
- **Digit code**: 8421 (standard), Excess-3, 2421 (Aiken), 5421, custom 16-entry table.
- **Nibble order**: high-first (packed BCD) or low-first (**TBCD**, GSM/3GPP).
- **Alignment**: byte, nibble, or **any bit offset** (unaligned).
- **Filler/sign nibbles**: e.g. 0xF filler (TBCD), 0xC/0xD sign (packed decimal), shown as markers.
- Invalid nibbles (A–F where not allowed) are highlighted.

### 2.4 Jobs and large-file handling
- Every analysis runs as a **Job** on a thread pool: the file is split into chunks, each chunk overlapping the next by
  (pattern length − 1) bits so no match is lost at a boundary.
- Progress bar, ETA and **Cancel** for every job; the UI never blocks.
- Results go to a **disk-backed ResultStore** (memory-mapped array) so 100 million hits don't exhaust RAM.
  Results tables are virtualized like the main view.

## 3. Analysis tools (v1)

### 3.1 Search
| Mode | Details |
|---|---|
| ASCII / text | Case-insensitive option, encodings (ASCII, UTF-8, UTF-16 LE/BE, EBCDIC), **any bit alignment**. |
| Hex | Byte pattern with `??` wildcards. |
| Binary | Bit pattern with `x` don't-care bits, e.g. `0111 1110 xx01`. |
| BCD | Digit string (e.g. an IMSI or phone number) in any BCD variant from 2.3, at any alignment. |
| Options | Allow up to N **bit errors** (Hamming distance), also search the **inverted** pattern, limit to a range. |

Implementation: unaligned search uses a 64-bit sliding window compared against the pattern with a mask
(bit-parallel, SIMD where useful). Tolerant search uses popcount on XOR. Hits are listed with offset,
alignment and error count, sortable, exportable to CSV, and clicking one jumps to it in the view.

### 3.2 Sort rows/frames
- A **frame** is a row of the current width (or a frame found by a sync word, later).
- Sort keys: one or more bit fields `(bit offset in frame, length, unsigned/signed, BE/LE, asc/desc)`.
- Output is a **permutation view**: only an index of `(key, frame number)` is sorted, not the data.
  For 100 GB inputs the index is sorted with an **external merge sort** on disk.
- Options: stable sort, **group identical keys** with counts, remove duplicates, jump from a sorted row to its
  original position.

### 3.3 Small built-in transforms (cheap, high value)
Bit reversal per byte/word, inversion, bit shift, differential decode, NRZ-I, Manchester decode, extract bit field
from every frame, frame stride/deinterleave. These are ViewSource transforms or simple plugins.

## 4. Plugin system (future tools)

```cpp
class ITool {
  virtual ToolInfo info() const = 0;                 // name, category, version
  virtual ParamSchema params() const = 0;            // auto-generates the settings form
  virtual ToolResult run(const BitSource& in, BitRange range,
                         const Params& p, JobContext& ctx) = 0; // progress, cancel
};
// ToolResult = new DerivedSource and/or annotations and/or results table
```
- Plugins are shared libraries found in a `plugins/` folder, loaded via `QPluginLoader`, with an ABI version check.
- The `ParamSchema` lets the GUI build the tool's settings panel automatically, so a new tool needs no GUI code.
- **Python bridge**: an embedded interpreter exposes `BitSource` as a NumPy array (bits or bytes) and allows Python
  tools that use the same `ITool` interface. Includes a script console.
- Tool chains (pipelines) can be saved and replayed.

### Planned future plugins
| Plugin | Notes |
|---|---|
| Descrambler | Additive (synchronous) and multiplicative (self-synchronizing) LFSR; polynomial + seed; presets (DVB, V.34, 802.11, SDH x⁷+x⁶+1, …). Also a **scrambler polynomial finder** (Berlekamp–Massey). |
| Viterbi decoder | Rate 1/n, constraint length K, generator polynomials, puncturing patterns, hard/soft decision, traceback depth. Presets (K=7 [171,133], etc.). |
| Frame sync finder | Autocorrelation and period detection to suggest the frame length and sync word. |
| CRC / checksum | Compute and verify; CRC parameter search (RevEng-style). |
| Deinterleaver | Block and convolutional. |
| Line codes | Manchester, Miller, NRZ-I, differential. |
| Statistics | Entropy plot, bit/byte histograms, run lengths. |
| Reed–Solomon, BCH, LDPC | Later; can wrap existing libraries. |

## 5. Repository layout

```
BitDigger/
├─ CMakeLists.txt, CMakePresets.json, vcpkg.json
├─ src/
│  ├─ core/        BitSource, mmap, codecs (bin/hex/ascii/bcd), search, sort, jobs, result store
│  ├─ plugin_api/  ITool, ParamSchema (public headers, stable ABI)
│  ├─ python/      pybind11 bridge
│  ├─ gui/         MainWindow, BitView, panels, results tables
│  └─ app/         main.cpp
├─ plugins/        built-in tools (each its own target)
├─ tests/          unit tests, benchmarks, sample binary files
├─ docs/
└─ .github/workflows/  Linux + Windows CI
```
`core` has no GUI dependency, so it can also back a command-line tool (`bitdigger-cli search …`) for batch jobs.

## 6. Milestones

| # | Milestone | Content |
|---|---|---|
| M0 | Skeleton | CMake/vcpkg setup, Qt window, CI building on Linux and Windows, packaging stubs. |
| M1 | Large-file viewer | mmap `FileSource`, virtualized BitView, binary + hex + ASCII panes, adjustable bit width, bit offset, 64-bit scrolling, go-to offset. Tested with a 100 GB sparse file. |
| M2 | Formats & navigation | BCD codec with all variants, bitmap mode, selection value inspector, bookmarks, MSB/LSB order, inversion. |
| M3 | Job framework + Search | Thread pool, progress/cancel, ResultStore, all search modes, results table. |
| M4 | Sort frames | Multi-key sort, external merge sort, permutation view, grouping. |
| M5 | Plugin API + transforms | `ITool`, auto-generated parameter forms, DerivedSource, pipelines; small transforms from 3.3. |
| M6 | Python scripting | Embedded interpreter, NumPy bridge, console, Python tools. |
| M7 | First advanced plugins | Descrambler + Viterbi decoder. |
| M8 | Release 1.0 | Installers, user documentation, performance tuning. |

## 7. Performance targets
- Open a 100 GB file in < 1 s (no full read at startup).
- Scrolling and resizing at 60 fps at any position in the file.
- Byte-aligned search close to disk speed; bit-unaligned search ≥ 1 GB/s on a modern 8-core CPU when the data is cached.

## 8. Open items
- Python is optional at build time, so a build without it stays small.
- Should project files (`.bitdigger`: view settings, bookmarks, annotations, pipelines) be saved next to the data file? Proposed: yes, as JSON.
