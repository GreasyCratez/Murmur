# Murmur manual

Murmur is a granular instrument for MPC standalone hardware. This manual is for version 0.2.0.

## 1. How Murmur makes sound

1. Murmur loads one or two WAV samples: source A and source B.
2. When a sample loads, Murmur splits it into three bands: Low, Body and Air.
3. Each note starts a cloud. A cloud plays many short grains from the sample.
4. Each grain reads from Position, with a random offset (Spray). It has its own length (Size), pitch, pan and level.
5. A window shape fades each grain in and out (Sides, Tilt, Curve).
6. The amp envelope shapes the whole cloud of a note.
7. The clouds go through the filter, drift chorus, width, delay and reverb, then to Level.

Signal flow:

```
Source A --+                       +-- grain -- grain -- grain ...  (window: Sides / Tilt / Curve)
           +-- Blend (per grain) --+
Source B --+   Layers Low/Body/Air
                                   |
              cloud x amp envelope x velocity (per voice, up to 8)
                                   |
   Filter -> Drift -> Width -> Delay -> Reverb -> Level -> out
```

## 2. Pages

The function keys are CLOUD, SOURCE, SHAPE, MOD and FX. Push a key again to go to its second tab (CLOUD > TOUCH,
SOURCE > LOAD, MOD > MATRIX).

The Q-Links are in rows. Each row of four knobs is one Q-Link bank, read left to right. Touch a knob to select its
bank. Double-tap a knob to type a value.

### 2.1 CLOUD > CLOUD

The top half is the touch surface (section 3). The keys on the left:

| Key | What it does |
|---|---|
| Edit Source A / B | Selects the source that LOAD and the status line use. |
| Tempo Sync | On: Density sets a note division of the MPC tempo, not grains per second. |
| Touch Play | Touch Play: holds a note at the Root Key, so the screen plays with no pad pressed. |

| Control | Range | What it does |
|---|---|---|
| Position | 0 to 100 % | Where in the sample the cloud reads. |
| Size | 5 to 2000 ms | Grain length. |
| Density | 0.5 to 200 /s | Grains per second. With Tempo Sync on: a note division. |
| Spray | 0 to 100 % | Random offset of each grain from Position. |
| Pitch | -24 to +24 st | Pitch of all grains. |
| Pitch Spray | 0 to 24 st | Random pitch of each grain. |
| Scale | Free, Octaves, Oct + 5th, Major Chord, Minor Chord, Major, Minor, Pentatonic, Chromatic | Locks Pitch Spray to these notes. Free: no lock. |
| Reverse | 0 to 100 % | Chance that a grain plays backwards. |
| Scan | -4 to +4 x | Speed at which the cloud moves through the sample. 0 (Hold): the cloud stays at Position. |
| Jitter | 0 to 100 % | Random timing of grain starts. |
| Pan Spray | 0 to 100 % | Random pan of each grain. |
| Gain Spray | 0 to 100 % | Random level of each grain. |
| A / B Blend | 0 to 100 % | Chance that a grain comes from source B. |
| Attack | 1 to 10000 ms | Amp envelope attack. |
| Release | 1 to 15000 ms | Amp envelope release. |
| Level | 0 to 100 % | Output level. |

### 2.2 CLOUD > TOUCH

Settings for the touch surface. The top panel shows what each zone does.

| Control | Range | What it does |
|---|---|---|
| Show: Strip, Cloud, Markers | On / Off | Shows or hides each zone. A hidden zone does not catch touches. |
| Touch Play | On / Off | The same key as on the CLOUD page. |
| Springs Back (strip) | On / Off | On: the strip goes back to the centre when you lift your finger. Not for Position. |
| Goes To (strip) | Off, Pitch, Speed, Cloud 2, Size, Density, Spray, Pitch Spray, Cutoff, Blend, Reverse, Tone, Level, Position | What the strip plays. The same as the chip on CLOUD. |
| Depth (strip) | -100 to +100 % | How far the strip's ends reach, and in which direction. Not for Position. |
| Flock Lag | 0 to 3000 ms | How slowly the cloud follows your finger. 0: it jumps. |
| Snap: Off / Semitones / Scale | | For Pitch on the strip: glide, step in semitones, or step in the scale. At 50 % depth the strip's ends are +/-12 st. |
| Snap Scale | the Scale list | The scale for Snap: Scale. It is the same control as Scale on CLOUD. |

