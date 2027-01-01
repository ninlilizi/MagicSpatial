# MagicSpatial

An [Equalizer APO](https://sourceforge.net/projects/equalizerapo/) plugin that turns stereo audio into Dolby Atmos spatial objects. Stereo is upmixed into a 12-object 7.1.4 bed rendered through `ISpatialAudioClient`; 5.1/7.1 sources are left on the endpoint's own channel bed, as they would be without the plugin.

Vocals go to the centre, the left/right pair stays up front, and the ambience is spread as a diffuse wash across the surrounds and heights. The upmix puts no more power into the room than plain stereo would, and bass is routed to the sub so small speakers never strain.

For the full description of how it works internally, see [DESIGN.md](DESIGN.md).

## Requirements

- Windows 10/11
- [Equalizer APO](https://sourceforge.net/projects/equalizerapo/) on your Atmos output device
- [Dolby Access](https://www.microsoft.com/store/productId/9N0866FS04W8) set to "Dolby Atmos for Home Theater"

## Installation

1. Build or download `MagicSpatial.dll`
2. Copy to e.g. `C:\Program Files\EqualizerAPO\VSTPlugins\`
3. In E-APO Configuration Editor, add a VST Plugin filter pointing to the DLL

Or in `config.txt`:
```
Channel: 1 2 3 4 5 6 7 8 9 10 11 12
VSTPlugin: Library "C:\Program Files\EqualizerAPO\VSTPlugins\MagicSpatial.dll"
```

## Parameters

| Parameter | Options | Default |
|---|---|---|
| **Mode** | Auto, Stereo, 5.1, 7.1, Passthrough | Auto |
| **Speakers** | 2.0 (Headphones), 5.1.2, 5.1.4, 7.1.2, 7.1.4 | 5.1.2 |
| **SurroundPos** | Side (90°), Rear (135°) - only for 5.1/5.1.2/5.1.4 | Rear |
| **Volume** | -12 to +12 dB master output trim | 0 dB |
| **LfeCut** | 40 / 65 / 80 / 100 / 120 Hz sub-bass crossover | 65 Hz |
| **SubLevel** | -12 / -9 / -6 / -3 / Match / +3 / +6 dB of sub weight vs bypass | Match |
| **BassMgmt** | Plugin, Receiver | Receiver |
| **Heights** | 0 / +3 / +6 / +9 / +12 dB on the upmix's height speakers | +6 dB |
| **Rears** | 0 / +1.5 / +3 / +4.5 / +6 dB on the upmix's surround speakers | 0 dB |
| **Clarity** | Off / Low / Medium / High presence lift on attacks, fronts and centre | Low |
| **RearLead** | Off / 1 / 2 / 3 ms by which the surrounds' ambience sounds first | Off |
| **Monitor** | All, Mute heights / rears / centre, Heights / Rears / Centre / Fronts only, Timing test, Height test | All |

- **Mode** selects the input path. Auto watches channel activity and picks for you.
- **Speakers** is only used by the channel-based fallback when spatial audio is unavailable.
- **SurroundPos** places the stereo upmix's side objects at 90° or 135° on 5.1-style layouts. A 5.1/7.1 source is not affected.
- **Volume** trims everything the plugin emits. Useful when shared-mode Atmos arrives quieter than stereo. Exclusive-mode and bitstream streams bypass all APOs and are untouched.
- **LfeCut** is the crossover between the speakers and the sub. Set it to your front speakers' low-frequency limit.
- **SubLevel** sets the sub's weight. Match gives the same bass you would hear from plain stereo; the steps run either side.
- **BassMgmt** says who owns the crossovers:
  - **Plugin** - your receiver's speakers are set to Large. The plugin does all the bass management.
  - **Receiver** - your receiver's speakers are set to Small. The receiver does the bass management and LfeCut has no effect. SubLevel steps above Match add an extra sub lift.
- **Heights** raises the height speakers in the stereo upmix. Up-firing speakers lose level on the way to the ceiling and back, so raise it until the ceiling is audible. The low-mid body they carry is not raised with the rest, since an up-firer cannot send it to the ceiling. A source's own height channels are untouched.
- **Rears** raises the surround speakers in the stereo upmix. Too much is heard as an echo of the fronts, so raise it a step at a time.
- **Clarity** adds definition to the fronts and centre of the stereo upmix by lifting the presence range (around 2.5 kHz) on the attack of each sound, by up to 2, 4 or 6 dB, and leaving sustained tone alone. It never raises the peak level: where a loud track has no room left, the lift gives way.
- **RearLead** changes the timing between the surround speakers and everything else in the stereo upmix. The surrounds' ambience normally leaves a millisecond or two after the fronts. RearLead holds everything else back by 1, 2 or 3 ms so that the surrounds' ambience above 450 Hz sounds first; below that the surrounds stay in step, which keeps the low end's weight, and drums and other centred sound inside the surrounds stay in step with the fronts. At 2 ms it was heard as a slight chorus quality with no echo. If it sounds phasey or like an echo on sharp sounds, step it down.
- **Monitor** is a listening aid for tracing a fault to the speakers that make it: it silences one group of the stereo upmix, or plays one group alone. Leave it on All. The last two choices are measuring signals for the tools in `tools/`, not listening aids.

## Building

Requires Visual Studio 2025 (v145 toolset). No external dependencies.

```
Open MagicSpatial.sln, select Release | x64, Build. Output: build\Release\MagicSpatial.dll
```

## Speaker correction

The plugin applies no equalisation for particular speakers. If yours need some on the fronts or the centre alone, it can be supplied as a separate module that the plugin loads from its own folder; see "Speaker correction module" in [DESIGN.md](DESIGN.md).

`personal/` is not part of the plugin. It holds the author's corrections for the author's own room and is of no use elsewhere.

## Measuring

`tools/` holds a bench that runs the plugin's own code on a WAV with no audio device, and microphone tests for echo, speaker timing and bass level. See [tools/README.md](tools/README.md).

## License

[MIT](LICENSE)
