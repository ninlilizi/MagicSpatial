# Personal: one listener's own room

**Nothing in this folder is part of the MagicSpatial plugin.** It holds the repository owner's corrections for one set of speakers in one room, measured with a microphone at one seat. It is kept here only because it leans on the plugin next door. `MagicSpatial.sln` does not build it, the plugin does not need it, and its figures are wrong for any other room. If you came for MagicSpatial, ignore this folder.

## What is here

| Path | What it is |
|---|---|
| `speaker-correction/` | A small plugin, `MagicSpatial.SpeakerCorrection.dll`, holding every correction below |
| `equalizer-apo/config.txt` | The Equalizer APO configuration that goes with it |
| `speaker-correction/design.py` | Derives the speaker profile from microphone sweeps |

The corrections, each with its own dial:

| Dial | Choices | Speakers | What it does |
|---|---|---|---|
| **FrontEQ** | Off / Low / Medium / High | Front left, front right | Cuts the 160 Hz ring (8 dB left, 3.3 dB right), fills the hollow between 1.3 and 2.5 kHz, lifts the top octave 4 dB |
| **CentreEQ** | Off / Low / Medium / High | Centre | Fills 5 dB at 2.35 kHz, trims 1.3 kHz and 5.7 kHz, lifts the top octave 4 dB |
| **SurrEQ** | Off / Low / Medium / High | Surround left, surround right | Left: fills 4.7 dB at 430 Hz, trims 1 kHz and the top octave. Right: a small lift from 6 kHz up |
| **HeightEQ** | Off / Low / Medium / High | Height left, height right | Cuts the same 160 Hz ring (7 to 7.5 dB) and shelves the treble down 5 dB from 6 kHz |
| **BassEQ** | Off / On | Everything | Low shelf at 120 Hz (+5 dB) and a fill at 110 Hz (Q 2.5, +4 dB), behind a -7 dB preamp |

The four speaker dials are one measured profile: a 20 Hz to 20 kHz sweep through each speaker alone, two takes at each of three microphone positions around the seat, taken on 2027-01-01 through the receiver's own room equaliser. Each speaker is brought towards the tone of the two surrounds, drawn as a smooth line, from its own crossover upwards, with two to five broad filters and a level trim of up to 1.2 dB. Every filter and the reason for it is in `speaker-correction/SpeakerCorrection.cpp`. Only what is broad and what the three positions agree on is corrected; surround right's hole at 200 Hz is a cancellation and is left alone. Measured again with the profile on, each speaker's departure from the target fell by about a third to a half (front left 3.3 to 1.7 dB rms, centre 3.4 to 1.9, surround left 2.3 to 1.5, heights 4.7 to 3.0), all but surround right's, which was close already but for its hole (3.2 to 2.8), and the five ear-level speakers sit within 0.7 dB of each other in level.

**If the receiver's calibration is run again, or its equaliser is switched off, the profile must be measured again.**

Medium is the profile as measured; Low is half of it in dB and High half as much again. Boosts give way wherever they would take a feed past 0.9, so they never raise the peak level. The -7 dB preamp stays in force with BassEQ off, so switching it does not jump the level.

Receiver settings that belong to the same voicing (Yamaha RX-V6A, 5.1.2, speakers Small, YPAO equaliser on): crossovers front 80 Hz, centre 160 Hz, surround 160 Hz, height 120 Hz (which is why MagicSpatial's LfeCut is set to 80 Hz here), subwoofer distance 0.3 m, surround left +1.5 dB and surround right -1.0 dB against the calibration's own trims.

## How it works

The DLL has two faces.

1. **A VST plugin for Equalizer APO**, placed ahead of MagicSpatial. It applies the bass voicing to everything that passes and carries the five dials.
2. **A MagicSpatial speaker correction module.** The profile has to act on single speaker feeds, and in the stereo upmix those exist only inside MagicSpatial: they leave it as spatial objects, which no later filter can reach, and a filter ahead of it would brighten the surrounds and heights too. MagicSpatial therefore looks for a DLL of this name in its own folder and passes every speaker feed but the subwoofer's through it (`src/core/SpeakerCorrectionApi.h`).

The dials set on the first face reach the second through the DLL's own memory, so **both faces must be the same loaded file**: keep the DLL in the folder MagicSpatial.dll is loaded from, and point Equalizer APO at that copy. If the DLL is present but not in Equalizer APO's chain, the profile runs at Medium and there is no bass voicing.

## Building

```
MSBuild personal\speaker-correction\OwnerSpeakerCorrection.vcxproj -p:Configuration=Release -p:Platform=x64
```

The output is `build\Release\MagicSpatial.SpeakerCorrection.dll`, beside `MagicSpatial.dll`. To build both into another folder, give each project the same `-p:OutDir=` and its own `-p:IntDir=`.

## Installing

See `equalizer-apo/config.txt`: one `VSTPlugin` line for this DLL, then MagicSpatial's. The preamp and filter lines that used to precede MagicSpatial are gone: BassEQ is the same shelf and fill, and the cut that went with them is now in the fronts' and heights' profiles.

Each dial is a number in the config: the four speaker dials take `0`, `0.333333`, `0.666667` or `1` for Off to High, BassEQ takes `0` or `1`.

When it is running, `spatial.log` beside the DLLs shows `Speaker correction module loaded` from MagicSpatial and `owner speaker correction: FrontEQ=... CentreEQ=... SurrEQ=... HeightEQ=... BassEQ=...` from this plugin, the latter again on every change.

## Measuring again

See "One speaker's response" in `tools/README.md`. Switch all five dials off first. `record.exe 27 x.wav wideN` sweeps the fronts, centre and surrounds one at a time; the heights need MagicSpatial's Monitor set to "Height test" and `wide0s` / `wide1s`. Take each speaker twice at each of three microphone positions, and compare before and after within minutes of each other: the room's own reading moves by a decibel or more over half an hour.

`speaker-correction/design.py` turns the three positions' `wideresp.exe` output into a suggested set of filters and trims; its header says what it needs.

## Measuring with it

The bench in `tools/` runs MagicSpatial's own code and picks the module up the same way: copy the DLL into `build\TimingTest\` to bench with the profile at Medium, and remove it to bench the plugin alone. The reference figures in `tools/README.md` are for the plugin alone.
