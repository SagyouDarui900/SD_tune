# SD-Tune

[日本語](README.md) | [English](README.en.md)

SD-Tune is a 64-bit VST3 plugin that detects the pitch of input audio and corrects it to a specified scale or MIDI note. In addition to pitch correction, it provides two independent harmony voices and formant shifting.

- **Format**: VST3 (64-bit)
- **Operating system**: Windows 10 / Windows 11 (x64)
- **Framework**: JUCE 8 (C++20)
- **Version**: 1.0.8
- **License**: MIT License (plugin source code)

## Features

- **YIN pitch detection and voiced gate**
  - Automatic decimation by sample rate (`44.1 / 48 kHz`: 1, `88.2 / 96 kHz`: 2, `192 kHz`: 4), parabolic interpolation, and octave-continuity hysteresis (`±12 st ± 80 cent`).
  - Fixed `2.0 ms` analysis hops, independent of the host buffer size, over `65.0 Hz–1400.0 Hz` (C2–F6).
  - RMS (`-58.0 dBFS` or above), CMNDF (`0.30` or below), energy ratio above 4 kHz (`0.55` or below), and ZCR (`0.35` or below) identify unvoiced segments and sibilance. In unvoiced segments, the target pitch is held and Tone 1 crossfades to dry audio over `3.0 ms` while Tone 2 is muted.
- **Target pitch selection and vibrato control**
  - Target pitch follows this priority order: `To MIDI` (monophonic, last-note priority) → `To MIDI + MIDI Chord` → `To Scale` (12-note switches / scale preset) → `Thru`.
  - When unvoiced audio continues for `50 ms`, the IIR state and EPOCH tracking are reset together.
  - Vibrato separation with a `6.0 Hz` first-order low-pass filter (`Nuance`), IIR portamento (`Tune Speed`, `0–150 ms`), and overall correction amount (`Amount`).
- **Dual peak-sync TD-PSOLA engine**
  - EPOCH tracking runs at the native rate before decimation, which limits time-quantization jitter at high sample rates.
  - Tone 1 and Tone 2 share the corrected pitch trajectory, each with independent Transpose, Fine, Formant Shift, Formant Preserve (`Presv`), Level, and equal-power Pan (4-point cubic Catmull-Rom interpolation and normalized OLA).
- **Fixed latency compensation (PDC) and output protection**
  - Fixed `16.0 ms` lookahead PDC (`706 / 768 / 1411 / 1536 / 3072` samples) is reported to the host at all sample rates, keeping Tone 1, Tone 2, and Bypass in phase and time sync.
  - During host bypass, `processBlockBypassed()` delays the input by `16.0 ms` and outputs it, so the delay amount is kept. Pitch detection, PSOLA, and the limiter do not run during bypass.
  - Zero-latency two-stage safety limiter at the output (`-0.3 dBFS` soft-knee IIR and `0.0 dBFS` hard clamp).
- **Real-time processing and user interface**
  - Lock-free implementation with no dynamic memory allocation in `processBlock()` (`juce::AbstractFifo` packet transfer at `8.0 ms` intervals).
  - Fixed aspect ratio (`16:10`) resize (reference `960 × 600 px`). The UI uses a fixed Light / Orange palette. There is no theme switch. Display fonts are Audiowide and Share Tech Mono.
  - Auto-scrolling mini keyboard, `160`-point (`1.28 s`) pitch trajectory scope, and detune meter (`-50 cent to +50 cent`).
  - The `A` / `B` button in the header compares two setting slots. Click switches slots; right-click copies the current slot to the other slot. Switching does not send automation notifications to the host.

## Glossary

- **YIN algorithm**: A method that estimates the fundamental frequency (pitch) of an audio signal from its autocorrelation function and difference function.
- **CMNDF (Cumulative Mean Normalized Difference Function)**: A cumulative mean normalized difference function computed inside the YIN algorithm. A smaller value means the input signal is more periodic (voiced).
- **ZCR (Zero-Crossing Rate)**: The number of times an audio waveform crosses the zero-amplitude axis in a fixed time. Unvoiced segments with much sibilance or noise have a higher value.
- **TD-PSOLA (Time-Domain Pitch Synchronous Overlap-Add)**: A time-domain signal processing method that cuts short windows from an audio waveform in sync with the pitch period (EPOCH) and overlaps them at the target pitch interval to change pitch or formants.
- **Formant**: A peak in the frequency spectrum produced by vocal-tract resonance. Formant Preserve keeps the original voice character when the pitch changes.
- **PDC (Plugin Delay Compensation)**: A function that reports the delay caused by lookahead processing inside a plugin to the DAW, so playback timing matches other tracks.
- **EPOCH**: The start position of one pitch period in an audio waveform. TD-PSOLA cuts waveform windows in sync with this position.
- **A/B slot**: An area that holds one of two parameter settings. A and B can be switched to compare settings.

