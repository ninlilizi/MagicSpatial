# Personal: one listener's own room

**Nothing in this folder is part of the MagicSpatial plugin.** It holds the repository owner's corrections for one set of speakers in one room, measured with a microphone at one seat. It is kept here only because it leans on the plugin next door. `MagicSpatial.sln` does not build it, the plugin does not need it, and its figures are wrong for any other room. If you came for MagicSpatial, ignore this folder.

## What is here

| Path | What it is |
|---|---|
| `speaker-correction/` | A small plugin, `MagicSpatial.SpeakerCorrection.dll`, holding every correction below |
| `equalizer-apo/config.txt` | The Equalizer APO configuration that goes with it |

The corrections:

| Dial | Choices | What it does | Why |
|---|---|---|---|
| **FrontEQ** | Off / Low / Medium / High | Peak at 1750 Hz (Q 1.4, +4 dB) and a high shelf at 12 kHz (+3 dB) on the front left and right | The fronts stand behind the monitors and read 4 to 7 dB under the surrounds from 1.3 to 2.5 kHz, and fall away above 10 kHz |
| **CentreEQ** | Off / Low / Medium / High | Peak at 2250 Hz (Q 2.5, +4 dB) and a high shelf at 12.5 kHz (+4.5 dB) on the centre | The centre stands close behind the main monitor and reads 4 dB under the surrounds at 2 to 2.5 kHz and 5 to 7 dB under above 12 kHz |
| **BassEQ** | Off / On | Low shelf at 120 Hz (+5 dB), peak at 110 Hz (Q 2.5, +4 dB), cut at 152 Hz (Q 4, -5 dB), on everything, behind a -7 dB preamp | Taste for a fuller low end, a hollow at 105 to 120 Hz and a peak at 150 Hz |

Medium is the measured correction; Low is half of it in dB and High half as much again. The lifts give way wherever they would take a feed past 0.9, so they never raise the peak level. The -7 dB preamp stays in force with BassEQ off, so switching it does not jump the level.

Receiver settings that belong to the same voicing (Yamaha RX-V6A, 5.1.2, speakers Small): subwoofer distance 0.3 m, surround left +1.5 dB and surround right -1.0 dB against the calibration's own trims.

## How it works

The DLL has two faces.

1. **A VST plugin for Equalizer APO**, placed ahead of MagicSpatial. It applies the bass voicing to everything that passes and carries the three dials.
2. **A MagicSpatial speaker correction module.** The lifts have to act on single speaker feeds, and in the stereo upmix those exist only inside MagicSpatial: they leave it as spatial objects, which no later filter can reach, and a filter ahead of it would brighten the surrounds and heights too. MagicSpatial therefore looks for a DLL of this name in its own folder and passes its front left, front right and centre feeds through it (`src/core/SpeakerCorrectionApi.h`).

The dials set on the first face reach the second through the DLL's own memory, so **both faces must be the same loaded file**: keep the DLL in the folder MagicSpatial.dll is loaded from, and point Equalizer APO at that copy. If the DLL is present but not in Equalizer APO's chain, the lifts run at Medium and there is no bass voicing.

## Building

```
MSBuild personal\speaker-correction\OwnerSpeakerCorrection.vcxproj -p:Configuration=Release -p:Platform=x64
```

The output is `build\Release\MagicSpatial.SpeakerCorrection.dll`, beside `MagicSpatial.dll`. To build both into another folder, give each project the same `-p:OutDir=` and its own `-p:IntDir=`.

## Installing

See `equalizer-apo/config.txt`: one `VSTPlugin` line for this DLL, then MagicSpatial's. The preamp and filter lines that used to precede MagicSpatial are gone, since BassEQ is the same filters (checked sample for sample against Equalizer APO's output).

Each dial is a number in the config: FrontEQ and CentreEQ take `0`, `0.333333`, `0.666667` or `1` for Off to High, BassEQ takes `0` or `1`.

When it is running, `spatial.log` beside the DLLs shows `Speaker correction module loaded` from MagicSpatial and `owner speaker correction: FrontEQ=... CentreEQ=... BassEQ=...` from this plugin, the latter again on every change.

## Measuring with it

The bench in `tools/` runs MagicSpatial's own code and picks the module up the same way: copy the DLL into `build\TimingTest\` to bench with the lifts at Medium, and remove it to bench the plugin alone. The reference figures in `tools/README.md` are for the plugin alone.
