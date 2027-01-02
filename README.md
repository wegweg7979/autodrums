# autodrums — a randomized drum machine for PipeWire

<img alt="autodrums logo" width="128" src="img/autodrums.png">

Play non-repeating drum beats: a 7×16 step sequencer whose steps can be
skipped, rested and re-voiced at random, so no two passes sound the same —
in amounts you control. autodrums is now a PipeWire instrument plugin in
the suite: the LADSPA generator `autodrums` (id 27001) passes your audio
through and adds the drums on top, the `autodrums` CLI drives it headless
or live, `autodrums-ctl` manages its PipeWire chain, and the Qt window
`autodrums-gui` edits the pattern, samples and styles. Window, CLI and
plugin share one live state file,
`$XDG_RUNTIME_DIR/autodrums-<uid>.shared` — every edit applies to the
sounding instrument immediately, no restart.

![autodrums-gui window](docs/screenshot.png)

- **LADSPA plugin** `autodrums.so` (`autodrums`, id 27001, 2 in / 2 out /
  Bypass) — a drum-machine *generator*: the input passes through and the
  drums are added on top, so it works as a standalone PipeWire sink chain
  over system audio or as a hururack slot.
- **CLI** `autodrums` — `--emit-conf`, `--defaults`, `--print-config`,
  `--live`, `--push-pad/--push-kick/--push-saw/--push-all-off`, `--render`.
- **`autodrums-ctl`** — the PipeWire chain script (on/off/bypass/use/
  latency/sources/sinks/input/output/status).
- **Qt window** `autodrums-gui` — the drum machine you play: grid, pads,
  tempo/swing/random sliders, presets, built-in styles, per-lane samples
  and volumes, plus the suite footer (chain on/off, bypass, in/out device
  pickers, rack lock, live levels).
- **Shared mmap state** — parameters, the grid, sample paths and pad events
  live in one file the window, CLI and plugin share live.

## Install and use

```bash
make                         # CLI + plugin + tools
make install                 # autodrums, autodrums.so, autodrums-ctl -> ~/.local; presets -> ~/.config/autodrums/presets
make install-gui             # Qt window: build/autodrums-gui + desktop + icon
autodrums-ctl on             # writes 90-autodrums-sink.conf, restarts PipeWire
autodrums-ctl bypass         # true bypass, no restart (use = back in)
autodrums-ctl latency 256    # pin the graph quantum live (latency auto releases)
autodrums-ctl sources|sinks  # selectable inputs / outputs
autodrums-ctl input NAME     # tap a source through the drums (input system = default)
autodrums-ctl output NAME    # play the chain to that sink
autodrums-ctl status
autodrums-ctl off            # removes config, restores the default sink

autodrums --version          # autodrums 2.0.0
autodrums --defaults
autodrums --live --set bpm=720 --set lane0.volume=0.9
autodrums --push-pad 0       # kick pad, through the shared event ring
autodrums --push-saw 110     # generated saw bass note
autodrums --print-config --config pattern.conf --set swing=0.2
autodrums --render --secs 4 --wav drums.wav
autodrums --render --secs 4 --raw > drums.f32le

autodrums-gui                # the window (a second launch raises/forwards to it)
autodrums-gui --status       # one line: playing/paused, bpm, step, samples, chain, shared path
autodrums-gui --play 0,1,7   # hit pads 0, 1 and the delayed-snare pad 7
autodrums-gui --beat         # start the transport
autodrums-gui --shot FILE    # render the window offscreen to FILE and exit
autodrums-gui --demo         # (with --shot) seed pattern, devices and levels for the render
autodrums-gui --help, --version
```

`make install-gui` runs `bin/gui-build`, which builds in the podman Qt
image when the host has no Qt6 development files (`AUTODRUMS_GUI_BUILD_IMAGE`
overrides the image), then installs `build/autodrums-gui`,
`pkgbuild/autodrums-gui.desktop` and `pkgbuild/autodrums-gui.svg`.

