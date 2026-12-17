# MagicSpatial design notes

This document describes how the plugin works internally. For what it is and how to use it, see [README.md](README.md).

## Signal flow (stereo input)

Stereo input first runs through a streaming STFT that extracts the phantom centre per frequency bin (Avendano-Jot style phase/amplitude mask), so vocals are peeled cleanly away from overlapping instruments instead of the whole low-mid band being dragged along. The same transform steers the side signal in about eighteen bands (see below). The delay-aligned L/R is then split into four frequency bands and analysed for stereo correlation and transients. The results feed 12 spatial objects:

| Object | Content | Position |
|---|---|---|
| Sub-bass | Mid below LfeCut (LR4) | LFE bed channel (direct to sub); dynamic object at front centre if the endpoint has no bed |
| Vocal | Per-bin spectral centre (temporally smoothed) | Front centre (steered) |
| Left / Right | Delayed L/R with the spectral centre peeled out | Front L/R (steered) |
| Side L/R | Decorrelated band ambient, transient-ducked (transients sensed above 200 Hz, so a kick does not pump the wash), plus low-mid body and transient snap | ±90° (or rear, per SurroundPos) |
| Back L/R | Presence-band ambient, plus low-mid body and transient snap | ±135° |
| Top-front / -back L/R | Side-signal band blends, plus low-mid body and transient snap at half weight | Static height bed channels (direct to the height speakers); brightness-steered dynamic objects if the endpoint has no height beds |

## Per-band steering

Every surround and height object is built from the side signal, L - R, and a plain difference cannot tell a reverb tail from a guitar panned half left: both land in it, so panned instruments are smeared around the room along with the ambience. The separator therefore weighs the side signal in about eighteen roughly third-octave bands from 200 Hz upward before the wash is built from it, in the manner of a frequency-domain surround decoder.

The question asked of each band is what its side signal is made of. A panned source puts the same waveform in the mid and the side, so whatever part of the side follows the mid is direct sound and whatever is left over is ambience; coherent antiphase content counts as ambience too, having no place in the front image. Centred content takes no part, being absent from the side signal to begin with. The statistics are kept per FFT bin over about 100 ms and only the verdicts are gathered into bands, because a voice and an instrument sharing a band would otherwise pass for ambience between them, while their individual harmonics seldom share a bin.

A band that is all direct sound is lowered by up to 6 dB against one that is all ambience, and the gains are then rescaled so that the side energy within each of the three upper splitter bands is what it was. Steering therefore decides which frequencies fill the room and never how loudly: the energy budget, the per-band balance and every wash gain see the same levels as before, and when a band's contents are all of one kind the side signal passes through untouched. Below 200 Hz nothing is steered.

## Surround and height decorrelation

Every surround and height pair is fed its blend in antiphase, and a symmetric pair doing that cancels at the seat wherever the head does not shadow the ears, which is everything below roughly 1.5 kHz. Each pair therefore runs its two copies through allpass chains held ~180° apart from below the pair's crossover upward, so the copies add at the seat through the mid range instead of nulling it. A small delay offset within each pair (four samples on the surrounds, six on the heights) lets the copies drift apart above about 2 kHz, so the treble arrives diffuse from behind and above, as a wash should, rather than as one coherent phantom that reads as the whole image lifting and brightening.

The height blend is gated by the same per-band correlation weight as the sides and backs; without it, on correlated music the height pair alone carried two thirds of the wash power.

## Low-mid body and transient snap

Because bass and low-mids are mono in nearly every mix, the side signal carries nothing below ~300 Hz. A separate feed of the mid signal below 350 Hz is decorrelated with short delays and low-break allpasses and added in phase to the surrounds and heights, so the envelopment has body rather than presence alone. It has no highpass of its own, so each speaker's own wash corner sets its bottom at full strength, and it joins after the bass redirect so none of its copies reach the sub.

Above 350 Hz the wash is side signal only, lightly diffused and transient-ducked so the surrounds do not echo every hit, which also keeps the room out of the beat. A second mid feed covers 350 Hz to 4 kHz and is keyed by the square of the transient envelope, so only the first few milliseconds of each hit pass, decorrelated in-band and added in phase with the fronts, giving the hit reinforcement from all around without the sustained content that reads as mud.

Side and back objects also receive a light feedback-diffusion tail for a sense of depth. They carry no pre-delay, since on a time-aligned rig any offset from the fronts is heard as the surrounds lagging.

## Bass management of the wash

The surround and height objects are bass-managed at fixed corners that track those speakers' own crossovers rather than the fronts' LfeCut (120 Hz for the surrounds, 100 Hz for the heights). Each is highpassed there and the summed remainder joins the LFE bed, so energy those smaller drivers could never voice arrives from the sub instead of being spent as excursion and returned as intermodulation harshness. Antiphase side content cancels in that sum, which is faithful - a symmetric pair cancels it at the seat at these wavelengths anyway - and the in-phase low-mid body is kept out of it, since the sub already carries the mid's bass.

