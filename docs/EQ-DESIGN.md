# A built-in EQ for headphone and room correction

Date: 2026-10-27. This is research and a design, not an implementation. It covers what the EQ has to do, which phase
modes it should have, how to make it cheap inside Zero Hijack, and the order to build it in. Pro-Q 4 and EQuilibrium
are the references. I read Pro-Q 4's built-in help text and EQuilibrium's manual (both are installed here), and I worked
the numbers for the Sennheiser HD650 preset from oratory1990.

## What the HD650 correction needs

From `Sennheiser HD650.pdf` (oratory1990, v2.9, 09.09.23):

| Band | Type | Frequency | Gain | Q |
|------|------|-----------|------|---|
| 1 | Peak | 20 Hz | +4.0 dB | 1.1 |
| 2 | Peak | 97 Hz | -2.5 dB | 0.7 |
| 3 | Low shelf | 105 Hz | +5.5 dB | 0.71 |
| 4 | Peak | 215 Hz | -1.7 dB | 1.1 |
| 5 | Peak | 1300 Hz | -1.5 dB | 1.5 |
| 6 | High shelf | 2000 Hz | +3.5 dB | 0.71 |
| 7 | Peak | 2700 Hz | -1.4 dB | 3.0 |
| 8 | Peak | 3300 Hz | -3.7 dB | 2.7 |
| 9 | Peak | 5350 Hz | -3.4 dB | 3.0 |
| 10 | High shelf | 11000 Hz | -2.5 dB | 0.71 |

Preamp: -9.3 dB. The PDF suggests adjusting bands 3, 4, 5, 6 and 10 to taste.

What follows from it:

- **Three filter types:** peak (bell), low shelf and high shelf, with Q on the shelves too. oratory1990, AutoEQ and
  Equalizer APO all use the RBJ "Audio EQ Cookbook" definitions, where shelf Q 0.71 is the cookbook's Q. Pro-Q and
  EQuilibrium define shelf Q differently. Your EQuilibrium preset skill notes up to ~0.8 dB of difference on the shelves.
  A built-in EQ can match the cookbook exactly, and that is an advantage over both references for this use.
- **At least 10 bands.** Make it 24: room correction from REW often produces 15 to 20.
- **Frequencies down to 20 Hz** with good precision. At 48 kHz the 20 Hz band's poles sit at radius 0.99906, so the
  coefficients and state must be double precision.
- **A preamp, with an automatic value.** I computed the total curve of these 10 cookbook filters. It peaks at
  **+9.27 dB at 20 Hz** at 44.1, 48 and 96 kHz. The PDF's -9.3 dB preamp is exactly minus the curve's peak. Auto
  preamp = -max(curve between 20 Hz and 20 kHz) reproduces oratory's number, and it keeps working as the user adjusts the
  "to taste" bands.
- **Gains you can type.** People copy these numbers from a PDF. A table (type, Hz, dB, Q, BW) next to the graph matters
  as much as draggable nodes.
- **Import.** oratory, AutoEQ and REW all export the Equalizer APO text format:
  `Preamp: -9.3 dB` and `Filter 1: ON PK Fc 20 Hz Gain 4.0 dB Q 1.10` (also `LSC`, `HSC`, `LP`, `HP`, `NO`, `BP`,
  `AP`). Pasting that text into the EQ is the feature headphone users will use most.

### What I would add for room correction and everyday use

- Low cut and high cut at 6 to 48 dB/oct (subsonic protection, speaker limits), notch, band pass, and Pro-Q's tilt shelf.
- A channel per band: stereo, left, right, mid, side. Per-ear headphone measurements and per-speaker room curves differ
  between channels.
