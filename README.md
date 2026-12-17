# genmddj.chipcore

Two register-level sound chips in portable C99, extracted from the
[GENMDDJ](https://github.com/little-scale/genmddj) player. Send register
writes, advance the clock and read the voices separately. Use either chip
alone or both in the same host.

| Core | Output per step | Clock per step |
| --- | --- | --- |
| [YM2612 / OPN2](include/gmdj/ym2612.h) | Six individual channels and a panned stereo mix | YM input clock ÷ 144 |
| [Sega SN76489](include/gmdj/sn76489.h) | Three square-wave tones and one noise channel | PSG input clock ÷ 16 |

No ROM, tracker, emulator, plugin SDK, audio driver or Internet connection
is required. The library does not open an audio device. The host schedules
writes and converts the native chip rates to its audio sample rate.
For Max objects see [genmddj.soundchips](https://github.com/little-scale/genmddj.soundchips).

## Hear the examples

With a C compiler and CMake 3.16 or later:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The tests leave two short WAV files in `build/`. To render them manually
with a single-configuration build:

```sh
./build/play_ym2612 build/fm.wav
./build/play_sn76489 build/psg.wav
```

Choose fresh output names; the examples replace their output files.
The [FM example](examples/ym2612.c) plays two modulator/carrier pairs on
channel 1. The [PSG example](examples/sn76489.c) plays the same four
pitches with a white-noise attack. The WAV rates are rounded from NTSC
timing. These examples illustrate register programming, not a production
resampler or a model of the console's analogue mix.

## Embed it

For a source checkout under `vendor/genmddj.chipcore`:

```cmake
add_subdirectory(vendor/genmddj.chipcore)
target_link_libraries(my_plugin PRIVATE genmddj::chipcore)
```

This builds a position-independent static library without the tests
or examples by default. To use an installed copy, run
`cmake --install build --prefix /your/prefix`, put that prefix on your
host's CMake search path, and use `find_package(genmddj_chipcore CONFIG REQUIRED)`
instead of `add_subdirectory`.

Without CMake, compile `src/ym2612.c` and/or `src/sn76489.c` as C99 with
`include/` on the include path. Keep `src/ym2612_tables.inc` beside
`ym2612.c`. It is already generated. Both headers support C++ linkage.

## Using the cores

- [Register programming, clocks, levels and reset modes](docs/INTEGRATION.md)
- [Tests, provenance and known limits](docs/VERIFICATION.md)

This is an initial development snapshot. Pin a commit in downstream
projects and rerun the audio tests before updating. The API retains
the `gmdj_` prefix for compatibility.

## License

[MIT No Attribution (MIT-0)](LICENSE). You can use, modify and redistribute
chipcore in open-source or commercial projects without including a credit
or a copy of the license.

Attribution is appreciated but not required. If you build something
interesting with these cores, I'd love to hear about it!