### 2.3 SOURCE > SOURCE

| Control | Range | What it does |
|---|---|---|
| Sample A | list | The sample for source A. 1 to 16 are the built-in sources. Then come the WAV files in `Murmur Samples`. |
| Tune A | -24 to +24 st | Tuning of source A. |
| Sample B | list | The sample for source B. |
| Tune B | -24 to +24 st | Tuning of source B. |
| A / B Blend | 0 to 100 % | The same control as on CLOUD. |
| Root Key | C1 to C7 | The key that plays the sample at its own pitch. Touch Play uses this key. |
| Split Lo | 60 to 1000 Hz | The split between Low and Body. A change takes effect at the next load. |
| Split Hi | 1000 to 12000 Hz | The split between Body and Air. A change takes effect at the next load. |
| Low, Body, Air | 0 to 100 % | Level of each band in every grain. |
| Layer Spray | 0 to 100 % | Gives each grain its own random band mix. |
| Rescan (key) | | Reads the `Murmur Samples` folders again. |

### 2.4 SOURCE > LOAD

A file browser for all drives.

1. Touch a line to move the cursor there.
2. Touch the lit line to open a folder, or to load a WAV.
3. Use Sample A / Sample B to select the slot that gets the file.
4. Turn Scroll to move through a long list.
5. Push Back to go up one folder.

Folders come first, then WAV files. A WAV that is not in a sample folder is copied to `Murmur Samples` on the drive
where Murmur is installed. A project then finds the file again.

### 2.5 SHAPE

| Control | Range | What it does |
|---|---|---|
| Sides | 0 to 100 % | How much of a grain is fade. 100 %: all fade, no flat top. |
| Tilt | -100 to +100 % | Moves the peak of the grain: negative = swell, positive = pluck. |
| Curve | 0 to 100 % | Soft or sharp fades. |
| Size | 5 to 2000 ms | Grain length (the same control as on CLOUD). |
| Attack | 1 to 10000 ms | Amp envelope attack. |
| Decay | 1 to 10000 ms | Amp envelope decay. |
| Sustain | 0 to 100 % | Amp envelope sustain level. |
| Release | 1 to 15000 ms | Amp envelope release. |
| Voice Mode | Poly, Mono, Legato, Drone | Poly: up to 8 clouds. Mono and Legato: one cloud. Drone: notes keep sounding. |
| Glide | 0 to 2000 ms | Pitch glide between notes. |
| Bend Range | 0 to 24 st | Pitch bend range. |
| Velocity | 0 to 100 % | How much velocity sets the level. |
| Key Track | 0 to 100 % | How much the key sets the pitch. 0 %: every key plays the same pitch. |
| Key Pos | -100 to +100 % | How much the key moves Position. |
| Fine | -100 to +100 ct | Fine tuning. |
| Pitch | -24 to +24 st | The same control as on CLOUD. |
| Level | 0 to 100 % | Output level. |

### 2.6 MOD > LFO

Two LFOs and the mod envelope. They do nothing until a matrix route uses them.

| Control | Range | What it does |
|---|---|---|
| Rate | 0.01 to 20 Hz | LFO speed. With Tempo Sync on: a note division. |
| Shape | Sine, Triangle, Saw Up, Saw Down, Square, Sample+Hold, Drift | LFO wave. The picture shows the shape. |
| Fade In | 0 to 5000 ms | The LFO fades in after each note. |
| Phase | 0 to 360 deg | Start phase. |
| Tempo Sync | On / Off | Locks the rate to the MPC tempo. |
| Retrigger | On / Off | Restarts the LFO on each new note. |
| Attack, Decay, Sustain, Release | 1 to 10000 ms, 1 to 10000 ms, 0 to 100 %, 1 to 15000 ms | The mod envelope. |

