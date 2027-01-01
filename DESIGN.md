# MagicSpatial design notes

This document describes how the plugin works internally. For what it is and how to use it, see [README.md](README.md).

## Signal flow (stereo input)

Stereo input first runs through a streaming STFT that extracts the phantom centre per frequency bin (Avendano-Jot style phase/amplitude mask), so vocals are peeled cleanly away from overlapping instruments instead of the whole low-mid band being dragged along. The same transform extracts an ambience signal, the side signal with panned direct sound turned down, from which the surround and height wash is built (see below). The delay-aligned L/R is then split into four frequency bands and analysed for stereo correlation and transients. The results feed 12 spatial objects:

| Object | Content | Position |
|---|---|---|
| Sub-bass | Mid below LfeCut (LR4) | LFE bed channel (direct to sub); dynamic object at front centre if the endpoint has no bed |
| Vocal | Per-bin spectral centre (temporally smoothed) | Front centre (steered) |
| Left / Right | Delayed L/R with the spectral centre peeled out | Front L/R (steered) |
| Side L/R | Decorrelated band ambience of its own side, transient-ducked (transients sensed above 200 Hz, so a kick does not pump the wash), plus low-mid body and transient snap | ±90° (or rear, per SurroundPos) |
| Back L/R | Presence-band ambience of its own side, plus low-mid body and transient snap | ±135° |
| Top-front / -back L/R | Ambience band blends of its own side, plus low-mid body and transient snap at half weight | Static height bed channels (direct to the height speakers); brightness-steered dynamic objects if the endpoint has no height beds |

## Ambience extraction

The plain surround feed of a stereo upmix is the side signal, L - R, sent to the left speakers and its inverse to the right. It keeps the phantom centre out perfectly, but it cannot tell a reverb tail from a guitar panned half left, so panned instruments are smeared around the room with the ambience, and it makes the two sides of the room one signal. From 200 Hz upward the separator replaces it with an ambience pair, worked out per FFT bin on statistics smoothed over about 100 ms, in the manner of a frequency-domain surround decoder.

Each bin is taken as mid and side. A panned source puts the same waveform in both, so the share of the side's energy that follows the mid is direct sound, and the bin's side signal is turned down until that part is 8 dB lower; coherent antiphase content is left alone, having no place in the front image. The direct part is turned down rather than subtracted, because the only reference to subtract is the mid, and the mid carries the centre: subtraction put the voice into the surrounds wherever an instrument shared its bin. Turned down, the side signal stays free of the centre as it always was.

The left ambience is that kept side signal and the right is its inverse. No mid is let into the pair: the mid holds the centre along with everything else L and R share, and nothing can part them. The difference of the two fronts is neither front's signal and does not image as a copy of either.

The kept side signal is then leaned toward the side its sound sits on. Sent at equal level to both sides, a part panned left plays as loudly behind on the right as on the left, and the surrounds and heights never follow the stage: measured on two tracks between 400 Hz and 4 kHz, their left-right balance moved 0.2 to 0.3 dB while the fronts' moved 2 to 3 dB. The sign of the side's correlation with the mid says which side a bin's sound is on and its strength how far, and up to 80% of the bin's kept side energy moves from one side to the other accordingly. The two sides together carry the same energy as before and each still plays only side signal, so the centre stays out, and a weak correlation leans nothing, so reverberation stays level on both sides. With it the surrounds' balance moves 1.3 to 2.6 dB on the same tracks and follows the fronts. Admitting the mid by a gain that opened only where a bin was all ambience was built for the same purpose and removed: measured, it did almost nothing in a full mix, since nearly every bin holds some centre.

Ambience therefore plays at the level the plain feed gave it whatever else is sounding, and what the wash loses against the plain feed is the panned direct sound and nothing more; the energy budget below then makes up what it has room to. A dry mix of hard-panned instruments consequently drives the surrounds less than it used to, which is the price of keeping instruments in front.

How well a panned instrument is told from ambience depends on its having bins to itself. Alone, or above the range where a voice's harmonics crowd every bin, it comes down by the full 8 dB; sharing its bins with a centred voice it comes down by a few. Each bin's statistics are pooled with its two neighbours', without which a steady tone's skirts were judged apart from its main lobe and left a buzz at the frame rate.

## Rear lead

