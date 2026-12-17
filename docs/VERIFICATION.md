# Tests and provenance

The initial import is from Sebastian Tomczak's MIT-licensed GENMDDJ
portable player. It includes the discrete YM2612 fix for a missing
sustain-level register: after reset, a partial patch that never writes
SL/RR has the same threshold as an explicit zero. The chip sources,
headers, generated table, generator and unit tests were byte-compared
with the source checkout at import. No tracker, ROM data, samples,
third-party emulator code, plugin SDK or comparison recordings are included.

Sebastian Tomczak is releasing these standalone sources under
[MIT-0](../LICENSE). This does not change the license of the GENMDDJ
player or any external comparison tools.

## What you can reproduce

Run the three build commands in the [README](../README.md). The two
unit-test executables contain 47 YM2612 checks and nine PSG checks.
`ctest` also renders each example and compares its full WAV against
the SHA-256 in [check_wav.cmake](../tests/check_wav.cmake). Those hashes
detect changes in our own examples. They are **not** hardware references.

The tests cover envelope timing, live parameter edits, feedback, phase,
operator order, frequency latching, channel 3 special mode, timers, DAC,
CSM, SSG-EG and experimental test-register behaviour; PSG cases cover
volume, latches, period zero, noise feedback and divider timing.
Use `ctest -V` to see individual checks. To regenerate the YM lookup
tables, run `python3 tools/make_ym2612_tables.py` with Python 3.9+
and review the resulting diff. Python is not used to build the library.

Initial local checks passed with strict C99, with native UBSan and with
the two unit-test executables built by Emscripten under ASan + UBSan
and run in Node. A separate native macOS ASan run timed out; that
configuration is not counted as a pass. A C++ host linked the installed
package and the embedded CMake target, and stepped both chips.

## What the checks do not prove

During development, the player used independent comparisons against
Genesis Plus GX, Nuked OPN2 and YM2608-LLE. These references are external
test equipment, not dependencies. For example, the player's 30-second
FM comparison matched 708,953,688 stereo voice pairs across the selected
v0.29 and development cases in PAL and NTSC. That measures converter
output with the player's timed bus, not arbitrary register writes or
analogue output from a physical console.

The current snapshot adds a routing check for channel 3 when Timer A
retriggers coincide with algorithm and feedback changes. It also checks
the shared high-frequency latch for channel 3 special mode. Both chip
test binaries and both example renders passed in strict C99 and native
UBSan builds.

Separately, the [portable player](https://little-scale.github.io/genmddj/)
used the same YM2612 source in 18,440 timed register comparisons against
Genesis Plus GX (Nuked). All 15,323,040 stereo voice pairs in that set
matched, including held SSG-EG edits and pitch changes around repeats.
That harness includes the player's write scheduler and is not part of
this library. The legacy and discrete reset modes intentionally differ.
Other song tests still find timing and FM differences. These comparisons
do not establish hardware equivalence.
