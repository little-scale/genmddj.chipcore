/* Tone 1 with a short white-noise pulse on each change. */
#include "gmdj/sn76489.h"
#include "wav.h"
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s output.wav\n", argv[0]);
        return 1;
    }
    size_t size = gmdj_sn76489_size();
    void *storage = malloc(size);
    gmdj_sn76489 *psg = gmdj_sn76489_init(storage, size);
    if (!psg) {
        free(storage);
        return 1;
    }
    /* Average four divided ticks per WAV frame, for this example only. */
    const unsigned rate = 55930; /* 53693175 / (15 * 16 * 4), rounded */
    const uint16_t notes[] = {428, 359, 285, 240};
    FILE *wav = start_wav(argv[1], rate, 1, rate * 2);
    if (!wav) {
        free(storage);
        return 1;
    }
    for (unsigned i = 0; i < rate * 2; ++i) {
        unsigned pos = i % (rate / 2);
        if (!pos) {
            uint16_t period = notes[i / (rate / 2)];
            gmdj_sn76489_write(psg, 0x80 | (period & 15)); /* latch */
            gmdj_sn76489_write(psg, period >> 4);          /* data */
            gmdj_sn76489_write(psg, 0x97);                 /* tone level */
            gmdj_sn76489_write(psg, 0xe4);                 /* white noise */
            gmdj_sn76489_write(psg, 0xf9);                 /* noise level */
        }
        if (pos == rate / 16) gmdj_sn76489_write(psg, 0xff);
        if (pos == rate * 2 / 5) gmdj_sn76489_write(psg, 0x9f);
        int32_t sum = 0;
        for (unsigned tick = 0; tick < 4; ++tick) {
            int32_t channels[4];
            gmdj_sn76489_step(psg, channels);
            sum += channels[0] + channels[3];
        }
        put16(wav, (uint16_t)(sum / 4));
    }
    free(storage);
    return finish_wav(wav);
}
