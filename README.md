# autodrums — a randomized drum machine for PipeWire

<img alt="autodrums logo" width="256" src="img/autodrums.png">

Play non-repeating drum beats: a 7×16 step sequencer whose steps can be
skipped, rested and re-voiced at random, so no two passes sound the same —
in amounts you control.

- **LADSPA plugin** `autodrums.so` (`autodrums`, id 27001, 2 in / 2 out /
  Bypass) — a drum-machine *generator*: the input passes through and the
  drums are added on top, so it works as a standalone PipeWire sink chain
  over system audio or as a hururack slot.
- **CLI** `autodrums` — `--emit-conf`, `--defaults`, `--print-config`,
  `--live`, `--push-pad/--push-kick/--push-saw/--push-all-off`, `--render`.
- **`autodrums-ctl`** — the PipeWire chain script (on/off/bypass/use/
  latency/sources/sinks/input/output/status).
- **Shared mmap state** — parameters, the grid, sample paths and pad events
  live in one file the window, CLI and plugin share live, no restart needed.
- **Qt window** — built separately (see the Window section below).

## Install and use

```bash
make                         # CLI + plugin + tools
make install                 # autodrums, autodrums.so, autodrums-ctl -> ~/.local
autodrums-ctl on             # writes 90-autodrums-sink.conf, restarts PipeWire
autodrums-ctl bypass         # true bypass, no restart (use = back in)
autodrums-ctl latency 256    # pin the graph quantum live (latency auto releases)
autodrums-ctl sources|sinks  # selectable inputs / outputs
autodrums-ctl input NAME     # tap a source through the drums (input system = default)
autodrums-ctl output NAME    # play the chain to that sink
autodrums-ctl status
autodrums-ctl off            # removes config, restores the default sink

autodrums --defaults
autodrums --live --set bpm=720 --set lane0.volume=0.9
autodrums --push-pad 0       # kick pad, through the shared event ring
autodrums --push-saw 110     # generated saw bass note
autodrums --print-config --config pattern.conf --set swing=0.2
autodrums --render --secs 4 --wav drums.wav
autodrums --render --secs 4 --raw > drums.f32le
```

CLI `--set` keys (the same `KEY = VALUE` lines `--defaults` prints and
`--config` files read): `bpm`, `swing`, `skip_amount`, `silence_amount`,
`samples_amount`, `master`, `ceiling`, `playing`, `seed`, `grid0`..`grid6`
(spaces are part of the value), `lane0.volume`..`lane6.volume`,
`lane0.path`..`lane6.path`. Unknown keys and bad values are refused
(exit 2) at the CLI boundary; loaded values are clamped to the same ranges
the window uses.

## How the engine works

- **Sequencer**: 7 lanes (kick, snare, hat, crash, tom, ride, open hat) ×
  16 steps. `bpm` is *steps per minute* — musical BPM is `bpm/4` (500 =
  125 BPM over a 16-step bar). Step interval is `fs·60/bpm` samples, with
  swing scaling even/odd played steps by `1±swing` (0..0.5). Starting the
  transport plays a step immediately, from wherever the step counter last
  stopped; stopping lets sounding voices ring out.
- **Random amounts** (the machine's character): *skip* shifts the pattern
  read one step ahead (`skip_amount`, default 0.6), *silence* rests the
  step outright (`silence_amount`, default 0.005) — both rolled per tick
  from the seeded RNG, so a seed reproduces a performance exactly.
  *samples_amount* is persisted in the params but deliberately not
  evaluated in the plugin: the window owns the sample library and does
  the swapping on step ticks.
- **Grid & accents**: each cell is empty, a hit (velocity 0.85) or an
  accent (velocity 1.0), written with the lane's own character
  (`k s h c t r o`, uppercase = accent). An accented kick also echoes
  100 ms later at velocity 0.7 — the double-kick `K` has always meant.
- **Voices**: 32 voices, free-voice-first then oldest-steal. A voice plays
  its lane's sample at `file_rate/fs` with linear interpolation (a
  44.1 kHz file keeps its pitch and duration at 48 kHz), mono files to
  both channels, no looping. Gain is `velocity × lane_vol` captured at
  trigger time, times the (smoothed) master.
- **Synth kit** (every lane falls back to it, so it plays out of the box):
  kick 0.28 s (42 + 100·e^(−9t) Hz sweep + click), snare 0.22 s (185 Hz
  body + high-passed noise burst), closed hat 0.06 s, crash 1.2 s, tom
  0.35 s (120→55 Hz sweep), ride 0.9 s (420/563/845/1180 Hz partials +
  noise ping), open hat 0.4 s. Stereo noise is decorrelated where the
  recipe says so; 5 ms fades both ends, like the original app.
