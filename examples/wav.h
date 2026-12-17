/* Minimal little-endian PCM writer for the two fixed-length demos only. */
#ifndef DEMO_WAV_H
#define DEMO_WAV_H

#include <stdint.h>
#include <stdio.h>

static void put16(FILE *stream, uint16_t n) {
    fputc(n & 255u, stream);
    fputc(n >> 8, stream);
}

static void put32(FILE *stream, uint32_t n) {
    put16(stream, (uint16_t)n);
    put16(stream, (uint16_t)(n >> 16));
}

static FILE *start_wav(const char *path, uint32_t rate, uint16_t channels, uint32_t frames) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        return NULL;
    }
    uint32_t bytes = frames * channels * 2;
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + bytes);
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put16(f, 1);
    put16(f, channels);
    put32(f, rate);
    put32(f, rate * channels * 2);
    put16(f, channels * 2);
    put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, bytes);
    return f;
}

static int finish_wav(FILE *f) {
    int failed = ferror(f);
    if (fclose(f) || failed) {
        fputs("Cannot finish the WAV file.\n", stderr);
        return 1;
    }
    return 0;
}
#endif
