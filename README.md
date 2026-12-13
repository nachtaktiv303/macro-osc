# Macro Osc

A small polyphonic **macro-oscillator synth** for the Pioneer DJ TORAIZ SP-16, built to the
[sp16plugins](https://github.com/hdslave/sp16plugins) CLAP standard. Each voice is a Mutable Instruments **Plaits**
macro oscillator (all 24 engines), shaped by Plaits' own internal decay envelope and low-pass gate — no extra
effects, just the oscillator.

Runs in any sp16plugins host on the unit (freesp16, DriftOS, LiveSP16) and in CLAP hosts on the desktop.

## Install (SP-16)

Unzip the release (`macro-osc-unit.zip`) at the **root of a FAT32 USB stick** so `macro-osc.clap` lands in `Plugins/`,
the folder every compatible app shares. Choose **PLUGIN** as a track's type, then **SELECT PLUGIN** → Macro Osc.

## Controls

Six encoders (page "Macro"): **Model · Harmonics · Timbre · Morph · Decay · LPG**.
**SHIFT + encoder 1 / 2**: **Octave · Level**.

Its own screen shows a **Timbre × Morph** touch pad, the engine name (the big knob steps through the 24 Plaits
models), two envelope attenuverters (**Timbre Mod / Morph Mod**, bipolar — how much the internal decay envelope sweeps
timbre and morph), and one light per sounding voice with the level and octave.

Four voices by default (a lean fit for the SP-16's CPU).

## Build

Desktop and the unit's ARM build are done in Docker, as in the sp16plugins toolchain:

```sh
# Desktop (native): configure + build
cmake -S . -B build -G Ninja && cmake --build build
# The unit (32-bit ARM):
cmake -S . -B build-unit -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/sp16plugins-unit.cmake && cmake --build build-unit
# Package the stick ZIP from the ARM .clap:
./package.sh --name "Macro Osc" build-unit/macro-osc.clap release-docs dist/macro-osc-unit.zip
```

## Licence

MIT. The plug-in reuses the sp16plugins template (MIT, hdslave and contributors) and vendors Mutable Instruments
**Plaits** and **stmlib** (MIT, © Émilie Gillet). Full notices in [`release-docs/LICENSES.txt`](release-docs/LICENSES.txt).