- **WAV samples**: point a lane at a file (`lane<N>.path`) and bump its
  `reload_epoch`; the plugin decodes it (PCM 8/16/24/32-bit or float,
  mono/stereo) with its built-in reader. A missing/unreadable file falls
  back to that lane's synth buffer. Reloading a lane whose voice is still
  sounding is deferred until the voice ends — nothing in use is freed.
- **Pad events** (shared ring, GUI/CLI → plugin): pads 0–6 hit a lane,
  pad 7 is the delayed snare (0/90/180/270 ms at 1/.5/.25/.125),
  `--push-kick` plays the *synth* kick (not lane 0's selected sample),
  `--push-saw` plays a 180 ms low-passed saw (a given Hz, or one picked
  ×4 from the low bass list), `--push-all-off` stops everything.
- **Limiter & latency**: `out = in + drums`, master smoothed ~10 ms,
  through a 5 ms look-ahead brickwall limiter at `ceiling` (default
  −1 dBFS, −12..0). Active passthrough therefore carries the 5 ms
  look-ahead latency; the plugin's Bypass control is bit-exact with no
  latency at all (handled by the glue, skipping the DSP entirely).
- Supported rates: 44100 / 48000 / 96000 / 192000. Output stays finite at
  the extremes (bpm 1000, swing 0.5, pad spam — see the harness).

Styles and samples (the window side, unchanged from the standalone app):
built-in styles (three hip-hop — Boom Bap, Laid Back, Trap Bounce — and
three drum & bass — Two-Step, Liquid, Rolling) load a pattern, tempo,
swing and amounts as one groove, leaving your kit alone. The optional
MusicRadar drum library (267 MB, not bundled) is pooled by instrument
from file/folder names (`kick`, `snare`/`rim`/`clap`, `tom`,
`ride`/`cymbal`, closed/open hats…); WAV/OGG/FLAC/MP3 files named with
`loop` or `bpm` are skipped. Samples are fetched with
`flatpak/fetch-samples.sh` for a flatpak install, or live in
`$XDG_DATA_HOME/autodrums/samples`, `./musicradar-drum-samples` or
`./samples` next to the executable (or `$AUTODRUMS_SAMPLES`).

## Live editing

One mmap'd file, `$XDG_RUNTIME_DIR/autodrums-<uid>.shared` (schema 1,
`$AUTODRUMS_SHARED` overrides): the full `AdParams` under a seqlock
(`seq`), the pad-event ring, and what the plugin publishes back under
`pseq` — running/bypassed, frame count, in/out levels and spectrum,
limiter gain reduction, voice count, and the sequencer's
`current_step` / `step_serial` / `hit_mask`. The plugin reads params
every block, so tempo, grid, volumes and sample changes apply live; a
second `activate()` (PipeWire suspend/resume) keeps the mapping and the
live state. The LADSPA surface is just Input L/R, Output L/R, Bypass.

## Chain routing, bypass and latency

- **True bypass, no restart** (`autodrums-ctl bypass`): makes the recorded
  hardware sink the default sink and moves every playing stream onto it
  *now*. No samples enter the chain — this is not the plugin's own Bypass
  control, which still runs the graph. The chain config stays installed
  but idle; `autodrums-ctl use` routes back the same instant way, and
  `off` remains the full uninstall, with its restart. With an input
  selected (source mode) there is no default-sink routing to move, so
  bypass mutes `autodrums.playback` instead. The emitted chain is
  deliberately **not** `node.passive`: pad events and live edits arrive
  through the shared file, so the chain must keep running while nothing
  else plays into its sink.