CLI `--set` keys (the same `KEY = VALUE` lines `--defaults` prints and
`--config` files read): `bpm`, `swing`, `skip_amount`, `silence_amount`,
`samples_amount`, `master`, `ceiling`, `playing`, `seed`, `grid0`..`grid6`
(spaces are part of the value), `lane0.volume`..`lane6.volume`,
`lane0.path`..`lane6.path`. Unknown keys and bad values are refused
(exit 2) at the CLI boundary; loaded values are clamped to the same ranges
the window uses.

## Rack clock sync

When the shared hururack transport clock file exists
(`$XDG_RUNTIME_DIR/hururack-clock-<uid>.shared`, or `$HURURACK_CLOCK`), the
plugin follows it: tempo (`bpm * 4` steps/min), transport (`playing`), swing
and the 16th-note phase lock to its monotonic anchor, and its own
`playing`/`bpm`/`swing` parameters are ignored. The GUI shows
`RACK SYNC · N BPM` and disables its transport/tempo/swing controls while
linked. `hururack-ctl tempo|swing|play|stop` drive it; `hururack-ctl off`
disables the file and the plugin returns to its standalone transport.

Step intervals keep their fractional part instead of being rounded to whole
frames every step: at 124 BPM a 16th is 5806.4516 frames at 48 kHz, and
per-step rounding walked the pattern ~5.7 ms a minute off the master grid
(half a 16th after ten). With swing on, the even steps stay on the grid and
the odd ones land `swing × step` late, so a swung pair still measures two
straight 16ths.

## Sample library

The window pools sample files by instrument from their file and folder
names — `kick`, `snare`/`rim`/`clap`/`sidestick`, `tom`,
`ride`/`cymbal`, closed/open hats (including the MusicRadar names like
`cycdh_eleck01-kick02`) — and skips files named with `loop` or `bpm`.
Libraries are looked for, in order, in `$AUTODRUMS_SAMPLES`, the app data
dir's `samples` folder, `./musicradar-drum-samples`, `./samples` next to
the executable, and the flatpak data dir. The optional MusicRadar drum
library (267 MB, not bundled) is fetched with `flatpak/fetch-samples.sh`;
it is also picked up from the flatpak data dir for a regular install.

One plain fact, because it surprises people: **the plugin decodes WAV
only.** The window scans and lets you pick WAV/OGG/FLAC/MP3 files, but the
plugin's built-in reader is WAV-only, so a lane whose selected file is not
WAV falls back to that lane's built-in synth sound. Point lanes at WAV
files for your own samples.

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
  in the plugin from the seeded RNG, so a seed reproduces a performance
  exactly. *samples_amount* is persisted in the params but deliberately
  not evaluated in the plugin: the window owns the sample library and, on
  each step tick it observes from the plugin, may re-pick every lane's
  sample (the `RANDOM SAMPLES` slider / FIX SAMPLES button).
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

  | lane | recipe |
  |---|---|
  | kick | 0.28 s, 42 + 100·e^(−9t) Hz pitch sweep + click |
  | snare | 0.22 s, 185 Hz body + high-passed noise burst |
  | closed hat | 0.06 s high-passed noise |
  | crash | 1.2 s bright noise wash |
  | tom | 0.35 s, 120→55 Hz downward sweep |
  | ride | 0.9 s, 420/563/845/1180 Hz partials + noise ping |
  | open hat | 0.4 s high-passed noise, longer tail |

  Stereo noise is decorrelated where the recipe says so; 5 ms fades both
  ends, like the original app.
- **WAV samples**: point a lane at a file (`lane<N>.path`) and bump its
  `reload_epoch`; the plugin decodes it (PCM 8/16/24/32-bit or float,
  mono/stereo) with its built-in reader. A missing/unreadable (or non-WAV)
  file falls back to that lane's synth buffer. Reloading a lane whose
  voice is still sounding is deferred until the voice ends — nothing in
  use is freed. The window bumps the epoch whenever a lane's selected
  file changes, and on sample reload.
