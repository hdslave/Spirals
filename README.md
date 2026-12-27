# hdslave Spirals

Spirals is an echo for the TORAIZ SP-16 with a frequency shifter in its feedback. Each repeat is shifted once more than the
one before it, so repeats climb, sink, swirl, turn to metal or wash out into a cloud. With short times and small shifts it
is a chorus, a phaser that never stops rising, a flanger or a ring modulator. It has 19 parameters, 25 presets and a touch
panel.

[**Download Spirals 0.1.0 for SP-16**](https://github.com/hdslave/hdslave-Spirals/releases/download/v0.1.0/Spirals-0.1.0-SP-16.zip) · [Install](#install) · [Checksums](https://github.com/hdslave/hdslave-Spirals/releases/download/v0.1.0/SHA256SUMS.txt)

Tested on desktop and under ARM emulation. Physical SP-16 testing is still pending. [What was tested](#what-was-tested)

![The Play tab: repeats that climb](docs/panel/play.png)

## First steps

1. Put Spirals in a track's effect slot and play a loop.
2. Drag on the large pad. Across is **DELAY**, the time between repeats. Up and down is **SHIFT**, how far each repeat is
   moved up or down.
3. On the smaller pad, up is **FEEDBACK**, how many repeats there are. Across is **SMEAR**, which blurs them into a
   reverb.
4. Turn the selector for fine steps of SHIFT. Push it to set SHIFT to nothing.

## What happens to the sound

```
input + feedback → DELAY → SMEAR → HIGH-PASS, LOW-PASS → FREQUENCY SHIFTER → CROSS → out by MIX, and back to the start
```

A frequency shifter adds the same number of hertz to everything. A pitch shifter multiplies instead, which keeps a chord a
chord. Here small shifts move and beat, and large ones make bells and metal.

## Controls

| Control | What it does |
| --- | --- |
| Range | What SHIFT counts in. **Fine**: up to 200 Hz each way. **Wide**: up to 20 kHz. **Beat**: one turn of the shifter in 8 bars to 1/64, in step with the song. **Note**: 24 semitones either side of the last key still held, or of C4 when no keys are held |
| Shift | How far each repeat is shifted, up or down |
| Anti Refl | Stops what is shifted below 0 Hz from coming back up as a mirror image |
| Phase | The phase of the shifter, −180 to 180 degrees. Heard with short times and small shifts |
| Sideband | **Up** shifts one way, **Down** the other way. In the middle both sound at once, which is ring modulation |
| Delay | 0.02 ms to 1 second, or 1/128 to 1/2 with Delay Sync |
| Delay Sync | Sets the time in notes of the song's tempo. On the panel it keeps the time you hear, to the nearest note |
| Feedback | 0 to 100 %. For sustained repeats, start with Plain Echo and turn Feedback up to 100 % |
| Cross | Swaps left and right in each repeat |
| High-Pass, Low-Pass | Open to 2 kHz, and 100 Hz to open. They are in the feedback, so later repeats get thinner and darker |
| Smear | Blurs each repeat. With high feedback it is a reverb |
| Mix | From the input alone to the repeats alone |
| LFO Shape | Sine, Saw, Square or Random |
| LFO Rate, LFO Sync | 0 to 100 Hz, or 8 bars to 1/64 |
| LFO Amount | −100 to 100 %. Below zero the wave is upside down |
| LFO Stereo | Turns the wave the other way on the right channel |
| LFO Target | Shift, Phase, Low-Pass or Delay |

**High feedback.** A fast LFO sweep on Delay can make each repeat louder. If the repeats build up, Spirals eases
back the feedback inside the loop. The knob and saved value stay where you set them.
[How feedback protection works](docs/design.md#the-frequency-shifter)

## The panel

- **Colours:** orange is up, blue is down, violet is both or neither. What is on stands on a
  violet key, what is off is only a word. Both can be tapped.
- **The large pad** is a sky over water. What is shifted up rises above the horizon, what is shifted down sinks below it.
  The smaller dots behind the handle are the repeats that follow: each later than the one before, and shifted once more.
- **The spiral** on the Play tab shows the repeats from the outside in. It winds the way they are shifted, and turns with
  the shifter. Smear draws each of them out. The first glows as loud as the echo is. Without a shift the spiral rests as
  rings. With Sideband between Up and Down there are two arms.
- **Shift tab:** the two sidebands as columns, and the phase as a hand. Drag across for Sideband and up for Phase.
- **Echo tab:** drag either end of the filter curve.
- **LFO tab:** pick a shape and a target. On the wave, drag across for the rate and up for the amount.
- **Six dials** show what the encoders do on the open tab. Drag sideways on one to turn it, or tap a switch.

| Shift | Echo | LFO |
| --- | --- | --- |
| ![Shift tab](docs/panel/shift.png) | ![Echo tab](docs/panel/echo.png) | ![LFO tab](docs/panel/lfo.png) |

## Install

Unzip [Spirals 0.1.0](https://github.com/hdslave/hdslave-Spirals/releases/download/v0.1.0/Spirals-0.1.0-SP-16.zip)
on your computer. Copy `Spirals.clap` and the `Spirals` folder into the `Plugins` folder at the root of the USB stick.
In DriftOS, tap **+ ADD** in the Device Rack, choose **PLUGIN** in SELECT FX, then select **Spirals**.

## Build and test

A desktop build with its tests:

```sh
cmake -S . -B build && cmake --build build
ctest --test-dir build --output-on-failure
```

The SP-16 build, in a container with the GCC 13.3 cross compiler for `arm-linux-gnueabi` and a glibc 2.13 sysroot. The
script also checks the file and runs both test programs on an emulated Cortex-A9:

```sh
docker run --rm -v "$PWD":/work -w /work sp16-toolchain:v2-gcc13 sh tools/unit-check.sh
```

The release ZIP, `build-unit/Spirals-<version>-SP-16.zip`:

```sh
docker run --rm -v "$PWD":/work -w /work sp16-toolchain:v2-gcc13 cmake --build build-unit --target sp16-zip
```

`spirals-plugin-test <plug-in> --render FOLDER` writes a WAV of every preset, and `--shots FOLDER` pictures of the panel.
`tools/cost.sh plugin` counts the instructions of each block, and `tools/sanitize.sh` runs the tests with the compiler's
sanitizers. [docs/design.md](docs/design.md) explains how the sound is made.

## What was tested

Tests cover macOS, 64-bit Linux and the ARM build under QEMU. They include 907 sound engine checks and exercise
all 25 presets, the four tabs at different sizes, saved projects, sleep and concurrent audio and screen updates.
The same 122 audio fingerprints must match on all three builds.

An earlier build also loaded, played, saved and reopened in the DriftOS desktop preview. The Linux checks include
the address, undefined behaviour and thread sanitizers. The ARM build passed 35 sp16plugins conformance checks.
The checker skipped one instrument-only test. GCC's ThreadSanitizer does not instrument the two atomic fences
used for screen redraws.

### Emulator measurements

The table compares the 0.1.0 download with the optimized source at `e80986a`. Counts are QEMU guest
instructions per 64-frame block at 44.1 kHz. The source changes are unreleased.

`tools/cost.sh --from-start plugin` includes all 2,100 blocks of each preset, starting with the first
sound. `tools/cost.sh plugin` measures the final 1,000 blocks. Both report the first block measured,
the largest block and the highest sum of two consecutive measured blocks.

| Scene | Peak from start, 0.1.0 | Peak from start, source | Settled average, source | Settled peak, source |
| --- | ---: | ---: | ---: | ---: |
| Asleep | 773 | 629 | 629 | 629 |
| Plain Echo | 13,282 | 7,658 | 4,523 | 4,523 |
| Steel Plate | 26,317 | 15,205 | 11,311 | 11,598 |
| Soft Tape | 27,154 | 18,581 | 14,825 | 14,897 |
| Slow Ensemble | 35,127 | 20,841 | 17,353 | 17,425 |
| Turning Phase | 39,728 | 27,680 | 23,782 | 24,125 |

All 25 presets had lower peaks and lower worst consecutive pairs. Turning Phase had the highest peak.
Its worst pair fell from 69,487 to 51,379 instructions over the full run. After settling, nine presets
used 2 to 6 more instructions per block on average. The preset audio and saved states matched 0.1.0
byte for byte.

A separate run played each preset for 2,500 blocks, reset the plug-in, then measured another 2,100
blocks with the same buffers. Turning Phase again had the highest peak. It fell from 34,077 to 28,549,
and the highest consecutive pair fell from 63,839 to 52,979.

In a separate stress test, ten controls move every block while the LFO modulates Delay. The full-run
peak fell from 2,469,738 to 54,483. The original spike came from the math library evaluating the Rate
curve. The engine now checks the rounding to float and uses the original function whenever the result
is too close to a rounding boundary.

#### Earlier measurements for 0.1.0

Steel Plate shifts the two channels in opposite directions. Remembering each channel’s oscillator step
saves work once the shift settles. On startup the engine clears only the parts of the delay lines it
will read, clearing both channels together where they share a read position. The original startup test
marked the first 1,100 blocks. Its 0.1.0 count for the first block is one instruction higher than in the
2,100-block run above.

| Steel Plate | Before | 0.1.0 |
| --- | ---: | ---: |
| First block from silence | 40,596 | 26,318 |
| Largest consecutive pair in the first 1,100 blocks | 71,010 | 42,357 |
| Largest block after settling | 12,550 | 11,907 |
| Largest consecutive pair after settling | 24,701 | 23,415 |

For first activation, reusing sine values while building the delay table reduced the count in
`tools/cost.sh plugin load` from 1.024 billion to 53.4 million. Load time and audio performance on a physical
SP-16 remain unmeasured.

## Donate

If Spirals is useful to you, you can support its development at <https://ko-fi.com/hdslave>.

## Licence

hdslave Plug-in License 1.0, see [LICENSE.txt](LICENSE.txt). [THIRD_PARTY.md](THIRD_PARTY.md) names the parts by others.
"TORAIZ" and "SP-16" are names of their owners' products. Spirals is an independent project.