- **Persistent low latency (requested)**: the emitted chain asks for
  `node.latency = "<frames>/48000"` (default `256/48000`, ~5.3 ms versus
  PipeWire's 1024-frame/21 ms default quantum), from `AUTODRUMS_LATENCY`
  at emit time. It is a *request*, not a guarantee — the driver owns the
  quantum. Read it back while audio flows (`pw-top`'s QUANT column).
  Tune with `AUTODRUMS_LATENCY=512 autodrums-ctl on` (re-emit) or disable
  the request with `AUTODRUMS_LATENCY=0`.
- **Live quantum pin** (`autodrums-ctl latency 256` / `latency auto`):
  sets `clock.force-quantum` session-wide, immediately, cleared by
  `latency auto` or a PipeWire restart. It needs `pw-metadata`
  (`pipewire-utils`); where that is missing the command says so and
  points at `AUTODRUMS_LATENCY` instead.
- **Input `system`** (default): the chain is the `autodrums.sink` virtual
  sink. **Input `<source>`**: the capture stream taps that source — a mic
  feeds the chain, a sink monitor taps that sink — and the result plays
  to the output sink, leaving the default sink alone. A `.monitor` name
  exists only inside pipewire-pulse, so it is emitted as the native sink
  tap (`stream.capture.sink = true`, suffix stripped); a mic stays a
  plain capture target. **Output `<sink>`** is the playback pin recorded
  in the emitted config, in both input modes.
- Selections are validated against the live device list, stored in
  `~/.local/state/autodrums/input|target`, and take effect by rewriting
  the config and restarting PipeWire (~2 s). Re-selecting the device
  already selected is a no-op, and while the chain is idle a selection is
  only recorded (`output recorded: X (enable the chain with:
  autodrums-ctl on)`). While `autodrums` is a hururack slot the rack owns
  this routing — `autodrums-ctl input|output|retarget` refuse and point
  at `hururack-ctl`; bare reads and `status` are unaffected.

## Verification

```bash
make check                   # harness + lifecycle + cli-push + host check
bash bin/ad-check            # make check + CLI checks + private PipeWire checks
./tools/ad_harness           # timing/swing/skip/silence, synth spectral
                             # sanity, WAV resampling, events, limiter,
                             # passthrough latency, determinism
./tools/shared_lifecycle_check   # fresh/round-trip/short/corrupt/backup, ring
./tools/cli_push_check           # --push-* end to end through the real binary
./tools/host_check ./autodrums.so   # descriptor, plugin == CLI --render
                             # bit-identical, live edits, bypass, meters
bash bin/chain-check         # emitted config in a private PipeWire host
bash bin/ctl-check           # autodrums-ctl dry run (session untouched)
bash bin/gui-test            # Qt window tests (built separately, see below)
```

`bin/chain-check` runs a private PipeWire (its own runtime dir and
socket, a null sink target) with the emitted config and proves the host
accepts every control and maps the ports in pairs. `bin/ctl-check`
exercises the ctl script end to end in a dry-run sandbox: monitor-tap
emission, no-op re-selections, recorded-while-off selections, rack lock,
and `latency` naming a missing `pw-metadata` instead of blaming
PipeWire.

## Window

The Qt window is built separately from the C targets above (CMake, the
`gui/` tree, its own `bin/gui-build` / `bin/gui-test` and `make
install-gui`); it edits the same shared params, swaps samples on step
ticks, and shows the sequencer state the plugin publishes back. This
section is completed by that build — see `bin/gui-test`.

## Flatpak (legacy packaging)

`flatpak/` + `io.github.wegweg7979.autodrums.yml` are the original
standalone app's packaging, kept as-is:

```sh
flatpak/fetch-samples.sh
flatpak/build.sh
flatpak run io.github.wegweg7979.autodrums
```

The samples are never bundled.

## Layout

```
src/autodrums_dsp.{c,h}       drum engine: sequencer, voices, synth kit, limiter
src/autodrums_shared.{c,h}    window/CLI <-> plugin mmap + pad-event ring (schema 1)
src/autodrums_wav.{c,h}       dependency-free WAV reader (PCM/float, mono/stereo)
src/autodrums_ladspa.c        LADSPA plugin (id 27001, label autodrums)
src/autodrums_cli.c           CLI: --emit-conf/--defaults/--print-config/--live/--push-*/--render
glue/                         shared spectrum/mmap/LADSPA glue (do not edit)
tools/ad_harness.c            numeric DSP checks
tools/host_check.c            LADSPA wrapper checks (bit-identical to CLI render)
tools/shared_lifecycle_check.c shared-file lifecycle checks
tools/cli_push_check.c        --push-* end-to-end checks
bin/                          autodrums-ctl, chain-check, ctl-check, ad-check
core.cpp/core.h/gui/…         legacy standalone app (window built separately)
flatpak/                      legacy flatpak packaging
presets/                      (reserved for pattern files; the window owns patterns/styles)
```

## General info

* Version: 2.0.0
* Author: Alexander F. Rødseth <rodseth@gmail.com>
* License: BSD-3 (plugin/CLI: MIT, see `src/autodrums_ladspa.c`)