- **Pad events** (shared ring, GUI/CLI → plugin): pads 0–6 hit a lane,
  pad 7 is the delayed snare (0/90/180/270 ms at 1/.5/.25/.125),
  `--push-kick` (window key `B`) plays the *synth* kick (not lane 0's
  selected sample), `--push-saw` (key `V`) plays a 180 ms low-passed saw
  (a given Hz, or one picked ×4 from the low bass list),
  `--push-all-off` stops everything.
- **Limiter & latency**: `out = in + drums`, master smoothed ~10 ms,
  through a 5 ms look-ahead brickwall limiter at `ceiling` (default
  −1 dBFS, −12..0) — so active passthrough carries 5 ms of look-ahead
  latency at unity gain. The plugin's Bypass control is bit-exact with
  no latency at all (handled by the glue, skipping the DSP entirely).
- Supported rates: 44100 / 48000 / 96000 / 192000. Output stays finite at
  the extremes (bpm 1000, swing 0.5, pad spam — see the harness).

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

- **True bypass, no restart** (`autodrums-ctl bypass`, or the window's
  footer bypass button): makes the recorded hardware sink the default
  sink and moves every playing stream onto it *now*. No samples enter
  the chain — this is not the plugin's own Bypass control, which still
  runs the graph. The chain config stays installed but idle;
  `autodrums-ctl use` routes back the same instant way, and `off`
  remains the full uninstall, with its restart. With an input selected
  (source mode) there is no default-sink routing to move, so bypass
  mutes `autodrums.playback` instead. The emitted chain is deliberately
  **not** `node.passive`: pad events and live edits arrive through the
  shared file, so the chain must keep running while nothing else plays
  into its sink.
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
  autodrums-ctl on)`).
- **Rack lock**: while `autodrums` is a hururack slot (`hururack --slot-of
  autodrums` succeeds), the rack owns this routing — `autodrums-ctl
  input|output|retarget` refuse and point at `hururack-ctl`, and the
  window's in/out pickers lock (dimmed, with a “slot N — in/out follow
  the chain (routing is set in hururack)” hint in the footer). Bare reads
  and `status` are unaffected.

## Window

`autodrums-gui` (CMake project `autodrums-gui`, sources in `src/gui/`:
`drummodel.*`, `main.cpp`, `Main.qml`, `theme.*`) is the instrument
surface. It owns the sample library and the pattern state, writes every
edit to the shared file (`commitParams` — bpm, swing, random amounts,
lane volumes, the sanitized 7×16 grid, per-lane absolute sample paths
with reload epochs), pushes pad/saw/kick presses onto the plugin's event
ring, and polls the plugin's published step/hits/levels every 33 ms to
drive the playhead, hit flashes and meters. A second launch raises the
running window and forwards `--play`/`--beat`/`--demo` (seed) to it over
the `autodrums-gui-<uid>.sock` single-instance socket instead of opening
a second window.

Layout, top to bottom: header (wordmark, version, PLAYING/PAUSED,
status line); a synth-fallback banner when some lanes have no samples
(with RELOAD SAMPLES); the 8 pads (7 lanes + DELAY); the step grid
(click cycles hit → accent → off, drag paints); transport (play/pause,
tempo slider in musical BPM with the steps/min readout, TAP, swing);
the three randomness sliders (skip/silence/samples); pattern actions
(UNDO/REDO, RANDOM PATTERN, CLEAR, RANDOM SAMPLES, FIX SAMPLES, RELOAD
SAMPLES); built-in STYLE picker; PRESET picker + name field + SAVE/
DELETE; the current-sound summary line; per-lane volume sliders and
sample pickers; the suite footer (below); and the hint line.

- **Presets** (`<config>/autodrums/presets/*.json`) store the grid,
  tempo, swing, randomness amounts, volumes and sample *names* (relative
  paths, so they survive library growth); names with path separators are
  refused. Twelve bundled pattern presets ship in `presets/` and install
  into `<config>/autodrums/presets` (`make install`); the window also lists
  a checkout's `presets/` dir, so the PRESET picker is populated on first
  run: `boombap_dusty`, `lofi_swing`, `trap_hats`, `drill_140`,
  `house_classic`, `techno_drive`, `jungle_amen`, `funk_breaks`,
  `afro_groove`, `dub_echo`, `electro_pop`, `half_time_rock`. Their
  `samples` fields are empty, so loading one keeps your chosen kit;
  saving a preset under a bundled name shadows it in the config dir, and
  deleting removes that copy (a repo-bundled preset itself cannot be
  deleted: `Built-in preset <name> cannot be deleted`).
- **Built-in styles** — 18 one-bar grooves, each setting pattern, tempo
  (musical BPM), swing and randomness amounts as one undoable edit while
  leaving your samples and lane volumes alone: hip hop (Boom Bap, Laid
  Back, Trap Bounce), drum & bass (Two-Step, Liquid, Rolling), house
  (Four on the Floor, Deep), techno (Peak Time, Minimal Dub), electro /
  breakbeat (Electro - Breakbeat, Breakbeat - Big Beat), jungle (Amen
  Roll), dubstep (Half-Time), funk (Ghost Notes), soul (Motown), Afrobeat
  and reggae (One Drop). Editing the grid afterwards gives up the style
  name.
- **State**: on exit the window saves everything (grid included,
  space-padded) as one JSON blob in `<config>/autodrums/settings.ini`
  (`state` key; legacy per-field INI keys migrate once), and reloads it
  on the next start.
- **Footer**: `in`/`out` ComboBoxes bound by *index* to the model (so a
  CLI-side change or a failed switch re-syncs the picker), a `refresh`
  button that re-lists devices from `autodrums-ctl sources|sinks`, the
  `chain: on/off` button, the `bypass: on/off` button (shown while the
  chain is on), a chain-live dot (`● chain live` / `○ chain idle`, from
  the plugin's published running flag), and in/out levels (`−∞` below
  −119.5 dB). While racked, the pickers and refresh lock and the rack
  hint shows the slot. The `--demo` render seeds placeholder devices
  and levels so a screenshot never queries the live session.
- **Theme**: follows the live Omarchy theme (`$AUTODRUMS_THEME_DIR` or
  `~/.local/state/omarchy/current/theme`, shell font via
  `$FLEXEQ_SHELL_TOML`), including Hyprland rounding.

Keybindings (disabled while typing a preset name):

| key | action |
|---|---|
| click / drag on a cell | cycle hit → accent → off / paint |
| Space, P | play / pause |
| A W F S D Q E X Return | pads: kick, snare (W/F), hat, crash, tom, ride, open hat, delayed snare |
| M / N | tempo +1 / −1 BPM |
| I / J | toggle random skip / random silence |
| R | randomize samples now |
| Ctrl+R | random pattern |
| Ctrl+Z / Ctrl+Y, Ctrl+Shift+Z | undo / redo |
| Y | fix samples (stop swapping, keep playing) |
| V / B | generated saw / synth kick |
| O | refresh the current-sound line |
| Esc | quit |

## Verification

```bash
make check                   # harness + lifecycle + cli-push + host check
bash bin/ad-check            # make check + CLI checks + private PipeWire checks
bash bin/gui-test            # Qt window: build + ctest (model + QML wiring) + offscreen --demo --shot render
./tools/ad_harness           # timing/swing/skip/silence, synth spectral sanity, WAV resampling, events, limiter, passthrough latency, determinism
./tools/shared_lifecycle_check   # fresh/round-trip/short/corrupt/backup, ring
./tools/cli_push_check           # --push-* end to end through the real binary
./tools/host_check ./autodrums.so   # descriptor, plugin == CLI --render bit-identical, live edits, bypass, meters
bash bin/chain-check         # emitted config in a private PipeWire host
bash bin/ctl-check           # autodrums-ctl dry run (session untouched)
```

`bin/chain-check` runs a private PipeWire (its own runtime dir and
socket, a null sink target) with the emitted config and proves the host
accepts every control and maps the ports in pairs. `bin/ctl-check`
exercises the ctl script end to end in a dry-run sandbox: monitor-tap
emission, no-op re-selections, recorded-while-off selections, rack lock,
and `latency` naming a missing `pw-metadata` instead of blaming
PipeWire. `bin/gui-test` builds the window in the podman Qt image
(`AUTODRUMS_GUI_BUILD_IMAGE`), runs both QtTest suites offscreen
(classifier, fixture library, clamps, grid/stroke/undo, presets/styles,
settings round-trip, shared-file hand-off, event-ring pushes, step
polling, fake-ctl chain toggle, rack lock, and the real QML driven by
mouse clicks), then renders `--demo --shot` to `build/smoke.png` —
`docs/screenshot.png` is such a render.

## Layout

```
src/autodrums_dsp.{c,h}       drum engine: sequencer, voices, synth kit, limiter
src/autodrums_shared.{c,h}    window/CLI <-> plugin mmap + pad-event ring (schema 1)
src/autodrums_wav.{c,h}       dependency-free WAV reader (PCM/float, mono/stereo)
src/autodrums_ladspa.c        LADSPA plugin (id 27001, label autodrums)
src/autodrums_cli.c           CLI: --emit-conf/--defaults/--print-config/--live/--push-*/--render
src/gui/drummodel.{cpp,h}     DrumModel: grid, sample pool, presets/styles, shared-file hand-off, chain control
src/gui/main.cpp              autodrums-gui: single instance, --status/--play/--beat/--shot/--demo
src/gui/Main.qml              the window (grid, pads, transport, suite footer)
src/gui/theme.{cpp,h}         live Omarchy theme colours/rounding
glue/                         shared spectrum/mmap/LADSPA glue (do not edit)
tests/gui_tests.cpp           DrumModel QtTests (classifier, presets/styles, shared ring/polling, fake ctl, rack)
tests/qml_wiring_tests.cpp    real Main.qml driven by clicks, offscreen
CMakeLists.txt                autodrums-gui (2.0.0) + static core + tests + QML module AutoDrums
bin/                          autodrums-ctl, chain-check, ctl-check, ad-check, gui-build, gui-test
pkgbuild/                     autodrums-gui.desktop + autodrums-gui.svg (make install-gui / CMake install)
tools/ad_harness.c            numeric DSP checks
tools/host_check.c            LADSPA wrapper checks (bit-identical to CLI render)
tools/shared_lifecycle_check.c shared-file lifecycle checks
tools/cli_push_check.c        --push-* end-to-end checks
docs/screenshot.png           rendered autodrums-gui window (bin/gui-test --demo --shot)
presets/                      bundled pattern presets (*.json, installed to ~/.config/autodrums/presets)
flatpak/                      legacy 1.x standalone packaging (see below)
```

## Flatpak (legacy packaging)

`flatpak/` + `io.github.wegweg7979.autodrums.yml` /
`.metainfo.xml` are the original standalone 1.x app's packaging, kept
as-is for reference. They are **not** updated for the plugin build and
do not build the current window: the plugin, CLI and window install
with `make install` / `make install-gui` (or the CMake install rules).
The samples are never bundled either way.

## General info

* Version: 2.0.0
* Author: Alexander F. Rødseth <rodseth@gmail.com>
* License: BSD-3 (plugin/CLI: MIT, see `src/autodrums_ladspa.c`)