## Usage

1. Select the scale notes allowed as correction targets with the `SCALE PRESET` button or the 12 note-name switches at the top. To specify pitch with MIDI notes, enable `To MIDI` (single note) or `MIDI Chord` (chord).
2. Adjust `Tune Speed`, `Nuance`, and `Amount` for correction tracking speed, vibrato retention, and overall amount.
3. In the `Tone 1` / `Tone 2` sections, set Level, Pan, pitch shift (`Trans` / `Fine`), formant shift (`Shift`), and formant preserve (`Presv`) for each voice.

### Screen operations

| Operation | Action |
| :--- | :--- |
| Drag / mouse wheel | Change a parameter value |
| Double-click | Return a parameter to its initial value |
| `Alt` + click / `Shift` + double-click | Enter a value from the keyboard |
| Header `A` / `B` button (click) | Switch A/B slots |
| Header `A` / `B` button (right-click) | Copy the current slot to the other slot |
| Drag the lower-right corner of the window | Resize while keeping the `16:10` aspect ratio |

## Parameters

All parameters support DAW automation and project save.

| Parameter ID | Display name | Range / choices | Initial value | Description |
| :--- | :--- | :--- | :--- | :--- |
| `tune_speed` | Tune Speed | `0.0 to 100.0 %` | `85.0 %` | Pitch correction tracking speed (portamento time `0–150 ms`) |
| `nuance` | Nuance | `0.0 to 100.0 %` | `80.0 %` | Amount of vibrato suppression, from the vibrato component extracted with a 6.0 Hz LPF |
| `amount` | Amount | `0.0 to 100.0 %` | `100.0 %` | Ratio of the correction target applied to the detected pitch |
| `calib` | Calib | `430.0 to 450.0 Hz` | `440.0 Hz` | Frequency of reference note A4 |
| `tune_scale` | To Scale | `Off` / `On` | `On` | Enables snapping to the 12-note scale setting |
| `tune_midi` | To MIDI | `Off` / `On` | `Off` | Enables correction to input MIDI notes (single note, last-note priority) |
| `tune_chord` | MIDI Chord | `Off` / `On` | `Off` | Enables snapping to multiple input MIDI notes (chord) |
| `scale_c` to `scale_b` | Scale C to B | `Off` / `On` | `On` (all notes) | The 12 note-name switches allowed when `To Scale` is on |
| `master_vol` | Master Vol | `-24.0 to +12.0 dB` | `0.0 dB` | Final output level |
| `byp_level` | Bypass Level | `-60.0 to +6.0 dB` | `-60.0 dB` | Output level of the uncorrected dry audio (Bypass path) |
| `byp_pan` | Bypass Pan | `-100.0 to +100.0 %` | `0.0 %` | Left/right position of the uncorrected dry audio (Bypass path) |
| `t1_level` | Tone 1 Level | `-60.0 to +6.0 dB` | `0.0 dB` | Tone 1 output level |
| `t1_pan` | Tone 1 Pan | `-100.0 to +100.0 %` | `0.0 %` | Tone 1 left/right position |
| `t1_trans` | Tone 1 Trans | `-12 to +12 st` | `0 st` | Tone 1 transpose in semitones |
| `t1_fine` | Tone 1 Fine | `-100.0 to +100.0 cent` | `0.0 cent` | Tone 1 fine adjustment in cents |
| `t1_shift` | Tone 1 Shift | `-12.0 to +12.0 st` | `0.0 st` | Tone 1 formant shift amount |
| `t1_presv` | Tone 1 Presv | `Off` / `On` | `On` | Enables Tone 1 formant preserve |
| `t2_level` | Tone 2 Level | `-60.0 to +6.0 dB` | `-60.0 dB` | Tone 2 output level |
| `t2_pan` | Tone 2 Pan | `-100.0 to +100.0 %` | `0.0 %` | Tone 2 left/right position |
| `t2_trans` | Tone 2 Trans | `-12 to +12 st` | `0 st` | Tone 2 transpose in semitones |
| `t2_fine` | Tone 2 Fine | `-100.0 to +100.0 cent` | `0.0 cent` | Tone 2 fine adjustment in cents |
| `t2_shift` | Tone 2 Shift | `-12.0 to +12.0 st` | `0.0 st` | Tone 2 formant shift amount |
| `t2_presv` | Tone 2 Presv | `Off` / `On` | `On` | Enables Tone 2 formant preserve |

## Factory Presets