When two speakers play related sound a few milliseconds apart, the ear places all of it at the one that sounds first and takes the other as added level only (the precedence effect), even when the later one is several dB louder. The surrounds' ambience meets every condition for being the later one. It is carved from the left and right channels, so it is always part of what the fronts play; a panned part sits about 5 dB under its front level there; and it leaves the plugin after the fronts, because the allpass chains that decorrelate each surround pair have group delay. Measured through the bench on a rock mix, the surrounds trailed the front on their own side by 2.3 to 2.9 ms at 250-500 Hz, 1.1 to 1.5 ms at 500 Hz-1 kHz, 0.7 ms at 1-2 kHz and 0.5 to 0.6 ms at 2-4 kHz. That is why raising the Rears level makes the surrounds louder without making them heard as sound from behind.

RearLead delays everything else instead: the fronts, centre, sub and heights by 1, 2 or 3 ms, and inside the surround objects the body and snap feeds too. Those two feeds are copies of the mid, and left ahead they would draw the drums backwards with the ambience; delayed, they keep the timing against the fronts they were voiced at (measured unchanged at every setting). The heights move with the fronts so that their timing against the fronts, which the height attack duck is built around, stays as it was. Each millisecond moves the surrounds' ambience one millisecond earlier against the fronts. The plugin's latency grows by the same amount.

Only the ambience above 450 Hz runs ahead. Below that the surrounds and the fronts add as waves, in the room and, where the receiver manages the bass, electrically in the sub, and moving one against the other by 2 ms turns the sum around: with the whole band leading, the sum of all feeds lost 2 to 5 dB from 125 to 200 Hz and gained 4 to 6 dB at 250 Hz on two rock mixes. The surrounds' blend is therefore split at 450 Hz (LR4) ahead of its chain and the lower part is delayed with everything else. With the split, 125 to 200 Hz stays within 2 dB of its level with no lead; the split's own phase turn raises the sum at 250 to 315 Hz by 3 to 5 dB, where the unled sum has a dip. The lead above 500 Hz is what it was: about 0.5 ms at 500 Hz-1 kHz and 1.2 to 1.5 ms above at the 2 ms setting, a millisecond more at 3 ms.

Whether this moves where the surrounds' sound is heard is not something the bench can show, and listening has not confirmed it. On the reference rig the settings were first judged inaudible, and then, compared directly with all speakers playing, 2 ms was preferred to Off and to 1 ms as adding a slight chorus quality without any echo; the surrounds were still not heard as sound from behind. A separate test showed why the feed's content and timing count for so little there: with the surrounds playing alone a change of feed was obvious, and with the fronts playing it could not be heard, so the fronts mask the surrounds in normal listening. Longer leads come closer to being heard as a smear on sharp sounds.

## Surround and height decorrelation

Wherever a centred source rules the mix, and everywhere below 200 Hz, each surround and height pair is fed its blend in antiphase, and a symmetric pair doing that cancels at the seat wherever the head does not shadow the ears, which is everything below roughly 1.5 kHz. Each pair therefore runs its two copies through allpass chains held ~180° apart from below the pair's crossover upward, so the copies add at the seat through the mid range instead of nulling it. A small delay offset within each pair (four samples on the surrounds, six on the heights) lets the copies drift apart above about 2 kHz, so the treble arrives diffuse from behind and above, as a wash should, rather than as one coherent phantom that reads as the whole image lifting and brightening.

The height blend is gated by the same per-band correlation weight as the sides and backs; without it, on correlated music the height pair alone carried two thirds of the wash power.

## Height attack duck

An up-firing height pair does not deliver its sound once. Measured at the seat with a sweep panned to one side, its boxes are heard directly about 4 ms before the fronts, because the receiver sends them early so that their ceiling bounce lands on time, and the room returns the same sound again 17 to 19 ms after the fronts. With the heights at a level where the ceiling is audible, those two arrivals sat 7 dB and 3 dB under the fronts; with the heights muted both vanished. On a sustained sound neither is noticed. On an attack the early one makes the fronts sound like the repeat and the late one is a plain echo.

So the heights are not given attacks. Their blend is turned down by 12 dB from just before each transient until about 30 ms after it, and runs 2 ms behind the transient detector so the duck is already down when the attack arrives. What the ceiling carries is the sustained ambience, which has no edge to echo.

The duck reaches its full depth only on a strong transient. Set twice as sensitive, it stayed down most of the time on busy music and took about 6 dB off the heights' average level; at the present setting attacks are suppressed equally and about 3 dB of that returns.

The heights' blend gives the band below 200 Hz a third of the weight of the bands above it. An up-firing driver cannot beam those frequencies to the ceiling, and at equal weight a track with wide bass put 3 dB too much power into the room at 160 Hz and overdrove the height objects.

## Low-mid body and transient snap

