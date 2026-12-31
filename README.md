# Murmur

Murmur is a granular instrument for Akai MPC standalone hardware. It plays one or two WAV samples as a cloud of short
grains.

![Murmur, the CLOUD page](docs/screenshots/murmur.png)

- Two sources, A and B. Blend sets how many grains come from each source.
- Novum-style layers: each sample is split into Low, Body and Air bands when it loads.
- Pitch spray can lock to a scale.
- Four voice modes: Poly (8 clouds), Mono, Legato and Drone.
- Two LFOs, a mod envelope and a 6-slot modulation matrix.
- Filter, drift chorus, ping-pong delay and reverb after the cloud.
- A touch surface: a touch strip over the sample's waveform that plays the target you pick (Position by default),
  and the cloud pad (Spray across, Density up).
- 26 programs and 16 built-in sources.

Not affiliated with or endorsed by the makers of the original hardware or software.

The full manual is in [docs/MANUAL.md](docs/MANUAL.md).

## Requirements

- An MPC standalone (X, Live, Live II, One, One+, Key 61, Key 37, Force, Live III, XL) with MPC OS 3.10.1 or later.
- Preferences > Enhancements (Beta) > Enable Enhancements, then External Plugin Support. Restart if the MPC tells you to.

Does not run on the MPC Sample.

## Install

Use the OpenMPC Plugin Manager, or do these steps:

1. Download `Murmur-<version>-mpc-sdk.zip` from the releases page.
2. Unzip it. You get the folder `GreasyCratez - VST - Murmur`.
3. Copy that folder into the folder `VST2 Plugins` at the top of a drive the MPC can see. Make the folder if it is not
   there.
4. Load Murmur as a plugin instrument on a track.

**Your own samples:** put WAV files in a folder named `Murmur Samples` at the top of any drive, then push Rescan. Or
use SOURCE > LOAD to open a WAV from any drive. Murmur copies a WAV that is not in a sample folder into
`Murmur Samples` on the drive where Murmur is installed. This is the only place where Murmur writes files.

## Pages and Q-Links

The Q-Links are in **rows**. Each row of four knobs on the screen is one Q-Link bank, read left to right. The MPC
shows a frame around the bank that the Q-Links control.

| Key | Tab | Q-Link banks (rows, left to right) |
|---|---|---|
| CLOUD | CLOUD | Position, Size, Density, Spray / Pitch, Pitch Spray, Scale, Reverse / Scan, Jitter, Pan Spray, Gain Spray / A / B Blend, Attack, Release, Level |
| CLOUD | TOUCH | Goes To, Depth, Flock Lag, Snap Scale (strip) |
| SOURCE | SOURCE | Sample A, Tune A, Sample B, Tune B / A / B Blend, Root Key, Split Lo, Split Hi / Low, Body, Air, Layer Spray |
| SOURCE | LOAD | Scroll |
| SHAPE | SHAPE | Sides, Tilt, Curve, Size / Attack, Decay, Sustain, Release / Glide, Bend Range, Velocity, Key Track / Key Pos, Fine, Pitch, Level |
| MOD | LFO | LFO 1: Rate, Shape, Fade In, Phase / LFO 2: Rate, Shape, Fade In, Phase / Mod envelope: Attack, Decay, Sustain, Release |
| MOD | MATRIX | From 1-4 / To 1-4 / Amount 1-4 / Amount 5-6 |
| FX | FX | Cutoff, Resonance, Filter Env, Filter Key / Drift, Width, Pre-Delay / Time, Feedback, Tone, Mix (delay) / Size, Decay, Damping, Mix (reverb) |

On the CLOUD, SOURCE, SHAPE and FX pages the banks are four panels: top left, top right, bottom left, bottom right.

**Program mode Q-Links (1 to 16):** Position, Size, Density, Spray, Pitch, Pitch Spray, Scan, Reverse, Blend, Layer
Spray, Cutoff, Drift, Delay Mix, Reverb Mix, Attack, Release.

### Skin previews

| | |
|---|---|
| ![CLOUD](docs/skin-preview/Murmur%20-%2001%20CLOUD%20CLOUD.png) | ![TOUCH](docs/skin-preview/Murmur%20-%2002%20CLOUD%20TOUCH.png) |
| ![SOURCE](docs/skin-preview/Murmur%20-%2003%20SOURCE%20SOURCE.png) | ![LOAD](docs/skin-preview/Murmur%20-%2004%20SOURCE%20LOAD.png) |
| ![SHAPE](docs/skin-preview/Murmur%20-%2005%20SHAPE%20SHAPE.png) | ![LFO](docs/skin-preview/Murmur%20-%2006%20MOD%20LFO.png) |
| ![MATRIX](docs/skin-preview/Murmur%20-%2007%20MOD%20MATRIX.png) | ![FX](docs/skin-preview/Murmur%20-%2008%20FX%20FX.png) |