| # | Preset name | Settings |
| :---: | :--- | :--- |
| 1 | `INIT` | Standard chromatic correction (`Speed 85%`, `Nuance 80%`, `Amount 100%`) |
| 2 | `KEROVEE HARD` | Stepped pitch correction with tracking speed and nuance suppression at maximum (`Speed 100%`, `Nuance 100%`) |
| 3 | `NATURAL VOCAL` | Correction that keeps vibrato (`Speed 45%`, `Nuance 30%`, `Amount 85%`) |
| 4 | `OCTAVE DOUBLE` | Tone 1 body with a Tone 2 `-12 st` formant-preserved octave layer (`-6.0 dB`) |
| 5 | `3RD HARMONY` | Tone 1 (`Pan -20%`) with a Tone 2 `+4 st` major-third harmony (`Level -4.5 dB`, `Pan +20%`, `Shift +1.5 st`) |
| 6 | `FORMANT SHIFT` | `+5 st` pitch shift with formant tracking (`Presv OFF`) for voice character change |

## Installation and Build

### Installation

#### Installer (recommended)

1. Download `SD-Tune-v1.0.8-win64-setup.exe` from the Releases page on GitHub and run it.
2. The installer places `SD-Tune.vst3` in the following directory.
   ```text
   C:\Program Files\Common Files\VST3\SD-Audio\SD-Tune.vst3
   ```
   If Windows SmartScreen shows a warning, select "More info" and then "Run anyway".
3. Start the DAW and rescan VST3 plugins.

#### ZIP (manual placement)

1. Download `SD-Tune-v1.0.8-win64-vst3.zip` from the Releases page on GitHub.
2. Extract the zip and place the `SD-Tune.vst3` folder in the following directory.
   ```text
   C:\Program Files\Common Files\VST3\SD-Tune.vst3
   ```
   Placing it in the `SD-Audio` subfolder (`C:\Program Files\Common Files\VST3\SD-Audio\SD-Tune.vst3`) is also acceptable.
3. Start the DAW and rescan VST3 plugins.

### Build steps (Windows x64)

Requirements: Windows 10 / 11 (x64), CMake 3.22 or later, Visual Studio 2022 (Desktop development with C++ workload)

```powershell
# 1. Clone with the JUCE submodule
git clone --recurse-submodules https://github.com/SagyouDarui900/SD-tune.git
cd SD-tune

# 2. Configure CMake
cmake -S . -B build -G "Visual Studio 17 2022" -A x64

# 3. Release build
cmake --build build --config Release -- /nr:false /m:1
```

> `/nr:false /m:1` avoids the wait state caused by MSBuild node reuse in the Visual Studio 2022 Build Tools environment.

The build output is `build/SDTune_artefacts/Release/VST3/SD-Tune.vst3`.

### Tests

```powershell
ctest --test-dir build -C Release --output-on-failure
```

- `PitchDetectorTest`: Unit tests for YIN pitch detection and the voiced gate
- `PsolaVoiceTest`: Tests for TD-PSOLA voice pitch and formant conversion
- `TargetResolverTest`: Tests for the target pitch priority chain
- `IntegrationTest`: End-to-end integration tests for the whole processor

### CI

GitHub Actions runs the build and tests on pushes and pull requests to `main`. A push of a `v*` tag runs the Windows build and tests and creates a Release. The workflows are `.github/workflows/ci.yml` and `.github/workflows/release.yml`.

## Directory Structure

```text
SD-tune/
├── CMakeLists.txt
├── LICENSE
├── Resources/
│   └── Fonts/               # Audiowide, Share Tech Mono fonts (SIL OFL 1.1)
├── Source/
│   ├── PluginEditor.*       # GUI editor
│   ├── PluginProcessor.*    # Audio processor, APVTS, FIFO
│   ├── dsp/
│   │   ├── DcBlocker.h
│   │   ├── FactoryPresets.h
│   │   ├── PitchDetector.h
│   │   ├── PsolaVoice.h
│   │   ├── SafetyLimiter.h
│   │   ├── ScalePresets.h
│   │   └── TargetResolver.h
│   └── ui/
│       ├── PitchVisualizer.h
│       └── RetroLookAndFeel.h
├── Tests/
│   ├── IntegrationTest.cpp
│   ├── PitchDetectorTest.cpp
│   ├── PsolaVoiceTest.cpp
│   └── TargetResolverTest.cpp
├── .github/
│   └── workflows/
│       ├── ci.yml
│       └── release.yml
├── installer/
│   └── SD-Tune.iss          # Windows installer (Inno Setup)
└── JUCE/                    # git submodule (JUCE 8)
```

## License

- **Plugin source code**: MIT License ([LICENSE](LICENSE), Copyright (c) 2026 SD-Audio)
- **Embedded fonts**: SIL Open Font License 1.1 (`Resources/Fonts/Audiowide-OFL.txt`, `Resources/Fonts/ShareTechMono-OFL.txt`)
- **JUCE 8**: Subject to the [JUCE license terms](https://juce.com/juce-8-licence/)
