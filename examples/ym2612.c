/* Four FM notes at the native NTSC rate. No sequencer or host library. */
#include "gmdj/ym2612.h"
#include "wav.h"
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s output.wav\n", argv[0]);
        return 1;
    }
    const size_t size = gmdj_ym2612_size();
    void *storage = malloc(size);
    gmdj_ym2612 *ym = gmdj_ym2612_init(storage, size);
    if (!ym) {
        free(storage);
        return 1;
    }
    gmdj_ym2612_reset_discrete(ym);
    /* F1, algorithm 4: two modulator/carrier pairs. Register order
     * is op 1, 3, 2, 4. Pan to both speakers. */
    gmdj_ym2612_write(ym, 0, 0xb0, 0x1c);
    gmdj_ym2612_write(ym, 0, 0xb4, 0xc0);
    const uint8_t mul[] = {2, 3, 1, 2};
    const uint8_t level[] = {23, 32, 4, 14};
    for (unsigned i = 0; i < 4; ++i) {
        gmdj_ym2612_write(ym, 0, 0x30 + 4*i, mul[i]);
        gmdj_ym2612_write(ym, 0, 0x40 + 4*i, level[i]);
        gmdj_ym2612_write(ym, 0, 0x50 + 4*i, 31);
        gmdj_ym2612_write(ym, 0, 0x60 + 4*i, i < 2 ? 13 : 8);
        gmdj_ym2612_write(ym, 0, 0x80 + 4*i, 0x6c);
    }

    const unsigned rate = 53267; /* 53693175 / (7 * 144), rounded */
    const uint16_t notes[] = {644, 766, 965, 1148};
    FILE *wav = start_wav(argv[1], rate, 2, rate * 2);
    if (!wav) {
        free(storage);
        return 1;
    }
    for (unsigned i = 0; i < rate * 2; ++i) {
        unsigned note = i * 2 / rate;
        unsigned start = (note * rate + 1) / 2; /* first frame at or after the beat */
        if (i == start) {
            uint16_t fnum = notes[note];
            /* Commit the high latch by writing the low byte last. */
            gmdj_ym2612_write(ym, 0, 0xa4, (4 << 3) | (fnum >> 8));
            gmdj_ym2612_write(ym, 0, 0xa0, (uint8_t)fnum);
            gmdj_ym2612_write(ym, 0, 0x28, 0xf0);
        }
        if (i - start == rate * 2 / 5)
            gmdj_ym2612_write(ym, 0, 0x28, 0);
        int32_t channels[6], left, right;
        gmdj_ym2612_step(ym, channels, &left, &right);
        put16(wav, (uint16_t)left);
        put16(wav, (uint16_t)right);
    }
    free(storage);
    return finish_wav(wav);
}
