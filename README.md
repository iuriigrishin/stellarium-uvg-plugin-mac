# Constellation Game Plugin for Stellarium

Interactive two-player graph game on IAU constellations: move tokens across
adjacent constellations while navigating game-theoretic winning/losing positions.
Uses [uvg-solver](https://github.com/akinshchikov/uvg-solver) as the game engine.

## What's New in This Fork

This fork adds full **macOS support** on top of upstream
[`v0.1.0`](https://github.com/akinshchikov/stellarium-uvg-plugin/releases/tag/v0.1.0)
(which was Linux-only) plus a round of HUD/UX polish:

- **macOS build support** — `scripts/stellarium-dev.sh` now works natively on
  macOS (previously Linux-only): no GNU-only tools (`sed -i`, `timeout`,
  `nproc`), correct `~/Library/Application Support/Stellarium` user data
  directory, and auto-detection of a Homebrew Qt5 install.
- **Fixed HiDPI/Retina rendering** — the HUD and sky labels rendered at
  roughly 2-3x the intended size (and overlapped) on Retina displays because
  of a double device-pixel-ratio scaling bug; text is now correctly sized.
- **Fixed a build break on newer Qt5** (Homebrew's `qt@5` 5.15.19) where
  `QString::length()` returns `qsizetype` instead of `int`.
- **Redesigned HUD** — smaller/legible text, per-player coloring of the
  played path (on both the sky view and the HUD list) so it's always clear
  who moved where, a dimmer background adjacency graph, and a dedicated
  bottom-left controls legend so keybinding hints don't crowd the
  game-state panel.
- **Progressive move reveal** — a move's WIN/LOSS verdict is only shown once
  the solver has resolved the *exact* distance to the end, instead of
  immediately revealing "LOSS in 10+" for positions the search hasn't
  finished counting.
- **Player display names** (`Alt+Shift+N`) and **typed moves by
  constellation name** (`Alt+Shift+M`) as alternatives to clicking.

See `git log` for the full commit history.

## Quick Start (macOS)

```bash
xcode-select --install                # if not already installed
brew install cmake git gettext qt@5
brew link gettext --force

git clone --recursive https://github.com/akinshchikov/stellarium-uvg-plugin.git \
  stellarium-uvg-plugin               # or your fork's URL
cd stellarium-uvg-plugin
./scripts/stellarium-dev.sh all
```

That's the whole install: the script clones a matching Stellarium source tree,
registers the plugin, builds everything, and launches it in an isolated
profile so any existing Stellarium setup on your machine is left untouched.
The first run compiles all of Stellarium and takes a while; after that,
`./scripts/stellarium-dev.sh run` starts instantly.

See [Building](#building) below for Linux, manual build steps, and
troubleshooting.

## Overview

**Vertices:** 88 IAU constellations (3-letter abbreviations)  
**Edges:** Adjacency by shared IAU boundary segment  
**Gameplay:**

- Choose a starting constellation
- Players alternate moving to unvisited adjacent constellations
- Optional target constellation: move into it to win immediately
- Blocked constellations: unplayable vertices
- No legal moves → current player loses

## Key Controls

### Global

| Key | Action |
| --- | --- |
| **Alt+G** | Toggle game overlay on/off |
| **Alt+Shift+R** | Start a random game |
| **Alt+Shift+C** | Enter custom game setup mode |
| **Alt+Shift+L** | Toggle graph type (point ↔ line adjacency) — restarts game |
| **Alt+F** | Toggle target mode on/off — restarts game |

### During Play

| Key | Action |
| --- | --- |
| **Click** | Move to an adjacent constellation |
| **X** | Make best-evaluation random move (uniform among tied-best moves) |
| **Y** | Make completely random legal move |
| **U** | Double node budget |
| **Shift+U** | Halve node budget |
| **Alt+F** | Toggle target mode on/off — restarts game |
| **Alt+Z** | Undo last move |

### Custom Game Setup (Alt+Shift+C)

| Key | Action |
| --- | --- |
| **Click** | Pick start → (pick target if enabled) → toggle blocked constellations |
| **Enter** | Skip target (when target enabled) / confirm and start game |
| **Esc** | Cancel setup |

### Solver

The solver uses a **node budget** for iterative-deepening minimax, matching
[uvg-solver](https://github.com/akinshchikov/uvg-solver)'s `SearchParams{.node_limit_ = N}`.
Default: **1024 nodes**.

Press **U** to double the node budget, or **Shift+U** to halve it. The search deepens iteratively until the
node budget is exhausted; all moves are classified as winning or losing, with
game-theoretic distance when resolved.

### Graph Types

Two constellation adjacency graphs are available:

- **Point-adjacency** (default): constellations sharing any boundary point are adjacent — more edges, denser graph.
- **Line-adjacency**: constellations sharing a boundary segment (line) are adjacent — fewer edges, sparser graph.

Press **Alt+Shift+L** to switch. The game restarts with the new graph.

### Target Constellation

When **target** is enabled (**Alt+F** to toggle), games include a target constellation:
reaching it wins immediately. When off, the only win condition is forcing the
opponent into a position with no legal moves.
Pressing **Alt+F** during normal play/idle toggles the setting and immediately
starts a new random game (same UX as **Alt+Shift+L**).

Random games pick the target automatically (with distance ≥ 3 from start).
In custom setup, the target step is skipped when the setting is off.

## Project Structure

```text
stellarium-uvg-plugin/
├── CMakeLists.txt                  # In-tree Stellarium plugin build
├── README.md
├── data/
│   ├── iau_constellations_88_point.uvg  # Point-adjacency graph (default)
│   └── iau_constellations_88_line.uvg   # Line-adjacency graph
├── extern/
│   └── uvg-solver/                 # Game engine (git submodule, C++23)
├── src/                            # In-tree plugin sources (static build)
│   ├── ConstellationGameModule.hpp
│   ├── ConstellationGameModule.cpp
│   ├── ConstellationGameModule_view.cpp
│   ├── ConstellationGameModule_input.cpp
│   ├── ConstellationGameModule_render.cpp
│   ├── GameStateModel.hpp
│   └── GameStateModel.cpp
└── .gitmodules
```

### Dependency: uvg-solver

Included as a git submodule at `extern/uvg-solver`:

- Provides `uvg::Graph`, `uvg::GameState`, `uvg::analyze_position()`
- Built as static library (`libuvg.a`)
- C++23, CMake 3.22+

## Building

Stellarium plugins must be built **inside the Stellarium source tree** — they are
statically linked into the Stellarium binary.  There is no stable external SDK, so
a pre-built `.so` from one Stellarium build will crash when loaded by a different one.

### Automated Quick Start (Minimum Actions)

One command to clone (if needed), register the plugin, configure/build Stellarium,
prepare an isolated profile, and launch:

```bash
./scripts/stellarium-dev.sh all
```

Useful variants:

```bash
# Set everything up but do not launch the GUI
./scripts/stellarium-dev.sh all --no-run

# Smoke-test launch for 20 seconds
./scripts/stellarium-dev.sh all --timeout 20

# Use an existing local Stellarium checkout (including a submodule checkout)
./scripts/stellarium-dev.sh all --stellarium-dir "$PWD/extern/stellarium"
```

The script patches Stellarium plugin registration safely (only if needed) and uses an
isolated profile by default (`/tmp/stellarium-home`) so your real Stellarium user data
(`~/.stellarium` on Linux, `~/Library/Application Support/Stellarium` on macOS) is
untouched.

`scripts/stellarium-dev.sh` supports both **Linux** and **macOS** natively (pure bash +
`awk`, no GNU-coreutils-only tools required, so it works with the BSD `sed`/`awk`/no-`timeout`
toolchain that ships with macOS). It auto-detects a Homebrew Qt5 install
(`brew --prefix qt@5`) and passes it to CMake via `-DCMAKE_PREFIX_PATH`, and it writes the
isolated profile to the correct per-OS Stellarium user directory. On Windows, use WSL with
the Linux instructions.

Git submodule checkouts for Stellarium are supported via `--stellarium-dir`, but
Stellarium is not supported as a normal CMake subproject (`add_subdirectory`).

### Prerequisites

| Dependency | Version |
| --- | --- |
| CMake | 3.22+ |
| GCC / Clang | 13+ / 17+ |
| Qt 5 | Core, Gui, Widgets, OpenGL, Charts, Script, … (see Stellarium docs) |
| Stellarium source | Same version as the target Stellarium binary |

Ubuntu 24.04 one-liner for all Stellarium build deps:

```bash
sudo apt install build-essential cmake git \
  qtbase5-dev qtbase5-private-dev libqt5svg5-dev libqt5opengl5-dev \
  libqt5charts5-dev qtscript5-dev qttools5-dev \
  libgps-dev zlib1g-dev
```

macOS (Homebrew) one-liner for all Stellarium build deps:

```bash
xcode-select --install   # if not already installed
brew install cmake git gettext qt@5
brew link gettext --force
```

`qt@5` is keg-only in Homebrew (not symlinked onto `PATH`), so either export it in your
shell profile or let `scripts/stellarium-dev.sh configure`/`all` auto-detect it:

```bash
# Apple Silicon
export PATH="$(brew --prefix qt@5)/bin:$PATH"
# Intel
export PATH="/usr/local/opt/qt@5/bin:$PATH"
```

Notes for Apple Silicon: QtWebEngine is unsupported/buggy on Qt 5.15.x for ARM — Stellarium's
CMake script detects this automatically and builds without it, which does not affect this
plugin.

### Manual Build (Advanced)

Prefer the automated script above — it works on both Linux and macOS. Use the steps
below only if you need manual control over patching/configure/build.

The `sed -i` commands in Step 3 and Step 7 use GNU sed syntax and will fail as
written on macOS (BSD sed requires `-i ''` and doesn't support GNU's multi-line
`N;N;a\` idiom used for the `StelApp.cpp` patch at all). On macOS, either run
`./scripts/stellarium-dev.sh register` to apply these two patches, or open
`CMakeLists.txt` / `src/core/StelApp.cpp` / `config.ini` in a text editor and add
the lines shown by hand. Step 5/6's `$(nproc)` should become `$(sysctl -n hw.ncpu)`,
and Step 7's `~/.stellarium` should become
`~/Library/Application\ Support/Stellarium`.

- **Step 1:** Clone Stellarium source (matching your target version).

Verified on the latest release at the time of writing: **Stellarium `v25.4`**
(released **2025-12-29**).

```bash
STELLARIUM_VERSION=v25.4   # update if a newer release is available
git clone --depth 1 --branch "$STELLARIUM_VERSION" \
  --recurse-submodules --shallow-submodules \
  https://github.com/Stellarium/stellarium.git /tmp/stellarium-src
```

- **Step 2:** Clone this plugin into the source tree:

```bash
cd /tmp/stellarium-src/plugins
git clone --recursive https://github.com/akinshchikov/stellarium-uvg-plugin.git ConstellationGame
```

- **Step 3:** Register the plugin (two one-line patches):

```bash
cd /tmp/stellarium-src

# Add to plugin list (CMakeLists.txt, after the "demo plugins" section)
sed -i '/^ADD_PLUGIN(SimpleDrawLine 0)/a ADD_PLUGIN(ConstellationGame 1)' CMakeLists.txt

# Add Q_IMPORT_PLUGIN (StelApp.cpp, next to the other plugins)
sed -i '/#ifdef USE_STATIC_PLUGIN_VTS/{
N
N
a\
\n#ifdef USE_STATIC_PLUGIN_CONSTELLATIONGAME\nQ_IMPORT_PLUGIN(ConstellationGameStelPluginInterface)\n#endif
}' src/core/StelApp.cpp
```

- **Step 4:** Configure Stellarium (with only the game plugin enabled):

```bash
cd /tmp/stellarium-src
cmake -S . -B build \
  -DENABLE_SHOWMYSKY=OFF \
  -DENABLE_XLSX=OFF \
  -DUSE_PLUGIN_CONSTELLATIONGAME=ON \
  -DUSE_PLUGIN_ANGLEMEASURE=OFF -DUSE_PLUGIN_ARCHAEOLINES=OFF \
  -DUSE_PLUGIN_CALENDARS=OFF -DUSE_PLUGIN_EQUATIONOFTIME=OFF \
  -DUSE_PLUGIN_EXOPLANETS=OFF -DUSE_PLUGIN_LENSDISTORTIONESTIMATOR=OFF \
  -DUSE_PLUGIN_METEORSHOWERS=OFF -DUSE_PLUGIN_MOSAICCAMERA=OFF \
  -DUSE_PLUGIN_NAVSTARS=OFF -DUSE_PLUGIN_NOVAE=OFF \
  -DUSE_PLUGIN_NEBULATEXTURES=OFF \
  -DUSE_PLUGIN_OBSERVABILITY=OFF -DUSE_PLUGIN_OCULARS=OFF \
  -DUSE_PLUGIN_ONLINEQUERIES=OFF -DUSE_PLUGIN_POINTERCOORDINATES=OFF \
  -DUSE_PLUGIN_PULSARS=OFF -DUSE_PLUGIN_QUASARS=OFF \
  -DUSE_PLUGIN_REMOTECONTROL=OFF -DUSE_PLUGIN_REMOTESYNC=OFF \
  -DUSE_PLUGIN_SATELLITES=OFF -DUSE_PLUGIN_SCENERY3D=OFF \
  -DUSE_PLUGIN_SKYCULTUREMAKER=OFF \
  -DUSE_PLUGIN_SOLARSYSTEMEDITOR=OFF -DUSE_PLUGIN_SUPERNOVAE=OFF \
  -DUSE_PLUGIN_TELESCOPECONTROL=OFF -DUSE_PLUGIN_TEXTUSERINTERFACE=OFF \
  -DUSE_PLUGIN_VTS=OFF \
  -DUSE_PLUGIN_HELLOSTELMODULE=OFF -DUSE_PLUGIN_SIMPLEDRAWLINE=OFF
```

- **Step 5:** Build the plugin only (fast validation):

```bash
cmake --build /tmp/stellarium-src/build --target ConstellationGame-static -j$(nproc)
```

- **Step 6:** Build Stellarium:

```bash
cmake --build /tmp/stellarium-src/build --target stellarium -j$(nproc)
```

- **Step 7:** Install data and run:

```bash
mkdir -p ~/.stellarium/modules/ConstellationGame/data
cp /tmp/stellarium-src/plugins/ConstellationGame/data/*.uvg \
   ~/.stellarium/modules/ConstellationGame/data/

# Enable plugin on startup (if config already exists)
grep -q 'ConstellationGame' ~/.stellarium/config.ini 2>/dev/null || \
  sed -i '/\[plugins_load_at_startup\]/a ConstellationGame = true' ~/.stellarium/config.ini

# Run the custom-built Stellarium
/tmp/stellarium-src/build/src/stellarium
```

### clang-format Checks (Source Files)

Check formatting of all plugin C++ source/header files (no changes written).
This uses `clang-format` (LLVM/Clang tooling), not the `clang` compiler:

```bash
find src -type f \( -name '*.cpp' -o -name '*.hpp' \) -print0 | xargs -0 clang-format --dry-run --Werror
```

Optional auto-fix:

```bash
find src -type f \( -name '*.cpp' -o -name '*.hpp' \) -print0 | xargs -0 clang-format -i
```

## How It Works (In-tree Build)

The plugin's `CMakeLists.txt` requires being built from inside Stellarium's
source tree (it checks for `TARGET AllStaticPlugins` and errors otherwise).

- **In-tree:** builds a static library (`libConstellationGame.a`) and registers
  itself with the `AllStaticPlugins` target via `-DQT_STATICPLUGIN`. This is
  the same mechanism every official Stellarium plugin uses.

## File Format: UVG1 Constellation Graph

```text
UVG1
v And
v Ant
v Aps
...
e And Cas
e And Per
e Ant Hya
...
```

- Vertices: IAU 3-letter abbreviations
- Edges: Undirected adjacency (shared boundary)
- Parsed by `uvg::load_graph_from_uvg1_file()`

## License

GPL-2.0-or-later (Stellarium plugin) · Apache-2.0 (uvg-solver)

## References

- [Stellarium](https://stellarium.org/)
- [uvg-solver](https://github.com/akinshchikov/uvg-solver)
- [Undirected Vertex Geography](https://en.wikipedia.org/wiki/Geography_(game))
