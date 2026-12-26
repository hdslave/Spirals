# Work by others

Spirals's own code, presets, panel and texts are under the hdslave Plug-in License 1.0 in `LICENSE.txt`. The files below keep
their own licences:

| Part | Where | Licence |
|---|---|---|
| CLAP headers, by Alexandre Bique | `external/clap/` | MIT, `licenses/clap-MIT.txt` |
| sp16plugins headers, plug-in plumbing, canvas, build files and tools | `external/sp16plugins/`, `src/plugin_base.*`, `src/canvas.*`, `src/entry.cpp`, `src/plugins.h`, `cmake/`, `tools/`, `tests/measure.h`, `package.sh` | MIT, `licenses/sp16plugins-MIT.txt` |
| Barlow typeface, by the Barlow Project Authors: its letters as pictures | `src/panel_assets.inc` | SIL Open Font License 1.1, `licenses/Barlow-OFL.txt` |
| GNU C++ library and libgcc, linked in | the SP-16 build | GPL-3.0 with the GCC Runtime Library Exception |

The sound engine in `src/dsp/` was written for this plug-in and holds no code by others. The method is textbook: a
single-sideband frequency shifter from two all-pass chains 90 degrees apart, in the feedback path of a delay.
