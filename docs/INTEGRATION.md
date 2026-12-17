# Using the register interface

## Ownership

Each chip instance uses caller-owned storage. Query the size at runtime,
allocate once with suitable alignment (for example, `malloc`), and keep
it alive while the instance is in use. Check that `init` returned a
non-null pointer. Release the storage with the matching allocator. The
cores do not allocate, open files, sleep or access an audio device.

Use a separate instance per chip. Serialise writes and steps to the same
instance on the audio thread. For a plugin, queue timestamped writes from
the UI thread and consume them at the corresponding chip times. Do not
reset at host audio block boundaries. The public state structures are
diagnostic snapshots, not serialisable save states.

## YM2612

`gmdj_ym2612_write(ym, port, address, value)` takes a decoded register
write. Port 0 addresses channels 1–3 and global controls; port 1 addresses
channels 4–6. Use the channel offset 0, 1 or 2 within a port. The operator
offsets 0, 4, 8 and 12 are in **1, 3, 2, 4** order. Write the frequency
high byte before the low byte. Key control always goes to port 0, $28;
channel codes are 0, 1, 2, 4, 5, 6. The upper nibble is the key mask.

`gmdj_ym2612_step(ym, voices, &left, &right)` advances one native
sample. Allocate six signed 32-bit entries for `voices`. They are clean
mono contributions before pan. The two sums include pan and the modelled
ladder offset; silence in those sums need not be numerically zero. DAC
mode uses the sixth lane. The chip's hardware LFO is shared; software
modulation, note allocation and preset loading are host responsibilities.

- For direct register synthesis, call `gmdj_ym2612_reset_discrete` after
  initialisation. Plain `init` and `reset` retain the legacy player timing.
- The discrete model includes per-operator SSG-EG, channel 3 special
  frequencies, Timer A CSM keying and experimental $21/$2C behaviour.
  Use headroom: test-register writes can affect all six voices at once.
  Keep the sums wide and scale or saturate before converting to PCM16.
- Exact bus scheduling is an advanced, separate interface. The
  [header](../include/gmdj/ym2612.h) describes the 24 slots, two-scan
  lookahead, write commit rules and converter outputs. Do not double-apply
  a write committed by a scan helper. Direct step-level writes are not
  equivalent to timestamped sub-sample writes. There is no CPU address
  latch, busy-pin or bus arbitration emulation.

## Sega PSG

`gmdj_sn76489_write(psg, byte)` accepts one latch/data byte. For tone 1,
send `0x80 | (period & 15)`, then `(period >> 4) & 63`. Send `0x90 | level`
to set attenuation (0 loudest, 15 mute). The other two tone channels use
the same sequence with 0x20 or 0x40 added to the latch bytes only.

`gmdj_sn76489_step(psg, voices)` advances a divided tick and returns four
signed 32-bit values: tone 1, tone 2, tone 3, noise. Use
`gmdj_sn76489_output` to read without advancing. Mix in a wider type than
PCM16. This is the Sega integrated variant, including periodic and white
noise and the tone-3 noise clock. It is not every TI variant. Add Game
Gear stereo routing in the host.

## Timing

| Region | Console master Hz | YM samples/s | PSG ticks/s |
| --- | ---: | ---: | ---: |
| NTSC | 53,693,175 | 53,267.04 | 223,721.56 |
| PAL | 53,203,424 | 52,781.17 | 221,680.93 |

Use the integer master clock for scheduling. A YM sample takes 1,008
master cycles and a PSG step takes 240. Preserve the fractional remainder
between host frames. At 48 kHz, one call per output sample would make
both chips flat. Resample the two streams independently, then mix.
For stem export, capture all channels during the same pass: muting a
register or removing writes can change shared timing and modulation.
