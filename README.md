<img alt="autodrums logo" width="256" src="img/autodrums.png">

A randomized drum machine.

Play non-repeating drum beats: a 7×16 step sequencer whose steps can be
skipped, rested and re-voiced at random, so no two passes sound the same —
in amounts you control.

This can be used for:

* Creating a drum track for twelve tone music intended to be used for modern dance.
* Generating audio that can be sampled and sliced.
* Listening to experimental jazz drums for hours and hours on end.

## It plays out of the box

autodrums ships with a small synthesized kit (kick, snare, hats, crash, tom,
ride). With no sample library installed every lane falls back to it, so the
pads and the transport make sound immediately. Point the app at a real
library when you have one and it pools those instead — **RELOAD SAMPLES**
re-scans the folder without restarting.

## Samples (optional)

The drum hits come from the royalty-free
[MusicRadar drum samples](https://cdn.mos.musicradar.com/audio/samples/musicradar-drum-samples.zip)
and are not bundled with the application. Download and extract the archive to
one of these directories:

* `$XDG_DATA_HOME/autodrums/samples` (usually `~/.local/share/autodrums/samples`)
* `~/.var/app/io.github.wegweg7979.autodrums/data/autodrums/samples` (flatpak data dir)
* `./musicradar-drum-samples` or `./samples` next to the executable

You can also point the app at a directory with `AUTODRUMS_SAMPLES=/path/to/samples`.
For a flatpak install, `flatpak/fetch-samples.sh` downloads and verifies the archive
straight into the flatpak data directory.

Files are pooled by instrument from their names (and, failing that, their
folder names): `kick`, `snare`/`snr`/`rim`/`clap`/…, `tom`, `ride`/`cymbal`,
`crash`/`trash`/`china`, closed hats (`clhat`, `clsd`, `pdhat`, plain `hat`)
and open hats (`ophat`, `open … hat`, `hlfop`). WAV, OGG, FLAC and MP3 are
accepted (case-insensitive); files with `loop` or `bpm` in the name are
skipped. On the MusicRadar library that pools 909 of its 934 WAVs (the rest
are percussion/FX one-shots with no lane). Files are loaded lazily — scanning
the library only reads names, audio data is fetched the first time a sample
actually plays.

## Qt GUI (recommended)

Requirements: Qt 6 (Core, Gui, Qml, Quick, QuickControls2), SDL2_mixer,
`pkg-config`, CMake, Ninja or Make, and a C++20 compiler.

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
./build/autodrums
```

The window follows the live Omarchy theme (colours, font, Hyprland rounding)
when present, and falls back to a dark palette otherwise.

Command line options:

* `--status` — print the transport state, tempo (musical BPM and steps/min), step, sample count and status, then exit.
* `--play LIST` — play pad indices (e.g. `--play 0,1,7`). With an instance already running, the command is forwarded to it instead of opening a second window.
* `--beat` — start the transport running (also forwarded to a running instance).
* `--demo` — seed the default pattern.
* `--shot FILE` — render the window offscreen to an image and exit.
* `--help`, `--version`

### The sequencer

* Click a cell to cycle **empty → hit → accented → empty**. Accents play
  louder; an accented kick also echoes 100 ms later (the original `K`).
* **Drag** across cells to paint the same state. One drag is one undo step
  (`Ctrl+Z` / `Ctrl+Y`).
* The tempo slider and readout are in musical BPM (a 16-step bar at
  125 BPM is 500 steps/min, shown alongside). **TAP** sets the tempo by
  tapping, **SWING** delays off-beat steps by up to 50%.
* **RANDOM SKIP** (shift), **RANDOM SILENCE** (rest) and **RANDOM SAMPLES**
  (swap) are amounts from 0–100% (silence tops out at 25%), not just toggles.
  Defaults preserve the original behaviour: 60% / 0.5% / 1%.
* **RANDOM PATTERN** (`Ctrl+R`) generates a new pattern with musical
  anchoring (kick on the quarters, snare on 2 & 4, hats in eighths, a tom
  fill at the bar end) instead of uniform noise.
* **PRESET** save/load/delete covers the pattern, tempo, swing, randomness
  amounts, lane volumes and the chosen sample per lane — samples are stored
  by file path, so presets survive library reorganisations. Loading a preset
  is one undo step (for the grid).
* **STYLE** loads a built-in pattern: three hip hop styles (Boom Bap,
  Laid Back, Trap Bounce — halftime snare, 140 BPM) and three drum & bass
  styles (Two-Step, Liquid, Rolling, all around 174 BPM), each setting its
  pattern, tempo, swing and randomness amounts. Styles are grooves, not
  kits: your sample and volume selection is left alone, they cannot be
  deleted, and loading one is one undo step. The style name clears when
  you edit the grid afterwards or load a user preset.
* Per-lane volume sliders and a sample picker (relative paths, so
  identically-named files from different kits stay distinguishable).
* Everything — pattern, tempo, amounts, volumes, samples — persists across
  restarts as a single JSON blob in `settings.ini`. Presets and the legacy
  per-key settings format are migrated automatically.

### Flatpak

```sh
flatpak/fetch-samples.sh
flatpak/build.sh
flatpak run io.github.wegweg7979.autodrums
```

`flatpak/build.sh` stages Qt in a Fedora container (plus the full `ldd`
dependency closure of the binary and plugins, and the SDL3 library Fedora's
SDL2-compat shim dlopens) and builds/installs
`io.github.wegweg7979.autodrums.flatpak`. The samples are never bundled.

### Keybindings

* `space` or `p` toggle play/pause, `esc` quit (disabled while typing a preset name)
* `a` kick · `w`/`f` snare · `s` closed hat · `d` crash · `q` tom · `e` ride · `x` open hat · `return` snare with delay
* `v` generated sawtooth · `b` generated kick
* `m`/`n` tempo ±1 BPM
* `r` randomize samples · `y` fix samples (stop swapping, keep skip/silence, start playback)
* `i`/`j` toggle random skip / random silence amounts
* `o` print the current sample per lane
* `ctrl+r` random pattern · `ctrl+z` undo · `ctrl+y` redo

## Legacy SDL frontend

The original SDL2 standalone player is still built by the `Makefile`:

```sh
make
./autodrums
make samples   # optional: fetch the MusicRadar library (267 MB)
```

It requires SDL2 and SDL2_mixer (plus `pkg-config` and a C++20 compiler).
The same sample directory rules apply (`AUTODRUMS_SAMPLES`, then the XDG
and flatpak data dirs, then `./musicradar-drum-samples`, `./samples`),
and lanes without files fall back to the synthesized kit. Musical features
(swing, presets, amounts, drag painting) live in the Qt frontend; the SDL
player keeps the original keys and randomness — see its header comment.
Note: when random silence triggers, the legacy player *holds* the step,
while the Qt frontend advances past it as a rest.

## Tests

`ctest` runs `--version`, a `--status` smoke test, and a headless core suite
(`tests/test_core.cpp`) covering the sample classifier, cell cycling with
undo/redo and drag strokes, tempo/swing/amount clamping, preset round-trips
(including traversal-name refusal), settings persistence, the synth
fallback, generated keys before any pad, `fixSamples` keeping the skip/
silence amounts, built-in style loading (tempo/swing/amounts, grid anchors,
undo, the style/preset name hand-off), and reloading the library
mid-playback. It needs no audio
device or sample library (dummy SDL driver, fixture WAVs in a temp dir).

## General info

* Version: 1.3.0
* Author: Alexander F. Rødseth <rodseth@gmail.com>
* License: BSD-3
