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

Tests cover macOS, 64-bit Linux and the ARM build under QEMU. They include 836 sound engine checks and exercise
all 25 presets, the four tabs at different sizes, saved projects, sleep and concurrent audio and screen updates.
The same 122 audio fingerprints must match on all three builds.

An earlier build also loaded, played, saved and reopened in the DriftOS desktop preview. The Linux checks include
the address, undefined behaviour and thread sanitizers. The ARM build passed 35 sp16plugins conformance checks.
The checker skipped one instrument-only test. GCC's ThreadSanitizer does not instrument the two atomic fences
used for screen redraws.

### Emulator measurements

`tools/cost.sh plugin` counts guest instructions per 64-frame block at 44.1 kHz. Each row covers 1,000 blocks.
The preset runs start counting after 1,100 blocks. Plain Echo and Turning Phase had the lowest and highest
preset averages.

| Scene | Average | Largest block |
| --- | ---: | ---: |
| Asleep | 773 | 773 |
| Plain Echo | 4,547 | 4,547 |
| Steel Plate | 11,305 | 11,907 |
| Turning Phase | 29,121 | 29,687 |
| Ten controls moving with Delay modulation | 60,920 | 61,753 |

Compared with `1542a6b`, the average, largest block and largest pair of consecutive blocks fell for all
25 presets. Their audio and saved states stayed bit-identical. A silent block while asleep went from 760
to 773 instructions.

Steel Plate shifts the two channels in opposite directions. Remembering each channel’s oscillator step
saves work once the shift settles. On startup the engine clears only the parts of the delay lines it
will read, clearing both channels together where they share a read position.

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
