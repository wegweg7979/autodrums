<img alt="autodrums logo" width="256" src="img/autodrums.png">

A randomized drum machine.

Play non-repeating drum beats.

This can be used for:

* Creating a drum track for twelve tone music intended to be used for modern dance.
* Generating audio that can be sampled and sliced.
* Listening to experimental jazz drums for hours and hours on end.

## Samples

The drum hits come from the royalty-free
[MusicRadar drum samples](https://cdn.mos.musicradar.com/audio/samples/musicradar-drum-samples.zip)
and are not bundled with the application. Download and extract the archive to
one of these directories:

* `$XDG_DATA_HOME/autodrums/samples` (usually `~/.local/share/autodrums/samples`)
* `~/.var/app/io.github.wegweg7979.autodrums/data/autodrums/samples` (flatpak data dir)
* `./musicradar-drum-samples`

You can also point the app at a directory with `AUTODRUMS_SAMPLES=/path/to/samples`.
For a flatpak install, `flatpak/fetch-samples.sh` downloads and verifies the archive
straight into the flatpak data directory.

## Qt GUI (recommended)

Requirements: Qt 6 (Core, Gui, Qml, Quick, QuickControls2), SDL2_mixer,
`pkg-config`, CMake, Ninja or Make, and a C++20 compiler.

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
./build/autodrums
```

Command line options:

* `--status` — print the transport state, tempo, current step and sample status, then exit.
* `--play LIST` — play pad indices (e.g. `--play 0,1,7`).
* `--beat` — start the transport running.
* `--demo` — seed the default pattern.
* `--shot FILE` — render the window offscreen to an image and exit.

### Flatpak

```sh
flatpak/fetch-samples.sh
flatpak/build.sh
flatpak run io.github.wegweg7979.autodrums
```

`flatpak/build.sh` stages Qt in a Fedora container and builds/installs
`io.github.wegweg7979.autodrums.flatpak`.

### Keybindings

* Press `space` or `p` to toggle pause.
* Press `esc` to quit.

* Press `a` to play a kick drum sound.
* Press `w` or `f` to play a snare sound.
* Press `s` to play a closed hi-hat sound.
* Press `d` to play a crash sound.
* Press `q` to play a tom sound.
* Press `e` to play a ride sound.
* Press `x` to play an open hi-hat sound.
* Press `return` to play a snare sound with delay added.
* Press `v` to play a generated sawtooth sound.
* Press `b` to play a generated kick drum sound.

* Press `m` to increase the tempo.
* Press `n` to decrease the tempo.

* Press `r` to randomize the samples.
* Press `y` to use the current samples and stop randomizing them (it also
  re-enables random skip/silence and starts playback).
* Press `i` to toggle "random beat skip".
* Press `j` to toggle "random beat silence".

* Press `o` to output the current sample indices.
* Click pads or grid cells to play or edit the pattern. `Ctrl+r` randomizes the
  pattern.

Note that playing too many sounds at the same time does not always work.

* [keydrums](https://github.com/xyproto/keydrums) is an alternative if the goal is just to play drums with the keyboard.

## Legacy SDL frontend

The original SDL2 standalone player is still built by the `Makefile`:

```sh
make
./autodrums
```

It requires SDL2 and SDL2_mixer (plus `pkg-config` and a C++20 compiler). The
same sample directory requirements apply, with `./musicradar-drum-samples` as
the default working-directory location.

## General info

* Version: 1.2.0
* Author: Alexander F. Rødseth &lt;rodseth@gmail.com&gt;
* License: BSD-3
