# Measuring tools

Two sets of tools for checking the upmix by measurement instead of by ear. Neither is part of the plugin build.

- **Bench** (`bench/`): compiles the plugin's own sources with a stand-in for the spatial audio writer, runs a WAV through it with no audio device, and reports what each speaker group is sent.
- **Microphone** (`mic/`): plays test signals through the real system, records them with the default recording device, and compares recordings.

## Building

From Git Bash with `cl.exe` on the PATH (a Visual Studio developer prompt):

```
bash tools/build.sh
```

Everything is built into `build/TimingTest/`, which git ignores.

## Bench

```
bash tools/bench.sh "track one.wav" "track two.wav"
```

Takes stereo PCM WAVs at any sample rate and prints, for the plugin as it stands in `src/`:

1. **A known-ingredient scene.** A synthetic mix of a centred voice, centred drum hits, a plucked lead panned left and unrelated left/right reverberation, with each ingredient traced into every speaker feed, and the lead's attack against its sustain.
2. **Per track:** the power of each speaker group against plain stereo, how far the heights dip against the rears, how much the left-right balance of the rears and heights moves and whether it follows the fronts, how alike the two feeds of each pair are in every octave, a third-octave chart of total power against plain stereo, and every moment a feed exceeds the output stage's soft knee with what the rounding costs.

`build/TimingTest/bands.exe <wav> [seconds] [<param index> <value> ...]` runs the band chart alone and can set plugin parameters, for example `6 0` for BassMgmt = Plugin.

`build/TimingTest/scene.exe <wav> [<param index> <value> ...]` sets parameters the same way for the scene and the track figures, for example `11 0.6667` for RearLead = 2 ms.

To measure a change without editing the source:

```
bash tools/variant.sh <name> <file under src/> <sed expression> <wav> [...]
```

It copies `src/`, applies the one edit, builds the bench against the copy and runs `bench.sh` on it.

### Reference figures

Stereo path, defaults (5.1.2, Heights +6 dB, Rears 0 dB, Clarity Low, BassMgmt Receiver). Figures are relative to the fronts, so they move a little with the Clarity setting.

| Scene figure | Value |
|---|---|
| Centred voice: centre / rear L / rear R | -11.8 / -16.4 / -15.1 dB |
| Lead panned left: rear L / rear R | -7.0 / -14.3 dB |
| Lead panned left: height L / height R | -11.3 / -18.2 dB |
| Lead attack in the heights (sustain) | -14.9 dB (-8.4 dB) |

On two full-length reference tracks, a dense electronic mix with near-mono bass and a rock mix with wide bass:

| Track figure | Near-mono bass | Wide bass |
|---|---|---|
| Total power against plain stereo, whole band | +0.3 dB | +1.4 dB |
| Largest departure in any third octave | +1.5 dB at 250 Hz | +2.8 dB at 160 Hz |
| Rears / heights against plain stereo | -7.0 / -9.2 dB | -5.0 / -4.9 dB |
| Left-right movement 400 Hz-4 kHz: fronts / rears | 3.0 / 2.6 dB | 2.0 / 1.3 dB |
| Agreement of the rears' lean with the fronts' | 0.77 | 0.71 |
| Time a height feed spends over the soft knee | none | under 1 ms in 203 s |

The likeness table gives two figures per pair of feeds and octave. `sum` is their correlation: +1 means both speakers play the same signal, 0 unrelated signals, -1 the same signal inverted. `tie` is their coherence: it stays at 1 when one feed is a fixed filtering of the other, so a phase chain or a delay does not lower it. Paths with square brackets must be given with a drive letter (`D:/...`), not as `/d/...`.

| Likeness (`sum`) | Near-mono bass | Wide bass |
|---|---|---|
| Fronts left/right, 250 Hz-2 kHz | +0.52 to +0.65 | +0.35 to +0.43 |
| Rears left/right, 125-500 Hz | +0.97 to +1.00 | +0.97 to +1.00 |
| Rears left/right, 500 Hz-1 kHz / 1-2 kHz | +0.81 / +0.58 | +0.88 / +0.70 |
| Rears left/right, 2-4 kHz / 4-8 kHz / 8-16 kHz | +0.21 / -0.70 / +0.27 | +0.07 / -0.76 / +0.35 |
| Rears left/right, `tie`, all octaves | 0.90 to 1.00 | 0.96 to 1.00 |
| Rear against the front on its own side, all octaves | within ±0.37 | within ±0.29 |

## Microphone