The LFOs are global: one per Murmur, not one per note.

### 2.7 MOD > MATRIX

Six routes. Each route has a source, a destination and an amount.

| Control | Range |
|---|---|
| From | None, LFO 1, LFO 2, Mod Env, Velocity, Mod Wheel, Aftertouch, Key, Random |
| To | None, Position, Scan, Size, Density, Spray, Pitch, Pitch Spray, Blend, Low, Body, Air, Pan Spray, Reverse, Cutoff, Level, Drift |
| Amount | -100 to +100 % |

Random gives a new value for each note.

### 2.8 FX

| Control | Range | What it does |
|---|---|---|
| Filter type | Off, Low Pass, Band Pass, High Pass | Filter mode. |
| Cutoff | 20 to 20000 Hz | Filter frequency. |
| Resonance | 0 to 100 % | Filter resonance. |
| Filter Env | -100 to +100 % | How much the mod envelope moves Cutoff. |
| Filter Key | 0 to 100 % | How much the key moves Cutoff. |
| Drift | 0 to 100 % | A slow, wide chorus. |
| Width | 0 to 200 % | Stereo width. 100 %: no change. |
| Pre-Delay | 0 to 250 ms | Delay before the reverb. |
| Tempo Sync (delay) | On / Off | Locks the delay time to the MPC tempo. |
| Ping Pong | On / Off | Echoes go left and right in turn. |
| Time | 1 to 2000 ms | Delay time. |
| Feedback | 0 to 95 % | Delay repeats. |
| Tone | 0 to 100 % | Delay brightness. |
| Mix | 0 to 100 % | Delay level. |
| Size | 0 to 100 % | Reverb room size. |
| Decay | 0.3 to 30 s | Reverb time. |
| Damping | 0 to 100 % | Reverb high-frequency loss. |
| Mix | 0 to 100 % | Reverb level. |

## 3. The touch surface

All zones are ordinary parameters. You can record touches as automation.

### 3.1 Zones

