# How Spirals works

```
input + feedback → DELAY → SMEAR → HIGH-PASS, LOW-PASS → FREQUENCY SHIFTER → CROSS → feedback, and out by MIX
```

Everything that colours a repeat is inside the loop, so every repeat has it once more than the one before. The engine
(`src/dsp/engine.cpp`) handles left and right together, in ticks of 16 frames. What the knobs, the LFO and the song ask for
is worked out once a tick and moves in straight lines in between, the shift and the delay time in curves.

## The frequency shifter

A signal and a copy of it a quarter turn later are multiplied by the cosine and the sine of an oscillator. The difference of
the two products holds only the frequencies moved up, the sum only those moved down.

- The quarter turn comes from two chains of six all-pass sections each. At 44.1 kHz the unwanted side is about 80 dB down from
  250 Hz up, 72 dB from 120 Hz, 58 dB at 60 Hz and 40 dB at 30 Hz. More would hold the lows back longer, and in a loop
  that is heard sooner than the other side.
- **SIDEBAND** weighs the sine. At the two ends one side is left. In the middle the sine is gone and both sides are equal:
  a ring modulator.
- **PHASE** is added to the oscillator's angle. With small shifts and a short delay the repeats meet the input at another
  point, which moves the notches of the comb.
- **ANTI REFL.** What is shifted below 0 Hz comes back up mirrored, because a real signal has no negative frequencies. The
  same happens above half the sample rate. A mirrored part turns the other way round, so a second pair of all-pass chains
  tells it apart and removes it.
- **The two edges.** Near 0 Hz and half the sample rate, the two chains are no longer a quarter turn apart. At some
  angles they add up to 3 dB of gain. With FEEDBACK above 70 %, energy at either edge can grow on each repeat and
  eventually distort the rest of the signal. A slow shift or LFO can keep landing on the same angle. A fast shift
  can also bring energy back to the edge two repeats later, with enough gain for growth above about 84 % FEEDBACK.
- **Feedback protection.** The engine estimates growth at each edge independently. At about 17 dB of accumulated gain
  it fades in a filter over about 36 ms at 44.1 kHz. At the lower edge it raises the high-pass to at least 14 Hz.
  At the upper edge it keeps the low-pass partly in the signal path even when the control reads Open.
- **Moving delay.** A fast LFO can stretch the same part of each repeat, even with the shifter bypassed. When the
  LFO moves DELAY and FEEDBACK is above 50 %, the engine measures the input and loop peaks every 16 frames.
  It allows 12 dB above the input for overlapping echoes. That allowance falls by half the requested loss per
  repeat, so a normal tail fits inside it. At 100 % the allowance holds steady. If the loop exceeds it, the
  ratio of the allowance to the loop peak scales the feedback through the usual glide. Both channels share
  that correction. The first echo, the dry signal and the stored control value keep their original levels.
- **BEAT** locks the oscillator's angle to the place in the song, not only its speed. A swell lands on the same beat every
  time.
- **NOTE** adds SHIFT in semitones to the most recently pressed key still held. Releasing that key returns to the
  previous held key, or C4 when none are held. The effect tracks up to 128 presses, replacing the oldest first.
  In hosts that send no notes to effects, the reference stays at C4.
- **Nothing to shift.** The quarter turn also spreads a sound out: a click that has been through it many times becomes a short
  sweep. That belongs to the sound of a shifted echo, but not to a plain one. So with SHIFT and PHASE at 0, and no LFO on
  them, the sound goes past the shifter, and a repeat is the same click as the first. The way there and back is a fade, and
  the all-pass chains listen in before they are needed, so nothing clicks.

The scale of SHIFT is exponential, with 3, 11, 30, 78 and 200 Hz at equal steps.

## The delay

- Without sync, 0.02 ms to 1 second on an exponential scale. With sync, 18 note values. The smear's own delay is taken off, so
  repeats stay on the beat, as long as the note is longer than the smear, which delays by up to 0.1 seconds. A time that
  does not fit into three seconds is halved until it does.
- Reading between two frames uses 16 weights, chosen for the least error up to 16 kHz. From 8 ms up a time that does not
  move is a whole number of frames, so a repeat loses nothing: after 40 repeats at 100 % feedback the level at 1 kHz has not
  changed.
- A new time is reached like on a tape: the pitch bends by an octave up or 16 semitones down at most. When it goes up, what
  would pass half the sample rate is filtered out first. There are eight sets of weights for that, by speed.
- The feedback is clean up to full scale. Above it bends softly, and it never gets past twice that.
  What the bend takes away is averaged along the line between two frames, so that its harmonics hardly fold back.

## Smear

Six all-pass stages in a row, 6 to 32 ms long at 100 %, with other lengths on the left than on the right. They change when
things sound, not how loud each frequency is. Turning SMEAR changes the lengths and the depth together. With feedback, the
repeats grow into a reverb.

The six delays at full Smear add up to 103.6 ms on each side. Every instance uses the spacing introduced in 0.2.0.
Version 1 and 2 states have identical parameter records. Loading either one restores those controls, and saving writes
version 2 so reopening the project in 0.2.0 also selects the current spacing.

## The filters

Two filters of 12 dB per octave without resonance. The low-pass keeps its shape near the top of its range and lets everything
through at the end. The high-pass begins at 5 Hz, which leaves the lowest notes alone.

## The LFO

One wave with one target. STEREO turns it over on the right channel, which opens a chorus or a flanger to both sides. On DELAY
the time moves by up to two octaves each way. With LFO Sync the wave follows the place in the song. Random draws a new value
in every turn. While the song plays, the same place always gets the same value.

## Rest

When the loudest frame in the loop stays below −120 dB, the plug-in stops working and tells the host. It wakes at the next
sound as if it were new. With 100 % feedback it says that its tail has no end.

## Speed

The SP-16 has a Cortex-A9. A block of 64 frames has 1,451 µs for everything the unit does.

- **Stage by stage.** Each stage works through up to 16 frames before the next one begins, two or four frames at a time. That
  needs a delay of at least as many frames. For delays of less than 4 frames, `few()` takes the whole way frame by frame.
- **What stands still costs nothing.** Coefficients, curves and ramps are only worked out while a control, the tempo or the LFO
  moves them. The first tick after an event checks the controls. Later ticks in that slice can keep the ramps moving
  without checking the same controls again. The free delay keeps its target in frames until the knob or sample rate changes.
- **Nothing waits.** A multiply-add takes the A9 about ten cycles, and a chain of all-pass sections is one long wait. So each
  section works two frames behind the one before it, and three of them run side by side. Compilers undo that order, so this
  one step (`three()` in `src/dsp/simd.h`) is written in assembly. The plain version beside it gives the same bits.
- **Silence.** On a sleeping track, NEON checks both inputs of a 64-frame block before writing either output.
  With unchanged tempo and all bits zero, it can pass silence through without calculating the mix. Any other input goes
  through the ordinary dry gain and wake search, including tiny signals and negative zero. Events still split the block
  at their original frames.
- **The panel** paints only what changed. Thin curves are drawn a column or a row at a time (`Canvas::thread()`), and the
  level, which moves all the time, is a rectangle of its own.

`tools/cost.sh` counts the instructions of each block, as an average and at the most.

## The lock

`tests/lock-v2.txt` holds 122 fingerprints for the sound introduced in 0.2.0. The `lock` and `legacy-lock` tests play
the same scenes directly and after recalling version 1 states. Both must match the same fingerprints bit for bit,
including automation, uneven block sizes, high rates and rests.