- Per-band bypass and solo, A/B, and an output clip indicator.
- Later: dynamic bands (Pro-Q's dynamic EQ), EQ match against a measurement, and convolution with a measured impulse
  response (`.wav`), which is how serious room correction is delivered.

## Phase modes

All three modes should start from the same target: the response of the analog prototypes, which is what the cookbook
formulas approximate. The bilinear transform behind the cookbook compresses the response near Nyquist ("cramping"). For
this preset I measured the gap between the cookbook filters and their analog prototypes: **0.38 dB at 44.1 kHz, 0.32 dB
at 48 kHz, 0.08 dB at 96 kHz.** It is small but audible on the 11 kHz shelf and the Q 3 peaks. Pro-Q 4's help text
says its Zero Latency mode "matches the magnitude response of analog EQing as close as possible". EQuilibrium's IIR
mode makes the same point with its Digital+ compensation.

I'd also offer a "Definition: Cookbook" switch that runs the exact Equalizer APO math, for people who want
bit-for-bit what the preset author heard. Analog matching should stay the default.

### Zero latency

- **How:** one second-order IIR section per band, designed to match the analog magnitude up to Nyquist. Martin
  Vicanek's "Matched Second Order Digital Filters" (2016) covers peak, shelf, low-pass, high-pass and band-pass with
  closed-form coefficients. Orfanidis' "prescribed Nyquist gain" design (JAES 1997) is the classic alternative for
  peaks.
- **Quality:** the magnitude matches the analog EQ. The phase is minimum phase, like an analog EQ, and drifts from
  analog only close to Nyquist.
- **Latency:** 0.
- **CPU:** the lowest. 10 bands × 2 channels is about 9 MFLOP/s at 48 kHz in double precision, a rounding error on any
  M-series core.

Note that headphone deviations from target are mostly minimum phase (resonances of the driver, the pads and the ear
canal). A minimum-phase EQ corrects the phase of those resonances along with their level. A linear-phase EQ corrects
only the level and adds pre-ringing. **For headphones, zero latency or natural phase is the right default, not linear
phase.**

### Natural phase

Pro-Q 4 describes its version as matching analog magnitude and phase "without introducing noticeable pre-ring or long
latency". FabFilter has not published how. Here is one way to get the same property, and it is my design, not theirs:

- **How:** the zero-latency IIR cascade, followed by a short linear-phase FIR that corrects the remaining error up to
  Nyquist. The FIR's target is `H_analog(f) / H_iir(f)` delayed by half its length. That ratio is almost exactly 1
  except in the top octave, so 64 to 128 taps should be enough. Check it with the error plot, see "Validation".
- **Quality:** analog magnitude and analog phase across the band. Pre-ringing is limited to the short FIR, which only
  works on the top octave.
- **Latency:** half the FIR, 32 to 64 samples (0.7 to 1.3 ms at 48 kHz). Report it with `setLatencySamples`.
- **CPU:** the IIR plus a 64 to 128-tap FIR per channel, done directly with `vDSP_conv` or a small FFT. Still well under
  1 % of a core.

### Linear phase

- **How:** the target magnitude (the analog curve of all bands, plus the preamp) with zero phase, turned into a
  symmetric FIR by frequency sampling, with a Kaiser window. That is EQuilibrium's default window, and its manual
  explains the trade between window shape and pre-ringing. Run it with uniformly partitioned FFT convolution
  (`vDSP_fft_zrip`, partitions of 512 independent of the device buffer). Wefers' thesis (2015) covers the algorithms,
  and Gardner (JAES 1995) covers the non-uniform variant if partitions ever need to shrink.
- **Resolution** (Pro-Q 4 offers Low to Maximum). Keep the impulse a fixed length in time, so the taps scale with
  sample rate:

  | Resolution | Taps at 48 kHz | Latency |
  |------------|----------------|---------|
  | Low | 4,096 | 43 ms |
  | Medium | 8,192 | 85 ms |
  | High | 16,384 | 171 ms |
  | Maximum | 32,768 | 341 ms |

  Add one partition (10.7 ms) for the buffering. The 20 Hz band of this preset rings for 140 ms at 48 kHz (until it is
  120 dB down, computed). My estimate is that High is the lowest setting that reproduces that band faithfully. The
  editor should show the error between the FIR and the target and suggest a resolution, not make the user guess.
- **Quality:** exact magnitude, no phase shift, and symmetric pre-ringing before transients. That is worst for narrow
  low-frequency boosts.
- **CPU:** at High, 32 partitions × 513 bins of complex multiply-add per channel per block, plus two FFTs. That is tens
  of MFLOP/s, still under 1 % of a core on Apple Silicon by my estimate. Redesigning the FIR (one large FFT) happens on
  a worker thread when a parameter changes. The old and new filters crossfade over one block.

**A prerequisite before shipping linear phase.** The driver tells macOS its latency is 0
(`ZeroHijackDriver.cpp:443` for `kAudioDevicePropertyLatency`, `:525` for the stream). Video players compensate for
output latency only when the device declares it. Today, even Bluetooth's 150+ ms goes uncompensated through Zero
Hijack. With 171 ms of EQ on top, lip-sync would be visibly wrong. The driver should declare the chain's latency plus
the real output's latency, through the same configuration change it already uses for the safety offset. That fix pays
off without the EQ too.

### What the user sees for each mode

Put one line under the mode switch, translated in `en.inc` and `es.inc`:

- **Zero latency.** No delay. Shapes the sound like an analog EQ, phase included. Best for games, calls and video.
  Lowest CPU.
- **Natural phase.** About 1 ms of delay. Matches an analog EQ in level and phase up to the highest frequencies.
  Recommended for headphone correction.
- **Linear phase.** No phase shift, but 43 to 341 ms of delay depending on Resolution, and strong low boosts ring
  slightly before sharp sounds. Video and calls fall out of sync. For music listening and room correction.

The header's latency figure and the menu-bar total already add up plug-in latency (`Slot::latency`), so the EQ's
latency shows up there with no extra work.

## Making it cheap inside Zero Hijack

- **Built-in format.** Register it next to Gain in `BuiltInFormat` (`Source/plugins/BuiltIn.cpp`). No AU or VST3
  wrapper, no dual-mono instance (stereo and per-channel bands are handled inside), and its state saves with the chain
  like any plug-in.
- **Pure math, separated and tested.** `Source/plugins/eq/EqMath.h` holds the analog responses, cookbook and matched
  coefficients, auto preamp and the Equalizer APO parser, with no JUCE audio. It is unit-tested in `Tests/Tests.cpp`
  like `Latency.h`. The processor, the convolver and the editor live beside it.
- **Double precision, two channels per instruction.** Keep L and R in one NEON `float64x2_t` and run the cascade in
  transposed direct form II. Bands set to 0 dB are skipped. When every band is flat and the preamp is 0, the slot
  reports itself as bypassed, so `runSlots` skips it.
- **Bands on different channels** (L only, R only, M/S) run in a second pass on the same register layout. M/S costs one
  sum and one difference per sample.
- **Parameter changes off the audio thread.** The message thread computes coefficients (and, in linear phase, has a
  worker compute the FIR), then publishes them with an atomic pointer swap into preallocated slots. The audio thread
  crossfades old and new over 10 to 20 ms, which avoids zipper noise without per-sample recomputation. Nothing
  allocates on the audio thread. Linear-phase buffers are sized for Maximum at `prepareToPlay`.
- **Mode changes** call `setLatencySamples`, and the engine's 1 Hz latency poll picks the change up. Changing mode is
  rare, so a short fade-out and fade-in is fine.
- **The editor.** In Pro-Q-style UIs, the spectrum analyzer costs more than the EQ itself. Make it off by default, run
  it only while the editor is visible, feed it from a lock-free ring the audio thread writes only while someone is
  watching, and do the FFT on the message thread at 30 Hz. Cache the curve as a `juce::Path` and recompute it only when
  a parameter changes. Start and stop timers in `visibilityChanged()` (finding #2 of the performance audit).

## Validation

- **Unit tests:** cookbook coefficients against known values; auto preamp on the HD650 bands returns -9.27 dB; the
  matched designs stay within a stated tolerance of the analog curve up to 20 kHz at 44.1, 48 and 96 kHz; the APO
  parser round-trips oratory's text.
- **Against the references:** render a log sweep through the built-in EQ, EQuilibrium (IIR and FIR) and Pro-Q 4 (all
  three modes) with the HD650 settings. Your skill already does this with `pedalboard` and the installed VST3s. Then
  compare the magnitude, the phase and the latency each one reports.
- **In the app:** `maxCallbackNs` from `Health` with the EQ in each mode, at 32 and 512 frames, and the CPU and
  wakeup figures from the performance audit before and after.

## Build order

1. `EqMath.h` with tests: cookbook and matched peak and shelf, auto preamp, APO import. Verify against the PDF.
2. The processor in zero-latency mode, 24 bands, stereo only, with a table editor and paste-from-clipboard. That alone
   applies the HD650 correction.
3. The graph editor (drag nodes, the curve, an optional analyzer).
4. Natural phase.
5. The driver's latency declaration, then linear phase with Resolution and the error display.
6. Per-band channels (L, R, M, S) and cut filters with slopes, for room correction.
7. Later: dynamic bands, EQ match, convolution with measured impulse responses.