All recordings are mono float WAVs from the default recording device. The microphone must not move and the playback volume must not change between the recordings being compared.

### Echo: what the upmix adds in time

```
build\TimingTest\record.exe 24 off.wav play     (plugin disabled)
build\TimingTest\record.exe 24 on.wav play      (plugin running)
build\TimingTest\compare.exe off.wav on.wav
```

`record.exe ... play` plays short sweeps as a centred, a left-only, a right-only and an antiphase sound. `compare.exe` reports, for each, the strongest arrival in windows before and after the main arrival, in dB under it, for both recordings. An arrival the plugin adds shows as a figure well above the plugin-off column. Recordings of the same build taken hours apart differed by up to about 3 dB in the late windows, so smaller differences mean nothing.

### Arrival time and level of each speaker

Set Monitor to "Timing test", then:

```
build\TimingTest\record.exe 20 seat.wav
build\TimingTest\analyse.exe seat.wav
```

The plugin sends a sweep to each speaker in turn. `analyse.exe` reports each speaker's arrival time and level against the front left. Every speaker must be connected, or the labels shift.

### Bass level between two settings

```
build\TimingTest\record.exe 25 a.wav bass
build\TimingTest\record.exe 25 b.wav bass
build\TimingTest\basscmp.exe a.wav b.wav
```

Plays steady centred tones at 30, 40, 50, 80 and 160 Hz and reports each tone's level in both recordings, how far it stands above the room's noise, and the difference. A tone less than about 10 dB above the room cannot be trusted. The 160 Hz tone is a control when comparing bass-management settings, since it should not change.

### Bass response at the microphone

```
build\TimingTest\record.exe 31 a.wav sweep
build\TimingTest\bassresp.exe a.wav [b.wav ...]
```

Plays a marker chirp and then a 24 second centred sweep from 12 to 700 Hz (`sweepl` and `sweepr` play one channel alone). `bassresp.exe` reports the level in each twelfth octave from 20 to 400 Hz against the recording's typical 40-300 Hz level, how far it stands above the room's noise, the speakers' second and third harmonic distortion, and any narrow dips. With several recordings it prints them side by side.

Take every measurement twice and compare the two: bands that differ by more than about 1 dB cannot be trusted. The tool names the frequencies during which another sound was picked up, and a gap in playback shows only as a disagreement between takes. A band less than about 15 dB above the noise is unreliable, as are the distortion figures wherever they jump from band to band. The result includes the microphone's own bass response and holds only for where the microphone stands.

Use an omnidirectional measurement microphone for this, such as the one supplied with a receiver for its room calibration. A directional voice microphone under-reads the bass at a distance: one read 50-90 Hz some 10 dB low against an omnidirectional microphone in the same room. `record.exe` asks Windows for the unprocessed signal, because a sound card's noise suppression gates a quiet sweep to silence; it prints whether that was granted, and the recording level.

### One speaker's response

```
build\TimingTest\record.exe 27 fl.wav wide0
build\TimingTest\record.exe 27 sl.wav wide4
build\TimingTest\wideresp.exe fl.wav sl.wav
```

`wideN` plays a marker chirp and a 20 second sweep from 20 Hz to 20 kHz on output channel N alone: 0 front left, 1 front right, 2 centre, 4 surround left, 5 surround right. It also holds a small steady offset on the two surround channels, which the plugin takes for a 5.1 source, so every channel goes straight to its own speaker with no upmix; the log shows `channel bed` while it plays. `wideresp.exe` prints the power in each third octave from 50 Hz to 16 kHz against the first recording's typical 300 Hz - 3 kHz level, so speakers recorded at one volume setting compare directly in level and in tone. It reads the speaker's sound together with the room's reply over 0.6 seconds. Below the receiver's crossover the reading is the subwoofer's. The microphone's own treble response is in every reading, so compare speakers with each other instead of judging one alone.

To measure a height speaker, set Monitor to "Height test" and play the same sweep as a stereo source:

```
build\TimingTest\record.exe 27 hl.wav wide0s
build\TimingTest\record.exe 27 hr.wav wide1s
```

An endpoint with eight channels has no height channels to play a sweep on. In this mode the plugin sends the source's left channel, with nothing done to it, to the left height speaker and its right to the right, and nothing anywhere else, so `wide0s` plays from the left height alone and `wide1s` from the right, at the level the other speakers' sweeps have.

`record.exe ... tone` plays pink noise for a tonal comparison. A single fixed microphone cannot judge tone when the set of playing speakers changes between recordings, so no analysis tool is provided for it; use the bench.
