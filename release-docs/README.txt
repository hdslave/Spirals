hdslave Spirals 0.2.1
===================

An echo with a frequency shifter in its feedback: repeats that climb,
sink, swirl, turn to metal or wash out into a cloud.

Installing
  Unzip this file on your computer. On the USB stick you start your
  host app from, open the Plugins folder (make it at the root of the
  stick if there is none) and drag these two into it:

    Spirals.clap
    Spirals   (a folder: this file is in its docs folder)

  If the computer asks, replace the older copies of these two. Eject
  the stick before you pull it out.

  To remove Spirals, delete Spirals.clap and the Spirals folder.

First steps
  Put Spirals in a track's effect slot and play a loop. Drag on the
  large pad: across is DELAY, up and down is SHIFT. On the smaller pad
  up is FEEDBACK and across is SMEAR. The hardware selector turns
  SHIFT in fine steps, and its push sets SHIFT to nothing.

Smear
  All projects now use the Smear sound introduced in 0.2.0. Projects
  using the original 0.1.x sound keep all 19 controls, but may sound
  different with Smear on. This also applies to projects that kept
  the original sound when saved in 0.2.0. Keep a copy before saving
  if you need the old sound. Reopen new saves with 0.2.0 or later.

Range
  FINE      Up to 200 Hz up or down
  WIDE      Up to 20 kHz
  BEAT      One turn in 8 bars to 1/64, in step with the song
  NOTE      24 semitones around the last held key, or around C4

Switches
  ANTI REFL    Stops what is shifted below 0 Hz from coming back up
  CROSS        Swaps left and right in each repeat
  DELAY SYNC   Sets the time in notes of the song's tempo

Tabs
  They choose what the six encoders do, and the picture on the right:
  PLAY, SHIFT (sideband and phase), ECHO (filters), LFO.

Good to know
  With SIDEBAND in the middle, the shift goes both ways at once: that
  is ring modulation.
  Times under 20 ms with a shift under 1 Hz make a phaser that never
  stops rising or falling.
  For sustained repeats, start with Plain Echo at 100 % FEEDBACK.
  If a fast LFO sweep on DELAY makes the repeats build up, Spirals
  eases back the feedback inside the loop. The knob stays put.

Status
  Tested on a desktop computer and on an emulated SP-16 processor. Not
  yet run on an SP-16.

Licences are in LICENSES.txt.