The previews are offline renders. The text on the LOAD page is sample text.

## Tested on

| Version | Device | MPC OS | Date |
|---|---|---|---|
| 0.3.3 | MPC Key 61 | 3.10.1.12 | 2026-12-14 |
| 0.3.1 | MPC Key 61 | 3.10.1.12 | 2026-12-06 |
| 0.2.0 | MPC Key 61 | 3.10.1.12 | 2026-12-05 |

From [tested.json](tested.json). 0.3.4 only adds the Sounds mode tile and Track Edit icon to 0.3.3, which was tested on the MPC Key 61; 0.3.4 itself has not been on an MPC. Not tested on a 64-bit MPC.

## Build from source

Put this folder in `<sdk>/plugins/` of Akai's MPC Plugin SDK, or set `MPC_SDK`. Then run
`python tools/build_all.py` (needs Python with numpy and Pillow). Releases: [docs/RELEASING.md](docs/RELEASING.md).

## Contact

Found a bug? Open an issue here with the plugin version, your MPC model and MPC OS version.
Anything else: [support@greasy.wtf](mailto:support@greasy.wtf). New releases and announcements:
[Discord](https://greasy.wtf/discord). Made something with it? We love being tagged:
[X @GreasyCratez](https://x.com/GreasyCratez) · [Instagram @greasy.wtf](https://instagram.com/greasy.wtf),
or post it in #show-and-tell on [Discord](https://greasy.wtf/discord).
All GreasyCratez plugins: [greasy.wtf/cratez](https://greasy.wtf/cratez) and [mpcplug.com](https://mpcplug.com).
The plugins are free. [Leave a tip](https://ko-fi.com/greazy).

## Licence

- Code: MIT, Copyright (c) 2026 GreasyCratez. See [LICENSE](LICENSE).
- Built-in sources (`Content/Samples`): made from code by `tools/make_content.py` (additive, modal, Karplus-Strong and
  noise synthesis). They contain no recorded or third-party audio. Same MIT licence. You can use them in your music.
- Skin fonts: Barlow Semi Condensed and Montserrat, SIL Open Font License 1.1 (`tools/fonts/OFL*.txt`). The plugin
  ships only the images drawn with them.
- No code from MPC firmware or Steinberg's VST SDK. Built on the MPC Plugin SDK's header-only framework.

## Changes

- 0.3.4 (2026-12-21): Sounds mode tile and Track Edit icon added. Sound, parameters and Q-Links unchanged.
- 0.3.3 (2026-12-12): picking a preset in the MPC's PRESET menu now moves the knobs on the screen to the preset's
  values. Before, the sound changed but the knobs kept showing the old settings. Sound and parameters unchanged.
- 0.3.1: the ribbon under the strip and the Steer / Bow switch are gone (they did not work on the MPC). Their
  parameters stay, hidden, not automatable and ignored, so saved projects load; a project saved in Bow mode plays
  normally. The strip and the cloud pad are taller; Touch Play is one wide key. Programs: Touch Bow > Touch Glide,
  Ribbon Choir > Penta Choir (the strip on Pitch, snapped to the pentatonic scale), Starling Steer > Starling, Two
  Clouds keeps its second cloud on the strip (Cloud 2). The TOUCH tab has one Q-Link set: Goes To, Depth, Flock Lag,
  Snap Scale.
- 0.3.0: the waveform pad is now a touch strip (the waveform and live markers stay inside it) with a target chip and
  pick-list (Position, the default, plays the Position knob itself; the rest bend around their knob; the list closes
  when you pick). Position is a new target for the strip and the ribbon; the ribbon's target has a chip on the main
  page too; the orb is now the cloud pad, framed like the strip. Parameters renamed (ids kept): Touch Y > Strip, Pad Y
  > Strip To, Pad Y Depth > Strip Depth, Pad Spring > Strip Spring, Pad > Touch Strip, Orb Pad > Cloud Pad. New screen
  parameter Open List (last). Touch Bow, Tape Scrub, Two Clouds and Starling Steer now put the strip on Position.
- 0.2.0: touch surface (waveform pad, ribbon, orb pad, Steer and Bow, Touch Play, live markers), TOUCH tab, 5 touch
  programs.
- 0.1.0: first version.