| Zone | Across | Up / down |
|---|---|---|
| Touch strip (the sample's waveform is drawn in it) | Strip To. Position (default): where in the sample; the Position knob follows your finger. Any other target: bent around its knob by Strip Depth, the centre is the knob | none |
| Cloud pad (right) | Spray | Density |

- **Pick what the strip plays:** touch the chip next to TOUCH STRIP. A list of targets opens over the strip. Touch
  one; the list closes. Done, or a touch outside the list, closes it too.
- Targets: Position, Pitch, Speed, Cloud 2, Size, Density, Spray, Pitch Spray, Cutoff, Blend, Reverse, Tone, Level, Off.
- For a bend, the centre (0.5) is always "no change". The strip's ends read "-" and "+".
- Pitch spans +/-24 st at full depth.
- Cloud 2 adds a second read position. The finger sets where it reads. The distance from the centre sets how many
  grains go there.

### 3.2 Following the finger

- On Position, the cloud follows your finger. Flock Lag sets how slowly (0: it jumps).
- Up to 0.3.0 there was also a ribbon under the strip and a Steer / Bow switch. They are gone; projects that used
  them still load and play.

### 3.3 Live markers

The waveform in the touch strip shows where the engine reads:

- a bright line at the current read position;
- brackets at the edges of the Spray window;
- a dotted line for Cloud 2 when it is in use.

Murmur's worker thread updates them about 16 times a second. Show > Markers turns them off.

## 4. Programs

| # | Program | # | Program |
|---|---|---|---|
| 1 | Init | 14 | Particle Pluck |
| 2 | Starling Pad | 15 | Drone Field |
| 3 | Glass Rain | 16 | Pulse Cloud |
| 4 | Slow Tide | 17 | Layered Breath |
| 5 | Dust Choir | 18 | A > B Morph |
| 6 | Bowed Air | 19 | Lo-Fi Ember |
| 7 | Frozen Bell | 20 | Nylon Haze |
| 8 | Tape Halo | 21 | Wheel Freeze |
| 9 | Ghost Keys | 22 | Touch Glide |
| 10 | Grain Bass | 23 | Tape Scrub |
| 11 | Murmur Lead | 24 | Two Clouds |
| 12 | Shimmer Octaves | 25 | Penta Choir |
| 13 | Reverse Bloom | 26 | Starling |

The programs are levelled to within 1 dB of each other (about -19 dBFS RMS on a held four-note chord).

Built-in sources: 1 Glass Pad, 2 Dust Choir, 3 Bowed Metal, 4 Felt Piano, 5 Tape Strings, 6 Kalimba, 7 Breath,
8 Vinyl Room, 9 Bell Tree, 10 Sub Drone, 11 Vowels, 12 Rain Glass, 13 Organ Swell, 14 Nylon Pluck, 15 Drum Loop,
16 Night Birds.

## 5. Procedures

### 5.1 Play a sample with no keys

1. Select the program Touch Glide. Touch Play is on: a note sounds with no pad pressed.
2. Drag your finger slowly along the touch strip (on Position). The cloud glides through the sample.
3. Drag faster to get a scratch.
4. Turn Touch Play off to stop the note.

### 5.2 Play two parts of a sample at once

1. Select the program Two Clouds.
2. Hold a note.
3. Slide your finger along the touch strip (it is on Cloud 2). Cloud 2 reads from a second position.

### 5.3 Use your own sample

1. Copy a WAV file to a folder named `Murmur Samples` at the top of a drive.
2. Open SOURCE > SOURCE and push Rescan.
3. Turn Sample A to select the file.

### 5.4 Reduce the CPU load

1. Turn Density down.
2. Turn Size down.
3. Play fewer notes at the same time, or set Voice Mode to Mono.
4. Set the reverb Mix to 0 % if you do not need the reverb.

## 6. Limits

- Sources are kept up to 20 s each. Murmur cuts longer files at 20 s.
- The grain pool holds 96 grains on 64-bit MPCs and 48 grains on 32-bit MPCs. When it is full, new grains are skipped.
  Grains that play are never cut short.
- Every grain mixes all three layers. The bands do not have their own pan or size.
- The LFOs are global, one per instance.
- Long choice lists (Scale, LFO Shape, matrix From and To) are knobs that show their value. The MPC's pop-up list
  menu is blank for third-party plugins on MPC OS 3.10.1.12.
- Not tested on hardware: two fingers on two zones at the same time, Springs Back (a skin feature not tried on an MPC
  before), and touch moves recorded as automation.

## 7. CPU

| | Measured | Where |
|---|---|---|
| Host simulator, default program, 4-note chord | 1.2 % of one core | desktop PC (for comparison only) |
| 48 stereo grains, three layers each | 3.2 % of real time | desktop PC, `tests/dsp_test.cpp` |
| On the MPC | not measured | |

The MPC's ARM CPU runs this type of code 6 to 12 times slower than a desktop PC. Expect about 5 to 15 % of one core
for a default patch, and up to about 30 % for a dense patch. This is an estimate.

32-bit MPCs use linear interpolation and half the grain pool to save CPU. The cost follows Density x Size x the number
of held notes. The reverb uses no CPU when its Mix is 0 %.

## 8. Threads and safety

- The audio thread never allocates memory, locks, logs or reads files.
- A low-priority worker thread loads samples, splits them into bands, runs the LOAD browser, draws the waveform and
  sends the live markers.
- A sample swap waits until no grain reads the old sample. Tests with 8 voices at 200 grains/s showed no clicks.
