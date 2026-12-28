# Notes for coding agents

**hdslave Spirals** is a CLAP effect for the TORAIZ SP-16, to the sp16plugins standard (SPEC 0.2). The SP-16 build is
`Spirals.clap`: 32-bit ARM, soft-float calling convention, glibc 2.13 or older.

## Rules

- **Fixed for saved projects.** Parameter ids, choice orders, ranges, the laws in `src/dsp/laws.cpp` and preset keys never
  change once released. Add new ones at the end.
- **Same output for every block size.** The engine works in ticks of 16 frames, counted from the first sound, and each ramp
  is a start plus a step times a count. The tests compare split blocks.
- **The sound is locked.** `tests/lock.txt` holds version 1 fingerprints and `tests/lock-v2.txt` holds version 2.
  Never regenerate either set to make a change pass. A faster
  engine gives the same bits. One that has to change after a real fault was mended changes alone, in a commit that says why.
- **The audio thread** never allocates, locks or opens files.
- **No globals with state.** A host may run several instances on different threads.
- **Cost.** A block of 64 frames has 1,451 µs for the whole host. Count instructions with `tools/cost.sh` before and after a
  change to `src/dsp/`, and look at the largest block as well as the average. GCC splits NEON float comparisons and
  negations into single lanes: `simd.h` uses the smaller, the larger and the size instead.
- **Branches of the phase network.** The first row of `kQuarter` is the real branch, the second the other, which comes out one
  frame later. Swapping them turns "up" into "down" and spoils the rejection, which `tests/dsp_test.cpp` measures.
- **No fused multiply-adds**, in the tests neither. The SP-16 has none. A test signal made with them is another signal, and
  then the lock fails there although the plug-in sounds the same.
- **Panel.** Strokes of 2 px or more and gaps of about 4 px: hosts shrink the page to 69 %. The screen has 16-bit colours:
  flat ones are chosen to be exact there, and a slow fade goes through `Canvas::shade()`, or it shows steps. A partial repaint
  must give the same picture as a full one, which the test checks. Orange is up, blue is down, violet is both or neither. The
  page stays plain: one sign for each thing it says, and no second line where one will do.
- **Names.** No trademarks or artists in the plug-in's name, presets, panel or texts.
- **Nothing from the SP-16's own firmware** goes into this repository.
- **Commits** use Conventional Commits and the no-reply address. Pushing, releases and names wait for the owner's word.
- **Feedback.** Nothing in the loop may come back louder than it went in, also where no one hears it. `edgeTests()` runs
  hundreds of repeats with standing phases, slow and fast shifts, and LFOs. Keep the DELAY sweeps below full scale and
  check that the engine returns to sleep after the input stops. See `docs/design.md` for the two kinds of protection.

## Check

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure
```

Then `tools/unit-check.sh` in the SP-16 toolchain container. See the README.