Because bass and low-mids are mono in nearly every mix, the side signal carries nothing below ~300 Hz. A separate feed of the mid signal below 350 Hz is decorrelated with short delays and low-break allpasses and added in phase to the surrounds and heights, so the envelopment has body rather than presence alone. It has no highpass of its own, so each speaker's own wash corner sets its bottom at full strength, and it joins after the bass redirect so none of its copies reach the sub.

Above 350 Hz the wash is side signal only, lightly diffused and transient-ducked so the surrounds do not echo every hit, which also keeps the room out of the beat. A second mid feed covers 350 Hz to 4 kHz and is keyed by the square of the transient envelope, so only the first few milliseconds of each hit pass, decorrelated in-band and added in phase with the fronts, giving the hit reinforcement from all around without the sustained content that reads as mud.

Side and back objects also receive a light feedback-diffusion tail for a sense of depth. They carry no pre-delay, since on a time-aligned rig any offset from the fronts is heard as the surrounds lagging.

## Height peak guard

A loud master's fronts have been limited flat by the mastering; the wash made from them has not, so its peaks stand much further above its level (a crest factor of 17 dB against the fronts' 9 on one such track). There the height feeds reached 1.65 and the output stage's soft knee, which starts at 0.9, was rounding them off about twice a second, with an error 40 dB under the heights' own level. The finished height pair is therefore delayed by 1 ms and turned down for the moment of each such peak, the gain already down when the peak arrives and back within 50 ms, the same on both sides so the pair's balance does not move. On that track it costs the heights 0.3 dB of level and leaves nothing for the knee to round; on a track that never reached the knee it does nothing. The 1 ms also takes a little more off the head start an up-firing pair has on the fronts.

The surround speakers are not guarded. Each of their objects alone stays under the knee but for a few samples in a track; a speaker fed by both the side and the back object receives their sum, which is formed downstream of the plugin.

## Clarity

A dense mix played through an upmix can lose the edge of its notes and the consonants of its voices among everything else that is sounding. Clarity is a peaking lift around 2.5 kHz (Q 0.7) on the fronts and the centre, applied only on attacks: its gain follows the square of the transient reading, held and released over 15 ms, and reaches the chosen 2, 4 or 6 dB at the peak of a full transient. Averaged over whole tracks the 2 dB choice raises the fronts 0.3 to 0.6 dB at 2.5 kHz and nothing an octave and a half away. The surrounds and heights are left out, because an attack made brighter there is an attack made easier to hear as an echo.

The lift lands on the samples that are already the loudest. On a loudly mastered track the 4 dB choice took the fronts' peaks from 1.0 to 1.5, well into the output stage's soft knee. The added band is therefore held back, sample by sample, by whatever keeps the sum under 0.9, and let back in over 5 ms. Only the added part is turned down, so the fronts' peak level with Clarity on is what it is with Clarity off, and on a track with no headroom the lift is smaller.

## Speaker correction module

A correction for one speaker, say a presence lift for fronts that stand behind a screen, has to act on that speaker's feed alone. In the stereo upmix those feeds exist only inside the plugin: they leave as spatial objects, which no later filter in Equalizer APO's chain can reach, and a filter ahead of the plugin would colour every speaker the upmix derives from the source. The plugin knows nothing about any room and carries no such correction itself. Instead, if a DLL named `MagicSpatial.SpeakerCorrection.dll` sits in the plugin's own folder and exports the interface in `src/core/SpeakerCorrectionApi.h`, every speaker feed but the subwoofer's is passed through it on its way out: in the stereo upmix (before Clarity on the fronts and centre, last of all on the surrounds and heights) and on a multichannel source's own channels, since a correction belongs to the speakers and not to the upmix. With no such DLL the feeds are untouched. The module is loaded once, when the plugin is created, and is given one state per plugin instance. The output stage rounds off anything above 0.9, so whatever a module adds should give way where the sum would pass that.

## Bass management of the wash

The surround and height objects are bass-managed at fixed corners that track those speakers' own crossovers rather than the fronts' LfeCut (160 Hz for the surrounds, 120 Hz for the heights). Each is highpassed there and the summed remainder joins the LFE bed, so energy those smaller drivers could never voice arrives from the sub instead of being spent as excursion and returned as intermodulation harshness. Antiphase side content cancels in that sum, which is faithful - a symmetric pair cancels it at the seat at these wavelengths anyway - and the in-phase low-mid body is kept out of it, since the sub already carries the mid's bass.

## Energy budget

The whole upmix runs to an energy budget: the stereo bypass power is divided between the front pair (75%) and the surround/height wash (25%), with the wash measured each block and scaled to fit, so eight speakers put no more into the room than two would have.

