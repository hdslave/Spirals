# hdslave Spirals

Spirals is an echo for the TORAIZ SP-16 with a frequency shifter in its feedback. Each repeat is shifted once more than the
one before it, so repeats climb, sink, swirl, turn to metal or wash out into a cloud. With short times and small shifts it
is a chorus, a phaser that never stops rising, a flanger or a ring modulator. It has 19 parameters, 25 presets and a touch
panel.

**Spirals 0.1.1 in DriftOS** · Unmute the one-minute demo to hear **Smoke Rings** on the opening chord (0:00).
The close-up at 0:03 shows how Smear and Feedback shape the echoes.

https://github.com/user-attachments/assets/8327cfae-3e09-44d3-94d1-a73af422033d

Listen to the dry keys at 0:10. The same phrase returns with **Slow Climb** (0:17), where each repeat rises by 14 Hz,
then **Sinking Ship** (0:23), where each repeat falls by 22 Hz.
The demo finishes with Soft Tape (0:30), Slow Ensemble (0:37) and Steel Plate (0:43).

[**Download Spirals 0.2.1 for SP-16**](https://github.com/hdslave/hdslave-Spirals/releases/download/v0.2.1/Spirals-0.2.1-SP-16.zip) · [Install](#install) · [Checksums](https://github.com/hdslave/hdslave-Spirals/releases/download/v0.2.1/SHA256SUMS.txt)

Tested on desktop and under ARM emulation. Physical SP-16 testing is still pending. [What was tested](#what-was-tested)

## First steps

![The Play tab: repeats that climb](docs/panel/play.png)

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

## Smear and saved projects

Version 0.2.0 changed the spacing of the six Smear delays. Try Steel Plate on short percussion
and listen to how the first reflections blend. On a centered, fully wet impulse at 44.1 kHz, the variation in their
energy fell by 9.3% on Steel Plate and 7.2% on Rising Room. Cellar went up by 1.3%. These figures describe the sound
of the first 5–125 ms, measured as the standard deviation of 2 ms moving energy divided by its mean, averaged over
the two channels.

**Starting with 0.2.1, all projects use the same Smear sound.** Projects that still use the 0.1.x sound keep
all 19 control values and may sound different with Smear on. This includes projects that kept the original sound
when resaved in 0.2.0. Keep a copy before saving if you need to return to the original sound. New saves use
state version 2 and require Spirals 0.2.0 or later.

## Install

Unzip [Spirals 0.2.1](https://github.com/hdslave/hdslave-Spirals/releases/download/v0.2.1/Spirals-0.2.1-SP-16.zip)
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

Tests cover macOS, 64-bit Linux and the ARM build under QEMU. They include 914 sound engine checks and exercise
all 25 presets, the four tabs at different sizes, saved projects, sleep and concurrent audio and screen updates.
New instances and recalled version 1 states must match the same 122 audio fingerprints.

An earlier build also loaded, played, saved and reopened in the DriftOS desktop preview. The Linux checks include
the address, undefined behaviour and thread sanitizers. The ARM build passed 35 sp16plugins conformance checks.
The checker skipped one instrument-only test. GCC's ThreadSanitizer does not instrument the two atomic fences
used for screen redraws.

### Emulator measurements

**Spirals 0.2.1** lowered the peak in all 29 audio tests. These are peak Cortex-A9 guest instructions
per 64 stereo frames under QEMU at 44.1 kHz. Physical SP-16 timing is still pending.

| Test | 0.2.0 | 0.2.1 |
| --- | ---: | ---: |
| Ten controls moving | 29,701 | 29,130 |
| Turning Phase | 26,723 | 26,558 |
| Steel Plate | 13,434 | 13,294 |
| Sleeping | 626 | 334 |
| Sleeping with automation | 1,753 | 1,325 |
| Waking up | 7,351 | 7,206 |

With ten controls moving in every block, the average fell from 29,187 to 28,739 instructions across 2,100 blocks.
The busiest pair of consecutive blocks fell from 59,350 to 58,237. The ARM plug-ins produced identical audio
for this sweep and all 25 factory presets.

#### Earlier results

The ten-control sweep at `5c4ee1c` peaked at **29,697 instructions** in a 64-frame block. The previous source
at `e80986a` peaked at 54,483. The 0.1.1 release (`f42035b`) matched the measurements at `5c4ee1c` after the
fix for unused samples in short Smear passes. These are Cortex-A9 guest instructions under QEMU at 44.1 kHz.
Physical SP-16 timing remains open.

Run `tools/cost.sh --from-start plugin storm` for the full 2,100 blocks. Shift, Delay, Smear, Phase, Sideband,
Feedback, High-Pass, Low-Pass, Mix and Rate all move in every block, with the LFO modulating Delay.
The average was 29,183 instructions. The highest sum of two consecutive blocks fell from 104,154 to 59,342.
The stereo output matched the 0.1.0 ARM plug-in byte for byte.

`tools/cost.sh --from-start plugin` measures each preset from the first sound. `tools/cost.sh plugin` measures
the final 1,000 blocks separately. Each sleep test measures 1,000 silent blocks.

| Scene | Previous peak from start | New peak from start | New settled average | New settled peak |
| --- | ---: | ---: | ---: | ---: |
| Asleep | 629 | 624 | 624 | 624 |
| Asleep with automation | 5,156 | 1,751 | 1,734 | 1,751 |
| Plain Echo | 7,658 | 7,085 | 4,576 | 4,610 |
| Steel Plate | 15,205 | 13,403 | 10,442 | 10,729 |
| Soft Tape | 18,581 | 16,951 | 14,293 | 14,404 |
| Slow Ensemble | 20,841 | 15,219 | 12,711 | 12,820 |
| Turning Phase | 27,680 | 26,672 | 23,526 | 23,902 |
| Ten-control sweep | 54,483 | 29,697 | 29,181 | 29,686 |

All 25 presets had lower peaks and lower worst consecutive pairs from the first sound. Turning Phase
remained the heaviest, with a worst pair of 50,086. The same improvements held when resetting after
2,500 blocks and measuring another 2,100 with the same buffers. The highest reset peak fell from 28,549
to 27,597 and the worst pair from 52,979 to 51,742. Preset audio and saved states matched 0.1.0 byte for byte.

Plain Echo was the only preset with a higher settled average, up 53 instructions. Keeping the interpolation
slopes alongside the delay weights uses 82,560 more bytes shared by all instances. First activation went
from 53.37 to 53.50 million instructions.

#### Previous source compared with 0.1.0

At `e80986a`, the ten-control peak had fallen from 2,469,738 to 54,483. The original spike came from the
math library evaluating the Rate curve. The engine checks the rounding to float and uses the original
function if the result is too close to a rounding boundary. The highest preset peak from startup fell
from 39,728 to 27,680 and the highest consecutive pair from 69,487 to 51,379.

#### Earlier measurements for 0.1.0

Steel Plate shifts the two channels in opposite directions. Remembering each channel’s oscillator step
saves work once the shift settles. On startup the engine clears only the parts of the delay lines it
will read, clearing both channels together where they share a read position. The original startup test
marked the first 1,100 blocks. Its 0.1.0 count for the first block is one instruction higher than in the
2,100-block run for that release.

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