## Energy budget

The whole upmix runs to an energy budget: the stereo bypass power is divided between the front pair (75%) and the surround/height wash (25%), with the wash measured each block and scaled to fit, so eight speakers put no more into the room than two would have.

That budget is split band by band as well as in total. A broadband quota is drawn from the whole spectrum, which in music is dominated by the bass, yet the wash spends it wherever the side signal lives, and in most mixes that is the presence band, since the low end is mono and lead vocals are centred while reverb and wide synths are not. Measured on real programme, a broadband quota alone put about +2.7 dB at 4 kHz into the room against a stereo bypass while the extremes sat near +1, which is heard as the image brightening; weighing each band against its own bypass energy instead brings that peak down to +0.7 dB. The correction is applied where the side bands are formed and renormalised to leave the total alone, so it changes the wash's colour rather than its level.

Because the wash is built from the side signal and so carries almost no bass, an unbudgeted upmix tilts the room bright and leaves the sub outgunned; the sub sits outside the budget and holds its level while everything around it is reined in.

## Multichannel input

5.1/7.1 input is promoted straight to positioned objects with no remixing, apart from bass management, which uses two corners: the front three hand over at LfeCut while the surrounds and heights hand over at the same 120 Hz and 100 Hz the stereo path's wash uses, since those are smaller drivers crossed higher. Each channel's remainder joins the source's own LFE on the bed, so a game's bass from any direction reaches the sub. SubLevel scales that redirected bass but never the source's LFE channel, whose level a film's mixer set deliberately. If spatial output is unavailable, a channel-based upmix is used instead.

## Crossover and sub level

LfeCut sets the crossover between the speakers and the LFE bed: the fronts (stereo) or every channel (5.1/7.1) are highpassed here and the complementary lowpass goes to the sub, so every frequency is reproduced exactly once and the acoustic sum is flat. SubLevel then sets the sub's weight, and its readings are honest: bass is mono in nearly every mix, so bypassed, both fronts radiate it coherently and the seat hears their sum. Match reproduces exactly that, and the steps run either side.

The bed is fed at unity. The +10 dB an LFE channel receives in Dolby Digital, DTS and their kin is applied by the decoder, and an ISpatialAudioClient bed takes linear PCM with no decode step, so what the plugin writes is what the sub plays.

## Bass management ownership (BassMgmt)

An AV receiver that renders the Atmos stream applies its own speaker-size bass management to the feeds it renders, after the plugin has already crossed the objects over. The plugin's LR4 stacked on the receiver's own highpass (a second-order Butterworth on a Small speaker, the THX recipe of 12 dB/oct up and 24 dB/oct down to the sub) leaves that speaker 9 dB down at the corner instead of 6, and the receiver's redirect finds little left for the sub, so the sum has a hole of a few dB around every corner.

- **Plugin**: the receiver's speakers are all Large. The plugin does the whole job and the corners above apply.
- **Receiver**: the speakers are Small with the receiver's own crossovers. Every object leaves full range, nothing is redirected and the bed carries only a multichannel source's own LFE. LfeCut and the SubLevel steps below Match are then inert, but the steps above Match still work, as a lift: the bed carries the mid's bass below LfeCut scaled by the step's surplus over unity, so +3 dB adds to whatever the receiver redirects rather than replacing it, and no corner is crossed twice. Set LfeCut to the receiver's own front corner so the lift lands under it.

The low-mid body feed is the one exception in Receiver mode. It is a copy of the mid on six speakers, and the receiver would redirect all six copies' bass onto the sub on top of the fronts' own, so that feed alone still takes its object's corner inside the plugin, with a single second-order stage that completes the receiver's own into one LR4 rather than a second one stacked on it.

## Other notes

- **Volume** applies a master gain to everything the plugin emits (spatial objects and channel fallback alike). It only affects audio that flows through the Windows shared-mode mixer; exclusive-mode and bitstream-passthrough streams bypass all APOs.
- **Mode** controls input detection. Auto analyses channel activity and selects the appropriate path.
- **Speakers** is used only by the channel-based fallback when spatial audio is unavailable.

## Source layout

```
src/
  vst/           VstDefs.h, MagicSpatialVst.*, VstEntry.cpp
  audio/         SpatialObjectWriter.*  (ISpatialAudioClient render thread,
                 started only in the audio-engine instance)
  processing/    SpectralSeparator, MultibandSplitter, TransientDetector,
                 StereoCorrelationAnalyzer, Decorrelator, FeedbackDiffuser,
                 Biquad, EnhancedStereoUpmixer, Surround51/71Upmixer,
                 UpmixEngine, ChannelLayout
  core/          Types.h, Log.h
```

## Latency

~21 ms algorithmic (1024-sample STFT at 48 kHz, 50% overlap). The spectral vocal extractor is the only lookahead stage; everything downstream uses zero-latency IIR filters. The spatial render thread adds ~10 ms asynchronously without blocking the audio pipeline.