That budget is split band by band as well as in total. A broadband quota is drawn from the whole spectrum, which in music is dominated by the bass, yet the wash spends it wherever the side signal lives, and in most mixes that is the presence band, since the low end is mono and lead vocals are centred while reverb and wide synths are not. Measured on real programme, a broadband quota alone put about +2.7 dB at 4 kHz into the room against a stereo bypass while the extremes sat near +1, which is heard as the image brightening; weighing each band against its own bypass energy instead brings that peak down to +0.7 dB. The correction is applied where the side bands are formed and renormalised to leave the total alone, so it changes the wash's colour rather than its level.

Because the wash is built from the side signal and so carries almost no bass, an unbudgeted upmix tilts the room bright and leaves the sub outgunned; the sub sits outside the budget and holds its level while everything around it is reined in.

The Heights and Rears levels also sit outside it. The budget shares power out as though every speaker delivered it to the seat equally, and an up-firing pair, which reaches the seat by way of the ceiling, does not; how much the bounce costs is for the listener to judge, so the height objects take a level of 0 to +12 dB after the budget has done its sums. The surround objects take 0 to +6 dB in the same place, at 0 by default, since a louder rear wash is readily heard as an echo of the fronts.

## Multichannel input

5.1/7.1 input is not turned into objects. Each channel leaves on the plugin's output of the same index, so the renderer receives the channel bed Windows would have given it with the plugin absent and folds it onto the speakers by its own rules; a bed channel is a speaker feed and is never panned, where an object placed at a speaker's position depends on the renderer's panner to arrive at that speaker alone. The spatial objects are silent meanwhile. With BassMgmt at Receiver the outputs are the inputs sample for sample. With BassMgmt at Plugin the one thing added is bass management, which uses two corners: the front three hand over at LfeCut while the surrounds and heights hand over at the same 160 Hz and 120 Hz the stereo path's wash uses, since those are smaller drivers crossed higher. Each channel's remainder joins the source's own LFE channel, so a game's bass from any direction reaches the sub. SubLevel scales that redirected bass but never the source's LFE channel, whose level a film's mixer set deliberately. If spatial output is unavailable, a channel-based upmix that also synthesises the missing speakers is used instead.

## Crossover and sub level

LfeCut sets the crossover between the speakers and the LFE bed: the fronts (stereo) or every channel (5.1/7.1) are highpassed here and the complementary lowpass goes to the sub, so every frequency is reproduced exactly once and the acoustic sum is flat. SubLevel then sets the sub's weight, and its readings are honest: bass is mono in nearly every mix, so bypassed, both fronts radiate it coherently and the seat hears their sum. Match reproduces exactly that, and the steps run either side.

Redirected bass joins the bed 10 dB down, because the receiver plays the bed 10 dB up, as it does the LFE channel of any Dolby stream. This was measured with steady tones on a receiver whose speakers are Small: a 50 Hz tone sent on the bed at unity came out of the sub 12 dB louder than the same tone left in the fronts for the receiver's own crossover to redirect, where 1 dB was expected had there been no lift. A multichannel source's own LFE channel passes to the bed untouched, since it was mixed for that lift.

## Bass management ownership (BassMgmt)

An AV receiver that renders the Atmos stream applies its own speaker-size bass management to the feeds it renders, after the plugin has already crossed the objects over. The plugin's LR4 stacked on the receiver's own highpass (a second-order Butterworth on a Small speaker, the THX recipe of 12 dB/oct up and 24 dB/oct down to the sub) leaves that speaker 9 dB down at the corner instead of 6, and the receiver's redirect finds little left for the sub, so the sum has a hole of a few dB around every corner.

- **Plugin**: the receiver's speakers are all Large. The plugin does the whole job and the corners above apply.
- **Receiver**: the speakers are Small with the receiver's own crossovers. Every object leaves full range, nothing is redirected and the bed carries only a multichannel source's own LFE. LfeCut and the SubLevel steps below Match are then inert, but the steps above Match still work, as a lift: the bed carries the mid's bass below LfeCut scaled by the step's surplus over unity, so +3 dB adds to whatever the receiver redirects rather than replacing it, and no corner is crossed twice. Set LfeCut to the receiver's own front corner so the lift lands under it.

The low-mid body feed is the one exception in Receiver mode. It is a copy of the mid on six speakers, and the receiver would redirect all six copies' bass onto the sub on top of the fronts' own, so that feed alone still takes its object's corner inside the plugin, with a single second-order stage that completes the receiver's own into one LR4 rather than a second one stacked on it. That holds when the receiver crosses its surrounds at 160 Hz and its heights at 120 Hz, the corners the plugin uses.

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
