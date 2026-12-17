#include "test.h"

#include "gmdj/ym2612.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static gmdj_ym2612 *new_ym(void **memory) {
    *memory = malloc(gmdj_ym2612_size());
    if (*memory == NULL) {
        return NULL;
    }
    return gmdj_ym2612_init(*memory, gmdj_ym2612_size());
}

static int test_reset_state(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    size_t channel;
    size_t op;
    CHECK(ym != NULL);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.dac_data == 0x80u);
    CHECK(state.dac_enabled == 0u);
    for (channel = 0; channel < 6u; ++channel) {
        CHECK(state.channels[channel].pan_left == 0u);
        CHECK(state.channels[channel].pan_right == 0u);
        for (op = 0; op < 4u; ++op) {
            CHECK(state.channels[channel].operators[op].envelope == 1023u);
            CHECK(state.channels[channel].operators[op].envelope_state == GMDJ_YM2612_OFF);
        }
    }
    free(memory);
    return 1;
}

/* A long register list can be cut short after $69, before $89.
 * F5's C1 must then sound as if SL/RR had been written as zero. */
static int test_discrete_unwritten_sustain(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    const gmdj_ym2612_operator_state *op = &state.channels[4].operators[1];
    int32_t channels[6], left, right;
    CHECK(ym);
    for (unsigned bus = 0; bus < 2; ++bus) {
        for (unsigned written = 0; written < 2; ++written) {
            if (bus) gmdj_ym2612_reset_discrete_bus(ym);
            else gmdj_ym2612_reset_discrete(ym);
            gmdj_ym2612_write(ym, 1, 0x59, 0x1f);
            gmdj_ym2612_write(ym, 1, 0x69, 0x8a);
            if (written) gmdj_ym2612_write(ym, 1, 0x89, 0);
            gmdj_ym2612_write(ym, 0, 0x28, 0xf5);
            for (int i = 0; i < 2048; ++i) gmdj_ym2612_step(ym, channels, &left, &right);
            gmdj_ym2612_get_state(ym, &state);
            CHECK(op->sustain_level == 0 && op->envelope == 0);
            CHECK(op->envelope_state == GMDJ_YM2612_SUSTAIN);
        }
    }
    free(memory);
    return 1;
}

static int test_converter_windows(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    int32_t stereo[6][2], channels[6], left, right;
    CHECK(ym != NULL);
    for (unsigned origin = 0; origin < 24; ++origin) {
        gmdj_ym2612_reset_discrete_bus(ym);
        gmdj_ym2612_converter_origin(ym, origin);
        for (unsigned scan = 0; scan < 2; ++scan) {
            gmdj_ym2612_step(ym, channels, &left, &right);
            gmdj_ym2612_converter_step(ym, stereo);
            for (unsigned i = 0; i < 6; ++i)
                CHECK(stereo[i][0] == 128 && stereo[i][1] == 128);
        }
    }
    gmdj_ym2612_reset_discrete_bus(ym);
    for (unsigned scan = 0; scan < 4; ++scan) {
        /* F6 DAC = +2; only F6 gets the data until broadcast. A write
         * at slot 24 takes effect after F2's first slot next scan. */
        if (!scan) {
            gmdj_ym2612_converter_write(ym, 0, 0x2a, 0x81, 1, 1);
            gmdj_ym2612_converter_write(ym, 0, 0x2b, 0x80, 3, 1);
        }
        if (scan == 1) gmdj_ym2612_converter_write(ym, 0, 0x2c, 0x28, 24, 1);
        gmdj_ym2612_step(ym, channels, &left, &right);
        gmdj_ym2612_converter_step(ym, stereo);
        for (unsigned i = 0; i < 6; ++i) {
            int code = scan < 2 ? (i == 5 ? 6 : 4) :
                       (scan == 2 && i == 1 ? 13 : 16);
            CHECK(stereo[i][0] == code * 32 && stereo[i][1] == code * 32);
        }
    }
    free(memory);
    return 1;
}

static int test_register_decode_and_slot_order(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x30, 0x71); /* register slot 0 -> logical op 1 */
    gmdj_ym2612_write(ym, 0, 0x34, 0x22); /* register slot 1 -> logical op 3 */
    gmdj_ym2612_write(ym, 0, 0x38, 0x33); /* register slot 2 -> logical op 2 */
    gmdj_ym2612_write(ym, 0, 0x3c, 0x44); /* register slot 3 -> logical op 4 */
    gmdj_ym2612_write(ym, 1, 0x42, 0x55); /* part II channel 6 op 1 TL */
    gmdj_ym2612_get_state(ym, &state);

    CHECK(state.channels[0].operators[0].multiplier == 1u);
    CHECK(state.channels[0].operators[0].detune == 7u);
    CHECK(state.channels[0].operators[2].multiplier == 2u);
    CHECK(state.channels[0].operators[1].multiplier == 3u);
    CHECK(state.channels[0].operators[3].multiplier == 4u);
    CHECK(state.channels[5].operators[0].total_level == 0x55u);
    free(memory);
    return 1;
}

static int test_frequency_and_phase_increment(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x30, 0x01); /* op 1 multiplier 1 */
    gmdj_ym2612_write(ym, 0, 0xa4, 0x22); /* block 4, fnum high 2 */
    gmdj_ym2612_write(ym, 0, 0xa0, 0x84); /* fnum 0x284 = 644 */
    gmdj_ym2612_get_state(ym, &state);

    CHECK(state.channels[0].frequency_number == 644u);
    CHECK(state.channels[0].block == 4u);
    CHECK(state.channels[0].operators[0].phase_increment == (644u << 15));
    free(memory);
    return 1;
}

static int test_discrete_pitch_read_slots(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    for (unsigned discrete = 0; discrete < 2; ++discrete) {
        if (discrete) gmdj_ym2612_reset_discrete(ym);
        for (unsigned i = 0; i < 4; ++i)
            gmdj_ym2612_write(ym, 0, (uint8_t)(0x30 + 4*i), 1);
        gmdj_ym2612_write(ym, 0, 0xa4, 0x22);
        gmdj_ym2612_write(ym, 0, 0xa0, 0x84);
        /* F1, data at slot 11: latch at 12. M1 and C2 see the new
         * pitch two scans early; C1 and M2 see it one scan early. */
        for (unsigned ahead = 2; ahead; --ahead) {
            gmdj_ym2612_preview_pitch(ym, 0, 0xa0, 0xc4, 11, ahead);
            gmdj_ym2612_step(ym, channels, &left, &right);
            gmdj_ym2612_get_state(ym, &state);
            CHECK(state.channels[0].frequency_number == 644);
            for (unsigned op = 0; op < 4; ++op) {
                unsigned early = (op == 0 || op == 3) + (ahead == 1);
                CHECK(state.channels[0].operators[op].phase ==
                      ((644u * (3-ahead) + 64u * early * discrete) << 15));
            }
        }
        /* A preview is valid for one step, never a persistent write. */
        gmdj_ym2612_step(ym, channels, &left, &right);
        gmdj_ym2612_get_state(ym, &state);
        CHECK(state.channels[0].operators[3].phase ==
              ((3*644u + 128u*discrete) << 15));
    }
    free(memory);
    return 1;
}

static int test_discrete_f3_split_slots(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    for (unsigned slot = 1; slot <= 24; ++slot) {
        gmdj_ym2612_reset_discrete_bus(ym);
        for (unsigned pos = 0; pos < 4; ++pos)
            gmdj_ym2612_write(ym, 0, 0x32 + 4*pos, 1);
        gmdj_ym2612_write(ym, 0, 0xa6, 0x22);
        gmdj_ym2612_write(ym, 0, 0xa2, 0x80);
        gmdj_ym2612_write(ym, 0, 0xac, 0x22);
        gmdj_ym2612_write(ym, 0, 0xa8, 0x90);
        gmdj_ym2612_write(ym, 0, 0xa9, 0xa0);
        gmdj_ym2612_write(ym, 0, 0xaa, 0xb0);
        for (unsigned step = 0; step < 3; ++step) {
            gmdj_ym2612_scan_mode(ym, 0x40, slot, 2 - step);
            gmdj_ym2612_step(ym, channels, &left, &right);
            gmdj_ym2612_get_state(ym, &state);
            CHECK(state.mode == (step < 2 ? 0 : 0x40));
            if (step != 1) continue;
            /* A write coincident with a fetch still reads the old
             * pitch. M1 has one scan of lead. C2 never changes. */
            const gmdj_ym2612_operator_state *op = state.channels[2].operators;
            CHECK(op[0].phase == ((1280u + 32) << 15));
            CHECK(op[1].phase == ((1280u + (slot < 13 ? 48 : 0)) << 15));
            CHECK(op[2].phase == ((1280u + (slot < 7 ? 16 : 0)) << 15));
            CHECK(op[3].phase == (1280u << 15));
        }
    }
    free(memory);
    return 1;
}

static int check_discrete_operator_slots(int shape) {
    /* GX ch_out, isolated carrier changing TL 0 to 127 or SSG 0 to C. Each
     * pair is the initial delay and last data slot before it gains
     * another scan. Columns are logical OP1, OP2, OP3, OP4. */
    static const uint8_t measured[6][4][2] = {
        {{2,11},{2,23},{2,17},{1, 5}}, {{2,12},{2,24},{2,18},{1, 6}},
        {{2,13},{1, 1},{2,19},{1, 7}}, {{2,14},{1, 2},{2,20},{1, 8}},
        {{2,15},{1, 3},{2,21},{1, 9}}, {{2,16},{1, 4},{2,22},{1,10}}
    };
    static const unsigned offset[] = {0, 8, 4, 12};
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    for (unsigned lane = 0; lane < 6; ++lane) {
        unsigned port = lane / 3, ch = lane % 3;
        for (unsigned op = 0; op < 4; ++op) {
            unsigned reg = (shape ? 0x90 : 0x40) + offset[op] + ch;
            for (unsigned slot = 1; slot <= 24; ++slot) {
                gmdj_ym2612_reset_discrete(ym);
                gmdj_ym2612_write(ym, port, 0xb0+ch, 7);
                for (unsigned i = 0; i < 4; ++i) {
                    gmdj_ym2612_write(ym, port, 0x30+offset[i]+ch, 1);
                    gmdj_ym2612_write(ym, port, 0x40+offset[i]+ch, i == op ? 0 : 127);
                    gmdj_ym2612_write(ym, port, 0x50+offset[i]+ch, 31);
                }
                gmdj_ym2612_write(ym, port, 0xa4+ch, 0x23);
                gmdj_ym2612_write(ym, port, 0xa0+ch, 0x84);
                gmdj_ym2612_write(ym, 0, 0x28, 0xf0 + port*4 + ch);
                for (unsigned i = 0; i < 16; ++i) gmdj_ym2612_step(ym, channels, &left, &right);
                unsigned delay = measured[lane][op][0] + (slot > measured[lane][op][1]);
                for (unsigned i = 0; i < 5; ++i) {
                    if (shape) {
                        if (i <= 2) gmdj_ym2612_scan_ssg(ym, port, reg, 12, slot, 2-i);
                    } else {
                        if (i <= 2) gmdj_ym2612_preview_tl(ym, port, reg, 127, slot, 2-i);
                        if (i == 2) gmdj_ym2612_write(ym, port, reg, 127);
                    }
                    gmdj_ym2612_step(ym, channels, &left, &right);
                    gmdj_ym2612_get_state(ym, &state);
                    if (shape) {
                        CHECK(state.channels[lane].operators[op].ssg_eg == (i < 2 ? 0 : 12));
                        CHECK((abs(channels[lane]) <= 32) == (i + (lane == 0) >= delay));
                    } else {
                        CHECK(state.channels[lane].operators[op].total_level == (i < 2 ? 0 : 127));
                        CHECK((channels[lane] == 0) == (i + (lane == 0) >= delay));
                    }
                }
            }
        }
    }
    free(memory);
    return 1;
}

static int test_discrete_operator_slots(void) {
    return check_discrete_operator_slots(0) && check_discrete_operator_slots(1);
}

/* Independent GX Nuked ch_out signatures, from scan 90 to eight scans
 * after the last edit. Sweep every data slot on a continuously held
 * note. The control streams and scan alignment are in FIDELITY.md. */
static int test_discrete_patch_edits(void) {
    static const uint32_t expected[3][6] = {
        {0x055c2f5b,0x20f345ce,0xbeccd010,0x2bfbff4e,0x957de952,0xcb61dc13},
        {0xb516f8cb,0xe2eb9f90,0xbe1793a0,0x7e65feee,0x0dd40ddc,0xcb604fc2},
        {0xb2314b34,0xb90f5637,0x0fc7f7cc,0xc224ce7c,0x15f1bb28,0xc9201dca}
    };
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    enum { MUL, ROUTE, SENSITIVITY };
    for (unsigned mode = MUL; mode <= SENSITIVITY; ++mode) {
        for (unsigned lane = 0; lane < 6; ++lane) {
            unsigned port = lane / 3, ch = lane % 3;
            unsigned per_slot = mode == ROUTE ? 128 : mode == SENSITIVITY ? 48 : 4;
            unsigned shift = 2 + (lane == 0);
            uint32_t hash = 2166136261u;
            gmdj_ym2612_reset_discrete_bus(ym);
            for (unsigned op = 0; op < 4; ++op) {
                gmdj_ym2612_write(ym, port, 0x30+4*op+ch, op+1);
                gmdj_ym2612_write(ym, port, 0x40+4*op+ch, 4*op+6);
                gmdj_ym2612_write(ym, port, 0x50+4*op+ch, 31);
                if (mode == SENSITIVITY)
                    gmdj_ym2612_write(ym, port, 0x60+4*op+ch, 128);
            }
            gmdj_ym2612_write(ym, port, 0xb0+ch, 7);
            gmdj_ym2612_write(ym, port, 0xa4+ch, 0x23);
            gmdj_ym2612_write(ym, port, 0xa0+ch, 0x84);
            /* Key at scan 64. The operator epoch precedes the bus by one. */
            gmdj_ym2612_preroll_discrete(ym, 63);
            gmdj_ym2612_write(ym, 0, 0x28, 0xf0+4*port+ch);
            for (unsigned i = 64; i+shift < 100+24*per_slot*8; ++i) {
                if (i == 68 && mode == SENSITIVITY) gmdj_ym2612_write(ym, 0, 0x22, 13);
                if (i >= 98 && (i-98)%8 <= 2) {
                    unsigned index = (i-98)/8;
                    unsigned slot = 1+index/per_slot, op = index%per_slot;
                    unsigned ahead = 2-(i-98)%8;
                    unsigned reg, value;
                    if (mode == SENSITIVITY) {
                        reg = 0xb4+ch;
                        value = 192 + 16*((op+slot)%4) + (op*3+slot)%8;
                        gmdj_ym2612_preview_sensitivity(ym, port, reg, value, slot, ahead);
                    } else if (mode == ROUTE) {
                        /* All ordered algorithm pairs. Change feedback too. */
                        unsigned algorithm = (op & 1) ? (op/2)%8 : op/16;
                        reg = 0xb0+ch;
                        value = 8*((algorithm+slot+(op&1))%8)+algorithm;
                        gmdj_ym2612_preview_route(ym, port, reg, value, slot, ahead);
                    } else {
                        reg = 0x30+4*op+ch;
                        value = 16*((slot+op)%8)+(3*slot+op)%16;
                        gmdj_ym2612_preview_mul(ym, port, reg, value, slot, ahead);
                    }
                    if (!ahead) gmdj_ym2612_write(ym, port, reg, value);
                }
                gmdj_ym2612_step(ym, channels, &left, &right);
                if (i+shift >= 90)
                    hash = (hash ^ (uint16_t)(channels[lane]/32)) * 16777619u;
            }
            CHECK(hash == expected[mode][lane]);
        }
    }
    free(memory);
    return 1;
}

/* GX Nuked ch_out after live AR, D1, D2 or RR edits. Every register
 * position, write slot and phase of the /3 pulse. See FIDELITY.md. */
static int check_discrete_envelope_edits(int burst) {
    static const uint32_t single[4][6] = {
        {0x37fd5084,0x5b8d9785,0x81ff3708,0x287435cd,0xb3be7770,0x59f72445},
        {0xabe946a9,0xc6a21bd7,0x047107cf,0xe879192f,0xb40a583f,0xaa7ab01a},
        {0xc2091046,0x2cf9bac3,0xfe0ecc6d,0x4d109453,0x6f30dfc5,0x3f37ca7e},
        {0x6ef18f92,0x4fe8c83d,0x23d520e8,0xa2023691,0x99460db4,0xa5cc5d85}
    };
    static const uint32_t repeated[4][6] = {
        {0x2440c2ff,0x08a52f25,0xecab8142,0xa738c0bd,0x5df5cb3a,0x5d478255},
        {0x0199791c,0xabcb9067,0x9305f3e5,0xf541f087,0x73dda31d,0xd1abc986},
        {0xd3cef210,0x5833b652,0x408cacdb,0x5437e2ca,0x482dd173,0x7cebb75f},
        {0x992ef033,0x24ca04a5,0xad5000ac,0x9564b181,0x36ecb6c0,0x7dbc833d}
    };
    const uint32_t (*expected)[6] = burst ? repeated : single;
    static const uint8_t initial[] = {25,26,26,15}, change[] = {15,2,2,1};
    static const uint8_t mask[] = {0x10,0x40,0x20,0x80};
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    for (unsigned mode = 0; mode < 4; ++mode) {
        for (unsigned lane = 0; lane < 6; ++lane) {
            unsigned port = lane/3, ch = lane%3, key = 4*port+ch;
            unsigned shift = 2+(lane == 0);
            uint32_t hash = 2166136261u;
            gmdj_ym2612_reset_discrete_bus(ym);
            for (unsigned pos = 0; pos < 4; ++pos) {
                unsigned op = 4*pos+ch;
                gmdj_ym2612_write(ym, port, 0x30+op, pos+1);
                gmdj_ym2612_write(ym, port, 0x40+op, 4*pos+6);
                gmdj_ym2612_write(ym, port, 0x50+op, mode == 0 ? 25 : 31);
                gmdj_ym2612_write(ym, port, 0x60+op, mode == 1 ? 26 : 0);
                gmdj_ym2612_write(ym, port, 0x70+op, mode == 2 ? 26 : 0);
                gmdj_ym2612_write(ym, port, 0x80+op, mode == 1 ? 255 : 15);
            }
            gmdj_ym2612_write(ym, port, 0xb0+ch, 7);
            gmdj_ym2612_write(ym, port, 0xa4+ch, 0x23);
            gmdj_ym2612_write(ym, port, 0xa0+ch, 0x84);
            for (unsigned i = 1; i+shift < 64+192*288; ++i) {
                if (i >= 64) {
                    unsigned n = (i-64)/192, tick = (i-64)%192, pos = (n/3)%4;
                    unsigned reg = 0x50+16*mode+4*pos+ch;
                    unsigned edit = 18+n%3;
                    if (!tick) gmdj_ym2612_write(ym, 0, 0x28, key | mask[pos]);
                    if (tick == (mode == 3 ? 8u : 36u)) gmdj_ym2612_write(ym, 0, 0x28, key);
                    for (unsigned j = 0; j < (burst ? 3u : 1u); ++j) {
                        unsigned at = edit + 4*j;
                        if (tick+2 >= at && tick <= at)
                            gmdj_ym2612_scan_envelope(ym, port, reg,
                                j == 1 ? initial[mode] : change[mode], 1+n/12, at-tick);
                    }
                    if (tick >= 44 && tick <= 46)
                        gmdj_ym2612_scan_envelope(ym, port, reg, initial[mode], 4, 46-tick);
                }
                gmdj_ym2612_step(ym, channels, &left, &right);
                if (i+shift >= 60)
                    hash = (hash ^ (uint16_t)(channels[lane]/32)) * 16777619u;
            }
            CHECK(hash == expected[mode][lane]);
        }
    }
    free(memory);
    return 1;
}

static int test_discrete_envelope_edits(void) {
    return check_discrete_envelope_edits(0) && check_discrete_envelope_edits(1);
}

static int test_key_edges_and_envelope(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t i;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x50, 0x1f); /* op 1 fast attack */
    gmdj_ym2612_write(ym, 0, 0x80, 0x0f); /* op 1 fastest release */
    gmdj_ym2612_write(ym, 0, 0x28, 0x10); /* channel 1, op 1 key on */
    for (i = 0; i < 12u; ++i) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].key_on == 1u);
    CHECK(state.channels[0].operators[0].envelope < 1023u);

    gmdj_ym2612_write(ym, 0, 0x28, 0x00);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].key_on == 0u);
    CHECK(state.channels[0].operators[0].envelope_state == GMDJ_YM2612_RELEASE);
    free(memory);
    return 1;
}

static int test_pan_and_dac(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 1, 0xb6, 0x80); /* channel 6 left only */
    gmdj_ym2612_write(ym, 0, 0x2a, 0xff);
    gmdj_ym2612_write(ym, 0, 0x2b, 0x80);
    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);

    CHECK(state.dac_enabled == 1u);
    CHECK(state.dac_data == 0xffu);
    CHECK(channels[5] == (127 << 6));
    CHECK(left == channels[5] + 6 * 128);
    CHECK(right == 6 * 128);
    free(memory);
    return 1;
}

static int test_f6_runs_behind_dac(void) {
    /* F6 should emerge on the same phase and feedback trajectory as an
     * identical synth which never switched its output to the DAC. */
    void *a, *b;
    gmdj_ym2612 *fm = new_ym(&a), *dac = new_ym(&b);
    int32_t ref[6], out[6], left, right;
    CHECK(fm && dac);
    for (unsigned discrete = 0; discrete < 2; ++discrete) {
        for (unsigned i = 0; i < 2; ++i) {
            gmdj_ym2612 *chip = i ? dac : fm;
            if (discrete) gmdj_ym2612_reset_discrete_bus(chip);
            gmdj_ym2612_write(chip, 1, 0xb6, 0xc0);
            gmdj_ym2612_write(chip, 1, 0xb2, 0x27); /* op 1 carrier, feedback 4 */
            gmdj_ym2612_write(chip, 1, 0x32, 1);
            gmdj_ym2612_write(chip, 1, 0x52, 31);
            gmdj_ym2612_write(chip, 1, 0xa6, 0x22);
            gmdj_ym2612_write(chip, 1, 0xa2, 0x69);
            gmdj_ym2612_write(chip, 0, 0x28, 0x16);
        }
        int audible = 0;
        for (unsigned n = 0; n < 400; ++n) {
            if (n == 32) {
                gmdj_ym2612_write(dac, 0, 0x2a, 0xf8);
                gmdj_ym2612_write(dac, 0, 0x2b, 0x80);
            }
            if (n == 291) gmdj_ym2612_write(dac, 0, 0x2b, 0);
            gmdj_ym2612_step(fm, ref, &left, &right);
            gmdj_ym2612_step(dac, out, &left, &right);
            CHECK(out[5] == (n >= 32 && n < 291 ? 120 * 64 : ref[5]));
            if (n >= 291 && ref[5]) audible = 1;
        }
        CHECK(audible);
    }
    free(a);
    free(b);
    return 1;
}

static int test_six_channel_addressing(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    uint8_t port;
    uint8_t local;
    CHECK(ym != NULL);

    for (port = 0; port < 2u; ++port) {
        for (local = 0; local < 3u; ++local) {
            uint8_t value = (uint8_t)(0xc0u | (port * 3u + local));
            gmdj_ym2612_write(ym, port, (uint8_t)(0xb4u + local), value);
        }
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].fms == 0u);
    CHECK(state.channels[1].fms == 1u);
    CHECK(state.channels[2].fms == 2u);
    CHECK(state.channels[3].fms == 3u);
    CHECK(state.channels[4].fms == 4u);
    CHECK(state.channels[5].fms == 5u);
    free(memory);
    return 1;
}

static int test_shared_frequency_latch(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    CHECK(ym != NULL);

    /* A4-A6 select one shared high latch for the following A0-A2 write. */
    gmdj_ym2612_write(ym, 0, 0xa5, 0x1bu);
    gmdj_ym2612_write(ym, 0, 0xa0, 0x45u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].frequency_number == 0x345u);
    CHECK(state.channels[0].block == 3u);
    /* Interleave the banks: F4 receives a low byte without a fresh high
     * byte of its own. The discrete read-ahead and commit must agree. */
    for (unsigned discrete = 0; discrete < 2; ++discrete) {
        if (discrete) gmdj_ym2612_reset_discrete_bus(ym);
        else gmdj_ym2612_reset(ym);
        gmdj_ym2612_write(ym, 1, 0x30, 1);
        gmdj_ym2612_write(ym, 1, 0xa4, 0x23);
        gmdj_ym2612_write(ym, 0, 0xa6, 0x1b);
        gmdj_ym2612_write(ym, 0, 0xac, 0x09);
        gmdj_ym2612_preview_pitch(ym, 1, 0xa0, 0xc3, 3, 1);
        int32_t channels[6], left, right;
        gmdj_ym2612_step(ym, channels, &left, &right);
        gmdj_ym2612_get_state(ym, &state);
        CHECK(state.channels[3].operators[0].phase == (discrete ? (0x3c3u << 14) : 0));
        gmdj_ym2612_write(ym, 1, 0xa0, 0xc3);
        gmdj_ym2612_write(ym, 1, 0xa5, 0x12);
        gmdj_ym2612_write(ym, 0, 0xa1, 0x84);
        gmdj_ym2612_get_state(ym, &state);
        CHECK(state.channels[3].block == (discrete ? 3 : 4));
        CHECK(state.channels[3].frequency_number == 0x3c3);
        CHECK(state.channels[1].block == (discrete ? 2 : 3));
        CHECK(state.channels[1].frequency_number == (discrete ? 0x284 : 0x384));

        /* PAL W change during pitched PERC: bank 1 AC replaces bank
         * 0 AE, but only bank 0 A8 commits to logical operator 3. */
        gmdj_ym2612_write(ym, 0, 0x27, 0x40);
        gmdj_ym2612_write(ym, 0, 0x36, 1);
        gmdj_ym2612_write(ym, 0, 0xae, 0x1c);
        gmdj_ym2612_write(ym, 1, 0xac, 0x1b);
        gmdj_ym2612_write(ym, 0, 0xa8, 0xce);
        gmdj_ym2612_write(ym, 1, 0xa8, 0x13);
        gmdj_ym2612_get_state(ym, &state);
        CHECK(state.channels[2].operators[2].phase_increment ==
              ((discrete ? 0x3ceu : 0x4ceu) << 14));
    }
    free(memory);
    return 1;
}

static int test_channel_three_special_mode(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x32, 1u);
    gmdj_ym2612_write(ym, 0, 0x36, 1u);
    gmdj_ym2612_write(ym, 0, 0x3a, 1u);
    gmdj_ym2612_write(ym, 0, 0x3e, 1u);
    gmdj_ym2612_write(ym, 0, 0xa6, 0x10u);
    gmdj_ym2612_write(ym, 0, 0xa2, 0x44u);
    gmdj_ym2612_write(ym, 0, 0xad, 0x08u);
    gmdj_ym2612_write(ym, 0, 0xa9, 0x11u);
    gmdj_ym2612_write(ym, 0, 0xac, 0x10u);
    gmdj_ym2612_write(ym, 0, 0xa8, 0x22u);
    gmdj_ym2612_write(ym, 0, 0xae, 0x18u);
    gmdj_ym2612_write(ym, 0, 0xaa, 0x33u);
    gmdj_ym2612_write(ym, 0, 0x27, 0x40u);
    gmdj_ym2612_get_state(ym, &state);

    CHECK(state.channels[2].operators[0].phase_increment == (0x11u << 12));
    CHECK(state.channels[2].operators[1].phase_increment == (0x33u << 14));
    CHECK(state.channels[2].operators[2].phase_increment == (0x22u << 13));
    CHECK(state.channels[2].operators[3].phase_increment == (0x44u << 13));
    free(memory);
    return 1;
}

static int test_lfo_and_timers(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x22, 0x0fu);
    for (index = 0; index < 5u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.lfo_phase == 1u);
    gmdj_ym2612_write(ym, 0, 0x22, 0u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.lfo_phase == 0u);

    gmdj_ym2612_write(ym, 0, 0x24, 0xffu);
    gmdj_ym2612_write(ym, 0, 0x25, 2u);
    gmdj_ym2612_write(ym, 0, 0x27, 0x05u);
    gmdj_ym2612_step(ym, channels, &left, &right);
    CHECK((gmdj_ym2612_status(ym) & 1u) == 0u);
    gmdj_ym2612_step(ym, channels, &left, &right);
    CHECK((gmdj_ym2612_status(ym) & 1u) != 0u);
    gmdj_ym2612_write(ym, 0, 0x27, 0x14u);
    CHECK((gmdj_ym2612_status(ym) & 1u) == 0u);

    gmdj_ym2612_write(ym, 0, 0x26, 0xffu);
    gmdj_ym2612_write(ym, 0, 0x27, 0x0au);
    for (index = 0; index < 16u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    CHECK((gmdj_ym2612_status(ym) & 2u) != 0u);
    free(memory);
    return 1;
}

static int test_enabled_lfo_rate_change_preserves_elapsed_time(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x22u, 0x08u);
    for (index = 0u; index < 100u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.lfo_phase == 0u);
    gmdj_ym2612_write(ym, 0, 0x22u, 0x0fu);
    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.lfo_phase == 1u);
    free(memory);
    return 1;
}

static int test_bitwise_lfo_phase_modulation(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x30, 0x01u); /* op 1, multiplier 1 */
    gmdj_ym2612_write(ym, 0, 0xa4, 0x24u); /* block 4, F-number 0x400 */
    gmdj_ym2612_write(ym, 0, 0xa0, 0x00u);
    gmdj_ym2612_write(ym, 0, 0xb4, 0x07u); /* FMS 7 */
    gmdj_ym2612_write(ym, 0, 0x22, 0x0fu); /* fastest global LFO */

    for (index = 0; index < 40u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.lfo_phase == 8u);
    CHECK(state.channels[0].operators[0].phase == 0x50000000u);

    /* PM phase 2 adds 32 to the doubled F-number before block scaling. */
    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].phase == 0x52080000u);
    free(memory);
    return 1;
}

static int test_special_mode_lfo_rounds_fnum_bits_independently(void) {
    static const uint8_t offsets[4] = {0u, 8u, 4u, 12u};
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state before;
    gmdj_ym2612_state after;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    for (index = 0u; index < 4u; ++index) {
        gmdj_ym2612_write(ym, 0, (uint8_t)(0x32u + offsets[index]),
                          (uint8_t)(index + 1u));
    }
    gmdj_ym2612_write(ym, 0, 0xa6u, 0x1bu);
    gmdj_ym2612_write(ym, 0, 0xa2u, 0x8eu);
    gmdj_ym2612_write(ym, 0, 0xacu, 0x13u);
    gmdj_ym2612_write(ym, 0, 0xa8u, 0x40u);
    gmdj_ym2612_write(ym, 0, 0xadu, 0x1bu);
    gmdj_ym2612_write(ym, 0, 0xa9u, 0xa0u);
    gmdj_ym2612_write(ym, 0, 0xaeu, 0x23u);
    gmdj_ym2612_write(ym, 0, 0xaau, 0xf0u);
    gmdj_ym2612_write(ym, 0, 0x27u, 0x40u);
    gmdj_ym2612_write(ym, 0, 0xb6u, 0x03u);
    gmdj_ym2612_write(ym, 0, 0x22u, 0x0fu);

    for (index = 0u; index < 120u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &before);
    CHECK(before.lfo_phase == 24u);
    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &after);
    /* FMS 3 / PM level 6 adds ten quanta to special F-number $3F0.
     * Shifting the assembled seven-bit value would incorrectly add eleven. */
    CHECK(after.channels[2].operators[1].phase -
          before.channels[2].operators[1].phase == 0x03f50000u);
    free(memory);
    return 1;
}

static int test_key_code_detune_table(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    uint32_t base = 0x400u << 15;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x30, 0x11u);
    gmdj_ym2612_write(ym, 0, 0xa4, 0x24u);
    gmdj_ym2612_write(ym, 0, 0xa0, 0x00u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].phase_increment == base + (3u << 12));

    gmdj_ym2612_write(ym, 0, 0x30, 0x51u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].phase_increment == base - (3u << 12));
    free(memory);
    return 1;
}

static int test_mid_note_rate_write_uses_full_key_code_threshold(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    CHECK(ym != NULL);

    /* Block 3 / F-number $200 has key code 12. A two-bit F-number shortcut
     * incorrectly produces 13 in this threshold region. */
    gmdj_ym2612_write(ym, 0, 0xa4u, 0x1au);
    gmdj_ym2612_write(ym, 0, 0xa0u, 0x00u);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x80u);
    gmdj_ym2612_write(ym, 0, 0x5cu, 0xc5u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[3].effective_rate == 22u);
    free(memory);
    return 1;
}

static int test_decay_transition_keeps_overshoot_and_sl_write_is_immediate(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x5cu, 0xdfu);
    gmdj_ym2612_write(ym, 0, 0x6cu, 0x01u);
    gmdj_ym2612_write(ym, 0, 0x8cu, 0x1fu);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x80u);
    for (index = 0u; index < 65536u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
        gmdj_ym2612_get_state(ym, &state);
        if (state.channels[0].operators[3].envelope == 1u) {
            break;
        }
    }
    CHECK(index < 65536u);
    gmdj_ym2612_write(ym, 0, 0x6cu, 0x1fu);
    for (index = 0u; index < 1024u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
        gmdj_ym2612_get_state(ym, &state);
        if (state.channels[0].operators[3].envelope_state ==
            GMDJ_YM2612_SUSTAIN) {
            break;
        }
    }
    CHECK(index < 1024u);
    CHECK(state.channels[0].operators[3].envelope > 32u);

    gmdj_ym2612_write(ym, 0, 0x28u, 0x00u);
    gmdj_ym2612_write(ym, 0, 0x8cu, 0x8fu);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x80u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[3].envelope_state == GMDJ_YM2612_DECAY);
    gmdj_ym2612_write(ym, 0, 0x8cu, 0x0fu);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[3].envelope_state == GMDJ_YM2612_SUSTAIN);
    free(memory);
    return 1;
}

static int test_slow_attack_enters_sustain_directly_at_zero_level(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x5cu, 0x59u);
    gmdj_ym2612_write(ym, 0, 0x8cu, 0x0fu);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x80u);
    for (index = 0u; index < 65536u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
        gmdj_ym2612_get_state(ym, &state);
        if (state.channels[0].operators[3].envelope_state !=
            GMDJ_YM2612_ATTACK) {
            break;
        }
    }
    CHECK(index < 65536u);
    CHECK(state.channels[0].operators[3].envelope == 0u);
    CHECK(state.channels[0].operators[3].envelope_state ==
          GMDJ_YM2612_SUSTAIN);
    free(memory);
    return 1;
}

static int test_attack_rate_boundary_and_live_blocking(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    /* Block 7 / F-number $7FF gives key code 31. AR 15 therefore has
     * effective rate 61 and must use increment 8, not the instant row. */
    gmdj_ym2612_write(ym, 0, 0xa4u, 0x3fu);
    gmdj_ym2612_write(ym, 0, 0xa0u, 0xffu);
    gmdj_ym2612_write(ym, 0, 0x5cu, 0xcfu);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x80u);
    for (index = 0u; index < 3u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[3].effective_rate == 61u);
    CHECK(state.channels[0].operators[3].envelope == 511u);
    CHECK(state.channels[0].operators[3].envelope_state == GMDJ_YM2612_ATTACK);

    /* Crossing to an effective rate of 62 via a live write blocks the
     * in-progress attack. Only a subsequent key-on may make it instant. */
    gmdj_ym2612_write(ym, 0, 0x28u, 0x00u);
    gmdj_ym2612_reset(ym);
    gmdj_ym2612_write(ym, 0, 0xa4u, 0x3cu);
    gmdj_ym2612_write(ym, 0, 0xa0u, 0x00u);
    gmdj_ym2612_write(ym, 0, 0x5cu, 0xc1u);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x80u);
    gmdj_ym2612_write(ym, 0, 0x5cu, 0xd0u);
    for (index = 0u; index < 96u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[3].effective_rate == 62u);
    CHECK(state.channels[0].operators[3].envelope == 1023u);
    CHECK(state.channels[0].operators[3].envelope_state == GMDJ_YM2612_ATTACK);
    free(memory);
    return 1;
}

static int test_envelope_counter_wrap_skips_zero(void) {
    void *memory = malloc(gmdj_ym2612_size());
    gmdj_ym2612 *ym = gmdj_ym2612_init(memory, gmdj_ym2612_size());
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t sample;
    CHECK(memory != NULL);
    CHECK(ym != NULL);
    for (sample = 0u; sample < 4096u * 3u; ++sample) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.envelope_counter == 1u);
    free(memory);
    return 1;
}

static int test_ssg_envelope_hold_and_alternate(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x50, 0x1fu);
    gmdj_ym2612_write(ym, 0, 0x60, 0x1fu);
    gmdj_ym2612_write(ym, 0, 0x80, 0xffu);
    gmdj_ym2612_write(ym, 0, 0x90, 0x0bu);
    gmdj_ym2612_write(ym, 0, 0x28, 0x10u);
    for (index = 0; index < 1000u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].ssg_holding == 1u);
    CHECK(state.channels[0].operators[0].ssg_inverted == 1u);
    CHECK(state.channels[0].operators[0].effective_envelope == 0u);

    gmdj_ym2612_write(ym, 0, 0x28, 0u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].ssg_holding == 0u);
    CHECK(state.channels[0].operators[0].envelope_state == GMDJ_YM2612_RELEASE);
    free(memory);
    return 1;
}

static int test_ssg_envelope_silent_hold(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x50, 0x1fu);
    gmdj_ym2612_write(ym, 0, 0x60, 0x1fu);
    gmdj_ym2612_write(ym, 0, 0x80, 0xffu);
    gmdj_ym2612_write(ym, 0, 0x90, 0x09u);
    gmdj_ym2612_write(ym, 0, 0x28, 0x10u);
    for (index = 0; index < 1000u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].ssg_holding == 1u);
    CHECK(state.channels[0].operators[0].ssg_inverted == 0u);
    CHECK(state.channels[0].operators[0].effective_envelope == 1023u);
    free(memory);
    return 1;
}

static int test_ssg_slow_attack_transitions_before_each_sample(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x50u, 0x06u);
    gmdj_ym2612_write(ym, 0, 0x60u, 0x07u);
    gmdj_ym2612_write(ym, 0, 0x70u, 0x05u);
    gmdj_ym2612_write(ym, 0, 0x80u, 0xffu);
    gmdj_ym2612_write(ym, 0, 0x90u, 0x0au);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x10u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].envelope == 1023u);
    CHECK(state.channels[0].operators[0].ssg_inverted == 0u);

    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].ssg_inverted == 1u);
    CHECK(state.channels[0].operators[0].envelope_state ==
          GMDJ_YM2612_ATTACK);
    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].ssg_inverted == 0u);

    /* HOLD is only effective after attack. It must not freeze a slow attack
     * merely because its initial attenuation is above the SSG threshold. */
    gmdj_ym2612_write(ym, 0, 0x28u, 0x00u);
    gmdj_ym2612_write(ym, 0, 0x90u, 0x0bu);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x10u);
    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].ssg_holding == 0u);
    CHECK(state.channels[0].operators[0].envelope_state ==
          GMDJ_YM2612_ATTACK);
    free(memory);
    return 1;
}

static int test_ssg_key_off_converts_inverted_attenuation(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x50u, 0x1fu);
    gmdj_ym2612_write(ym, 0, 0x80u, 0xffu);
    gmdj_ym2612_write(ym, 0, 0x90u, 0x0cu);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x10u);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x00u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[0].envelope == 1023u);
    CHECK(state.channels[0].operators[0].envelope_state == GMDJ_YM2612_OFF);
    CHECK(state.channels[0].operators[0].ssg_inverted == 0u);
    free(memory);
    return 1;
}

static int test_ssg_shape_write_cannot_invert_silent_off_state(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x5cu, 0x5fu);
    gmdj_ym2612_write(ym, 0, 0x8cu, 0xffu);
    gmdj_ym2612_write(ym, 0, 0x9cu, 0x08u);
    gmdj_ym2612_write(ym, 0, 0x28u, 0xf0u);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x00u);
    /* A shape rewrite can set the inversion latch while release is active.
     * OFF nevertheless always means maximum attenuation. */
    gmdj_ym2612_write(ym, 0, 0x9cu, 0x0cu);
    for (index = 0u; index < 16384u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
    }
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[3].envelope_state == GMDJ_YM2612_OFF);
    CHECK(state.channels[0].operators[3].effective_envelope == 1023u);
    free(memory);
    return 1;
}

static int test_ssg_shape_write_preserves_raw_inversion_latch(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    size_t index;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x5cu, 0xdfu);
    gmdj_ym2612_write(ym, 0, 0x6cu, 0x1fu);
    gmdj_ym2612_write(ym, 0, 0x7cu, 0x1fu);
    gmdj_ym2612_write(ym, 0, 0x8cu, 0xffu);
    gmdj_ym2612_write(ym, 0, 0x9cu, 0x0au);
    gmdj_ym2612_write(ym, 0, 0x28u, 0x80u);
    for (index = 0u; index < 4096u; ++index) {
        gmdj_ym2612_step(ym, channels, &left, &right);
        gmdj_ym2612_get_state(ym, &state);
        if (state.channels[0].operators[3].ssg_inverted != 0u) {
            break;
        }
    }
    CHECK(index < 4096u);
    gmdj_ym2612_write(ym, 0, 0x9cu, 0x08u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[3].ssg_inverted == 1u);
    gmdj_ym2612_write(ym, 0, 0x9cu, 0x0cu);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[0].operators[3].ssg_inverted == 0u);
    free(memory);
    return 1;
}

static int test_csm_releases_ssg_at_audible_level(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    for (unsigned shape = 8; shape <= 15; ++shape) {
        gmdj_ym2612_reset(ym);
        gmdj_ym2612_write(ym, 0, 0x5e, 31u);
        gmdj_ym2612_write(ym, 0, 0x9e, (uint8_t)shape);
        gmdj_ym2612_write(ym, 0, 0x24, 0xffu);
        gmdj_ym2612_write(ym, 0, 0x25, 0u); /* gamma FF: period four */
        gmdj_ym2612_write(ym, 0, 0x27, 0x81u);
        for (int i = 0; i < 4; ++i) gmdj_ym2612_step(ym, channels, &left, &right);
        gmdj_ym2612_get_state(ym, &state);
        CHECK(state.channels[2].operators[3].envelope_state != GMDJ_YM2612_OFF);
        gmdj_ym2612_step(ym, channels, &left, &right);
        gmdj_ym2612_get_state(ym, &state);
        CHECK(state.channels[2].operators[3].envelope_state ==
              (shape >= 12 ? GMDJ_YM2612_OFF : GMDJ_YM2612_RELEASE));
    }
    free(memory);
    return 1;
}

static int test_csm_level_and_manual_key(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    gmdj_ym2612_operator_state *op = &state.channels[2].operators[3];
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    gmdj_ym2612_write(ym, 0, 0x5e, 31);
    gmdj_ym2612_write(ym, 0, 0x4e, 32);
    gmdj_ym2612_write(ym, 0, 0x9e, 12);
    gmdj_ym2612_write(ym, 0, 0x24, 255);
    gmdj_ym2612_write(ym, 0, 0x27, 0xc1); /* Special, not CSM */
    gmdj_ym2612_get_state(ym, &state);
    CHECK(op->envelope_state == GMDJ_YM2612_OFF);
    gmdj_ym2612_write(ym, 0, 0x27, 0);
    gmdj_ym2612_write(ym, 0, 0x27, 0x81);
    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_write(ym, 0, 0x4e, 63);
    gmdj_ym2612_write(ym, 0, 0x27, 0x81); /* No new load edge */
    gmdj_ym2612_get_state(ym, &state);
    CHECK(op->total_level == 63 && op->envelope == 256);
    CHECK(op->envelope_state == GMDJ_YM2612_RELEASE);
    for (int i = 0; i < 3; ++i) gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(op->envelope == 504 && op->effective_envelope == 8);
    gmdj_ym2612_write(ym, 0, 0x27, 0x40);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(op->envelope_state == GMDJ_YM2612_RELEASE && op->envelope == 8);

    gmdj_ym2612_write(ym, 0, 0xa6, 34);
    gmdj_ym2612_write(ym, 0, 0xa2, 132);
    gmdj_ym2612_write(ym, 0, 0x28, 0x82);
    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_write(ym, 0, 0x27, 0x81);
    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(op->key_on && op->phase != 0 && op->phase == 2 * op->phase_increment);
    CHECK(op->envelope == 504 && op->envelope_state != GMDJ_YM2612_RELEASE);
    free(memory);
    return 1;
}

static int test_buffered_csm_transitions(void) {
    /* GX Nuked ch_out F3, four exposed carriers. Both mode edges move
     * together through the 24 slots. The first column is the final
     * slot of each interval; the others are scans 163 through 169. */
    static const int expected[][8] = {
        { 1, 62,  -36,  0, 20, 41, 17, 23},
        { 2, 62,  -36, -7,  0, 20, 11, 17},
        { 8, 62, -146, -7,  0, 20, 15, 17},
        {14, 62, -158, -7,  0, 20, 22, 17},
        {20, 62,   32, -7,  0, 20, 31, 17},
        {24, 62,   62, -7,  0, 20, 41, 17}
    };
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    for (int slot = 1, row = 0; slot <= 24; ++slot) {
        if (slot > expected[row][0]) ++row;
        gmdj_ym2612_reset_discrete_bus(ym);
        gmdj_ym2612_write(ym, 0, 0xb2, 7);
        gmdj_ym2612_write(ym, 0, 0xb6, 0xc0);
        for (unsigned i = 0; i < 4; ++i) {
            gmdj_ym2612_write(ym, 0, 0x32 + 4*i, i+1);
            gmdj_ym2612_write(ym, 0, 0x42 + 4*i, 8 + 4*i);
            gmdj_ym2612_write(ym, 0, 0x52 + 4*i, 31);
        }
        gmdj_ym2612_write(ym, 0, 0xa6, 0x22);
        gmdj_ym2612_write(ym, 0, 0xa2, 0x80);
        gmdj_ym2612_write(ym, 0, 0xac, 0x22);
        for (unsigned reg = 0xa8; reg <= 0xaa; ++reg)
            gmdj_ym2612_write(ym, 0, reg, 0x80);
        gmdj_ym2612_write(ym, 0, 0x24, 0xff); /* period four */
        gmdj_ym2612_write(ym, 0, 0x27, 0x40);
        for (unsigned scan = 1; scan <= 169; ++scan) {
            /* Manual keys at slot 1 of scans 112 and 153 reach
             * the synthesis pipeline two scans later. */
            if (scan == 114) gmdj_ym2612_write(ym, 0, 0x28, 0xf2);
            if (scan == 155) gmdj_ym2612_write(ym, 0, 0x28, 2);
            if (scan >= 163 && scan <= 165) gmdj_ym2612_scan_mode(ym, 0x81, slot, 165-scan);
            if (scan >= 167) gmdj_ym2612_scan_mode(ym, 0x50, slot, 169-scan);
            gmdj_ym2612_step(ym, channels, &left, &right);
            if (scan >= 163) CHECK(channels[2] == 32 * expected[row][scan-162]);
        }
    }
    free(memory);
    return 1;
}

/* GX Nuked ch_out for manual F3 masks on either side of Timer A.
 * The timer starts on scan 65 and reloads on scan 97. Modes 0-4
 * edit TL or the active EG rate twice on each side of the manual
 * edge. Mode 5 holds rates steady and varies the initial attack. */
static uint32_t csm_trial(gmdj_ym2612 *ym, uint32_t hash, unsigned pos, unsigned slot,
                          int on, int off, unsigned ar, unsigned mode) {
    static const uint8_t values[][2] = {{24,8},{22,31},{23,0},{26,0},{246,255}};
    static const uint8_t mask[] = {0x10,0x40,0x20,0x80};
    static const int delta[] = {-5,-2,2,6};
    int32_t channels[6], left, right;
    unsigned reg = 0x42 + 16*mode + 4*pos;
    gmdj_ym2612_reset_discrete_bus(ym);
    for (unsigned i = 0; i < 4; ++i) {
        gmdj_ym2612_write(ym, 0, 0x32+4*i, 1+i);
        gmdj_ym2612_write(ym, 0, 0x42+4*i, i == pos ? 8 : 127);
        gmdj_ym2612_write(ym, 0, 0x52+4*i, ar);
        gmdj_ym2612_write(ym, 0, 0x82+4*i, mode == 3 ? 15 : 255);
    }
    gmdj_ym2612_write(ym, 0, 0xb2, 7);
    gmdj_ym2612_write(ym, 0, 0xb6, 0xc0);
    gmdj_ym2612_write(ym, 0, 0xa6, 34);
    gmdj_ym2612_write(ym, 0, 0xa2, 132);
    gmdj_ym2612_write(ym, 0, 0xac, 34);
    for (unsigned a = 0xa8; a <= 0xaa; ++a)
        gmdj_ym2612_write(ym, 0, a, 132);
    gmdj_ym2612_write(ym, 0, 0x24, 248);
    gmdj_ym2612_write(ym, 0, 0x27, 0x40);
    for (int scan = 1; scan+2 < 192; ++scan) {
        if (scan >= 62 && scan <= 64)
            gmdj_ym2612_scan_mode(ym, 0x81, 12, 64-scan);
        if (scan == on) gmdj_ym2612_write(ym, 0, 0x28, 2 | mask[pos]);
        if (scan == off) gmdj_ym2612_write(ym, 0, 0x28, 2);
        for (unsigned edit = 0; mode < 5 && edit < 4; ++edit) {
            int ahead = (mode == 4 ? off : on) + delta[edit] - scan;
            if (ahead < 0 || ahead > 2) continue;
            uint8_t value = values[mode][edit & 1u];
            if (!mode) {
                gmdj_ym2612_preview_tl(ym, 0, reg, value, slot, ahead);
                if (!ahead) gmdj_ym2612_write(ym, 0, reg, value);
            } else gmdj_ym2612_scan_envelope(ym, 0, reg, value, slot, ahead);
        }
        gmdj_ym2612_step(ym, channels, &left, &right);
        if (scan+2 >= 52)
            hash = (hash ^ (uint16_t)(channels[2]/32)) * 16777619u;
    }
    return hash;
}

/* Timer A keys F3 while algorithm and feedback change mid-scan.
 * Observe all carriers, not just the operator receiving the edit. */
static uint32_t csm_route_trial(gmdj_ym2612 *ym, uint32_t hash,
                                unsigned alg, unsigned slot, unsigned mode) {
    int32_t channels[6], left, right;
    gmdj_ym2612_reset_discrete_bus(ym);
    for (unsigned i = 0; i < 4; ++i) {
        gmdj_ym2612_write(ym, 0, 0x32+4*i, i+1);
        gmdj_ym2612_write(ym, 0, 0x42+4*i, 6+4*i);
        gmdj_ym2612_write(ym, 0, 0x52+4*i, 31);
        gmdj_ym2612_write(ym, 0, 0x82+4*i, 255);
    }
    gmdj_ym2612_write(ym, 0, 0xb2, 0x30 | alg);
    gmdj_ym2612_write(ym, 0, 0xb6, 0xc0);
    gmdj_ym2612_write(ym, 0, 0xa6, 34);
    gmdj_ym2612_write(ym, 0, 0xa2, 132);
    gmdj_ym2612_write(ym, 0, 0xac, 34);
    for (unsigned a = 0xa8; a <= 0xaa; ++a)
        gmdj_ym2612_write(ym, 0, a, 132);
    gmdj_ym2612_write(ym, 0, 0x24, 248);
    gmdj_ym2612_write(ym, 0, 0x27, 0x40);
    for (unsigned scan = 1; scan+2 < 192; ++scan) {
        if (scan >= 62 && scan <= 64)
            gmdj_ym2612_scan_mode(ym, 0x81, 12, 64-scan);
        if (scan >= 94 && scan < 158 && (scan-94)%8 <= 2) {
            unsigned edit = (scan-94)/8;
            unsigned ahead = 2 - (scan-94)%8;
            unsigned feedback = mode == 0 ? 6 : edit;
            unsigned algorithm = mode == 1 ? alg : (alg+edit+1) & 7;
            uint8_t value = (feedback << 3) | algorithm;
            gmdj_ym2612_preview_route(ym, 0, 0xb2, value, slot, ahead);
            if (!ahead) gmdj_ym2612_write(ym, 0, 0xb2, value);
        }
        gmdj_ym2612_step(ym, channels, &left, &right);
        if (scan+2 >= 52)
            hash = (hash ^ (uint16_t)(channels[2]/32)) * 16777619u;
    }
    return hash;
}

/* GX Nuked ch_out signatures, scans [52,192). Rows: algorithm only,
 * feedback only, then both. Columns: starting algorithm. See FIDELITY.md. */
static int test_csm_route_edits(void) {
    static const uint32_t expected[3][8] = {
        {0x0d207d76u, 0xd454e704u, 0xd7db2cf1u, 0xb9d6dfe1u,
         0x1244f9edu, 0xf43d1e3au, 0xc6572425u, 0xfeb748a5u},
        {0x00bd9fa9u, 0xd9c7aea9u, 0x38e6cd81u, 0x53019258u,
         0x6fd97fc8u, 0x005cc18cu, 0x5f80f616u, 0x748f2dc6u},
        {0x5393a0c4u, 0x5bce81ecu, 0xeab9a4b6u, 0x62e858deu,
         0xe831f9a8u, 0x879a062fu, 0xf30b4bedu, 0x3c5f03b0u}
    };
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    CHECK(ym != NULL);
    for (unsigned mode = 0; mode < 3; ++mode) {
        for (unsigned alg = 0; alg < 8; ++alg) {
            uint32_t hash = 2166136261u;
            for (unsigned slot = 1; slot <= 24; ++slot)
                hash = csm_route_trial(ym, hash, alg, slot, mode);
            CHECK(hash == expected[mode][alg]);
        }
    }
    free(memory);
    return 1;
}

static int test_discrete_csm_edits(void) {
    static const uint32_t expected[] = {
        0x2de59c4e, 0x6967ac28, 0xa7b839de, 0xdcfd403f, 0xbb312251
    };
    static const uint8_t edges[][2] = {
        {79,96},{80,97},{81,98},{96,110},{97,111},{98,115},{99,113}
    };
    static const uint8_t held[][2] = {
        {56,112},{80,112},{96,112},{97,112},{98,112},{80,96},{80,97},{80,98}
    };
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    CHECK(ym != NULL);
    for (unsigned mode = 0; mode < 5; ++mode) {
        uint32_t hash = 2166136261u;
        for (unsigned pos = 0; pos < 4; ++pos)
            for (unsigned slot = 1; slot <= 24; ++slot)
                for (unsigned i = 0; i < sizeof(edges)/sizeof(edges[0]); ++i)
                    hash = csm_trial(ym, hash, pos, slot, edges[i][0], edges[i][1], 31, mode);
        CHECK(hash == expected[mode]);
    }
    uint32_t hash = 2166136261u;
    for (unsigned ar = 16; ar <= 31; ++ar)
        for (unsigned pos = 0; pos < 4; ++pos)
            for (unsigned i = 0; i < sizeof(held)/sizeof(held[0]); ++i)
                hash = csm_trial(ym, hash, pos, 0, held[i][0], held[i][1], ar, 5);
    CHECK(hash == 0xe9e94e8f);
    free(memory);
    return 1;
}

/* Compare GX Nuked ch_out for the live split-pitch and SSG data slots.
 * Pitch tests expose one carrier. SSG tests keep all four operators
 * audible, so the last release sample can also feed another operator. */
static uint32_t f3_edit_trial(gmdj_ym2612 *ym, uint32_t hash, unsigned pos,
                              unsigned slot, int csm, unsigned algorithm,
                              unsigned shape, unsigned scenario) {
    static const uint8_t split_reg[] = {0xa9,0xa8,0xaa};
    static const uint8_t key[] = {0x12,0x42,0x22,0x82};
    static const struct { uint8_t on, off, feedback, initial; } keys[] = {
        {0,0,0,0}, {80,97,5,10}, {97,112,7,12}, {98,112,6,8}, {56,112,3,14}
    };
    int32_t channels[6], left, right;
    int pitch = !shape;
    unsigned on = pitch ? (csm ? 0 : 72) : keys[scenario].on;
    unsigned off = pitch ? 0 : keys[scenario].off;
    unsigned initial = keys[scenario].initial;
    unsigned reg = pitch ? split_reg[pos] : 0x92 + 4*pos;
    gmdj_ym2612_reset_discrete_bus(ym);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned tl = pitch ? (i == pos ? 1 : 127) : 8+3*i;
        gmdj_ym2612_write(ym, 0, 0x32+4*i, 1+i);
        gmdj_ym2612_write(ym, 0, 0x42+4*i, tl);
        gmdj_ym2612_write(ym, 0, 0x52+4*i, 31);
        gmdj_ym2612_write(ym, 0, 0x82+4*i, pitch ? 0xf4 : 0xff);
        gmdj_ym2612_write(ym, 0, 0x92+4*i, i == pos ? initial : 0);
    }
    gmdj_ym2612_write(ym, 0, 0xb2, algorithm | (keys[scenario].feedback << 3));
    gmdj_ym2612_write(ym, 0, 0xb6, 0xc0);
    gmdj_ym2612_write(ym, 0, 0xa6, 34);
    gmdj_ym2612_write(ym, 0, 0xa2, 132);
    gmdj_ym2612_write(ym, 0, 0xac, 34);
    for (unsigned a = 0xa8; a <= 0xaa; ++a)
        gmdj_ym2612_write(ym, 0, a, 132);
    gmdj_ym2612_write(ym, 0, 0x24, pitch ? 232 : 248);
    gmdj_ym2612_write(ym, 0, 0x27, 0x40);
    for (unsigned scan = 1; scan+2 < 192; ++scan) {
        if (scan >= 62 && scan <= 64)
            gmdj_ym2612_scan_mode(ym, csm ? 0x81 : 0x40, 12, 64-scan);
        if (scan == on) gmdj_ym2612_write(ym, 0, 0x28, key[pos]);
        if (scan == off) gmdj_ym2612_write(ym, 0, 0x28, 2);
        for (unsigned edit = 0; edit < 2; ++edit) {
            unsigned at = pitch ? (edit ? 103 : 84) : (edit ? 100 : 95);
            if (scan+2 < at || scan > at) continue;
            if (pitch) {
                uint8_t value = edit ? 111 : 237;
                gmdj_ym2612_preview_pitch(ym, 0, reg, value, slot, at-scan);
                if (scan == at) gmdj_ym2612_write(ym, 0, reg, value);
            } else {
                gmdj_ym2612_scan_ssg(ym, 0, reg, edit ? initial : shape, slot, at-scan);
            }
        }
        gmdj_ym2612_step(ym, channels, &left, &right);
        if (scan+2 >= 52)
            hash = (hash ^ (uint16_t)(channels[2]/32)) * 16777619u;
    }
    return hash;
}

static int test_f3_split_pitch_and_live_ssg(void) {
    static const uint32_t pitch[] = {0x4763da0f,0x9ddfaccc};
    static const uint32_t ssg[] = {
        0xea7ba135,0x7115a245,0xb1c7ac05,0xf50a0b45,
        0xbb845ac5,0x8d5a8f45,0x2bcdf9b5,0x40b7dad5
    };
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    CHECK(ym != NULL);
    for (int csm = 0; csm < 2; ++csm) {
        uint32_t hash = 2166136261u;
        for (unsigned pos = 0; pos < 3; ++pos)
            for (unsigned slot = 1; slot <= 24; ++slot)
                hash = f3_edit_trial(ym, hash, pos, slot, csm, 7, 0, 0);
        CHECK(hash == pitch[csm]);
    }
    for (unsigned alg = 0; alg < 8; ++alg) {
        uint32_t hash = 2166136261u;
        for (unsigned pos = 0; pos < 4; ++pos)
            for (unsigned slot = 1; slot <= 24; ++slot)
                for (unsigned shape = 8; shape <= 15; ++shape)
                    for (unsigned k = 0; k < 5; ++k)
                        hash = f3_edit_trial(ym, hash, pos, slot, 1, alg, shape, k);
        CHECK(hash == ssg[alg]);
    }
    free(memory);
    return 1;
}

static int test_csm_reload_and_consecutive_key_timing(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6];
    int32_t left;
    int32_t right;
    uint32_t first_phase;
    CHECK(ym != NULL);

    gmdj_ym2612_write(ym, 0, 0x3e, 0x01u);
    gmdj_ym2612_write(ym, 0, 0x52, 0x1fu);
    gmdj_ym2612_write(ym, 0, 0x5e, 0x1fu);
    gmdj_ym2612_write(ym, 0, 0xa6, 0x1bu);
    gmdj_ym2612_write(ym, 0, 0xa2, 0x8eu);
    gmdj_ym2612_write(ym, 0, 0x24, 0xffu);
    gmdj_ym2612_write(ym, 0, 0x25, 0x03u); /* period one */
    gmdj_ym2612_write(ym, 0, 0x27, 0x85u);

    /* Timer load strobes the key before the first overflow. */
    gmdj_ym2612_get_state(ym, &state);
    CHECK((state.status & 1u) == 0u);
    CHECK(state.channels[2].operators[3].phase == 0u);
    CHECK(state.channels[2].operators[3].envelope_state != GMDJ_YM2612_OFF);

    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    first_phase = state.channels[2].operators[3].phase;
    CHECK(first_phase != 0u);
    CHECK((state.status & 1u) != 0u);

    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[2].operators[3].phase == first_phase * 2u);
    CHECK(state.channels[2].operators[3].envelope_state != GMDJ_YM2612_RELEASE);

    gmdj_ym2612_write(ym, 0, 0x27, 0x00u);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.channels[2].operators[3].envelope_state == GMDJ_YM2612_RELEASE);
    free(memory);
    return 1;
}

static int test_alpha_phase_sign_and_eg(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    /* A slow attack with inverted SSG. Bypass affects the audible level
     * but must neither clear the key nor discard the hidden attenuation. */
    gmdj_ym2612_write(ym, 0, 0x3c, 1);
    gmdj_ym2612_write(ym, 0, 0x5c, 8);
    gmdj_ym2612_write(ym, 0, 0x9c, 13); /* hold: no independent SSG phase reset */
    gmdj_ym2612_write(ym, 0, 0xa4, 0x22);
    gmdj_ym2612_write(ym, 0, 0xa0, 0x84);
    gmdj_ym2612_write(ym, 0, 0x28, 0x80);
    gmdj_ym2612_write(ym, 0, 0x21, 0x28);
    for (int i = 0; i < 99; ++i) gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.envelope_counter == 0u);
    CHECK(state.channels[0].operators[3].key_on);
    CHECK(state.channels[0].operators[3].envelope == 1023u);
    CHECK(state.channels[0].operators[3].effective_envelope == 0u);
    CHECK(state.channels[0].operators[3].phase == (644u << 15));
    gmdj_ym2612_write(ym, 0, 0x21, 0x10);
    for (int i = 0; i < 3; ++i) gmdj_ym2612_step(ym, channels, &left, &right);
    CHECK(channels[1] == -8192);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(state.envelope_counter == 1u);
    CHECK(state.channels[0].operators[3].effective_envelope != 0u);
    CHECK(state.channels[0].operators[3].phase == (644u << 17));
    gmdj_ym2612_write(ym, 0, 0x21, 0);
    gmdj_ym2612_write(ym, 1, 0x21, 0x38);
    gmdj_ym2612_step(ym, channels, &left, &right);
    CHECK(channels[1] == 0);
    free(memory);
    return 1;
}

static int test_discrete_alpha_timer_restart(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    for (unsigned phase = 0; phase < 3; ++phase) {
        gmdj_ym2612_reset_discrete_bus(ym);
        gmdj_ym2612_write(ym, 0, 0x21, 0x38);
        for (unsigned i = 0; i < 9 + phase; ++i)
            gmdj_ym2612_step(ym, channels, &left, &right);
        gmdj_ym2612_write(ym, 0, 0x21, 0x08);
        gmdj_ym2612_write(ym, 0, 0x21, 0x00);
        for (unsigned i = phase + 1; i <= 9; ++i) {
            gmdj_ym2612_step(ym, channels, &left, &right);
            gmdj_ym2612_get_state(ym, &state);
            /* The first /3 read was prepared with the timer pinned. */
            CHECK(state.envelope_counter == (i < 6 ? 0u : i < 9 ? 1u : 2u));
        }
    }
    free(memory);
    return 1;
}

static int test_beta_broadcast_and_release(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    gmdj_ym2612_write(ym, 0, 0xb4, 0x80);
    gmdj_ym2612_write(ym, 0, 0x2c, 0x28);
    gmdj_ym2612_write(ym, 0, 0x2a, 0);
    gmdj_ym2612_step(ym, channels, &left, &right);
    for (int i = 0; i < 6; ++i) CHECK(channels[i] == -255 * 128);
    CHECK(left == (-255 - 5) * 128 && right == -6 * 128);
    gmdj_ym2612_write(ym, 0, 0x2a, 255);
    gmdj_ym2612_write(ym, 0, 0x2b, 128);
    gmdj_ym2612_write(ym, 0, 0x2c, 8);
    gmdj_ym2612_step(ym, channels, &left, &right);
    for (int i = 0; i < 5; ++i) CHECK(channels[i] == 0);
    CHECK(channels[5] == 255 * 32);
    gmdj_ym2612_write(ym, 0, 0x2c, 0);
    gmdj_ym2612_write(ym, 1, 0x2c, 0x28);
    gmdj_ym2612_step(ym, channels, &left, &right);
    CHECK(channels[5] == 254 * 32);
    gmdj_ym2612_write(ym, 0, 0x2c, 0x28);
    gmdj_ym2612_write(ym, 0, 0x21, 0x38);
    gmdj_ym2612_reset(ym);
    gmdj_ym2612_step(ym, channels, &left, &right);
    for (int i = 0; i < 6; ++i) CHECK(channels[i] == 0);
    free(memory);
    return 1;
}

static int test_discrete_dac_return(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    int32_t channels[6], left, right;
    CHECK(ym != NULL);
    /* No keys. Two initial steps expose the penultimate +1; a longer
     * broadcast reaches the accumulator ceiling. Changing bit 3 midway
     * must not restart the count. F2 retains the previous ninth bit. */
    for (int steps = 2; steps <= 64; steps += 62) {
        gmdj_ym2612_reset_discrete(ym);
        for (int i = 0; i < 6; ++i)
            gmdj_ym2612_write(ym, i / 3, 0xb4 + i % 3, 0xc0);
        gmdj_ym2612_write(ym, 0, 0x2c, 32);
        for (int i = 0; i < steps; ++i) {
            if (i == 1) gmdj_ym2612_write(ym, 0, 0x2c, 40);
            gmdj_ym2612_step(ym, channels, &left, &right);
        }
        gmdj_ym2612_write(ym, 0, 0x2c, 0);
        int final = steps == 2 ? 8 : 255;
        int early = steps == 2 ? 7 : 255;
        gmdj_ym2612_step(ym, channels, &left, &right);
        CHECK(channels[1] == 32);
        CHECK(channels[3] == early*32 && channels[5] == early*32);
        CHECK(left == (24 + 3*final + 2*early + 1)*32 && right == left);
        gmdj_ym2612_step(ym, channels, &left, &right);
        for (int i = 0; i < 6; ++i) CHECK(channels[i] == (i % 2)*final*32);
        gmdj_ym2612_step(ym, channels, &left, &right);
        CHECK(left == 24*32 && right == left);
    }
    free(memory);
    return 1;
}

static int test_discrete_preroll(void) {
    static const unsigned lengths[] = {
        0, 1, 2, 3, 105, 106, 107, 108, 109, 12284, 12285, 12286,
        12287, 12288, 12289, 24576, 37439
    };
    void *full_memory, *fast_memory;
    gmdj_ym2612 *full = new_ym(&full_memory), *fast = new_ym(&fast_memory);
    int32_t channels[6], left, right;
    CHECK(full && fast);
    for (unsigned ncase = 0; ncase < 2 * sizeof(lengths) / sizeof(*lengths); ++ncase) {
        unsigned i = ncase / 2;
        void (*reset)(gmdj_ym2612 *) = (ncase & 1) ?
            gmdj_ym2612_reset_discrete_bus : gmdj_ym2612_reset_discrete;
        reset(full);
        reset(fast);
        /* Unkeyed operator clocks still run, including negative detune. */
        for (unsigned j = 0; j < 4; ++j) {
            gmdj_ym2612_write(full, 0, 0x30+4*j, 0x71-16*j);
            gmdj_ym2612_write(fast, 0, 0x30+4*j, 0x71-16*j);
        }
        for (unsigned n = 0; n < lengths[i]; ++n)
            gmdj_ym2612_step(full, channels, &left, &right);
        gmdj_ym2612_preroll_discrete(fast, lengths[i]);
        /* Both resets zero the entire private state. Include the hidden
         * subcounters and slot history, not just the visible LFO phase. */
        CHECK(!memcmp(full_memory, fast_memory, gmdj_ym2612_size()));
    }
    free(fast_memory);
    free(full_memory);
    return 1;
}

static int test_discrete_manual_envelope_slots(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6], left, right;
    CHECK(ym);
    for (int discrete = 1; discrete >= 0; --discrete) {
        if (discrete) gmdj_ym2612_reset_discrete(ym);
        else gmdj_ym2612_reset(ym); /* A legacy reset must restore the old clock. */
        for (int slot = 0; slot <= 12; slot += 12) {
            gmdj_ym2612_write(ym, 0, 0x30 + slot, 1);
            gmdj_ym2612_write(ym, 0, 0x50 + slot, 31);
            gmdj_ym2612_write(ym, 0, 0x60 + slot, 31);
            gmdj_ym2612_write(ym, 0, 0x80 + slot, 0xff);
            gmdj_ym2612_write(ym, 0, 0x90 + slot, 8);
        }
        gmdj_ym2612_write(ym, 0, 0xa4, 34);
        gmdj_ym2612_write(ym, 0, 0xa0, 132);
        gmdj_ym2612_write(ym, 0, 0x28, 0x90);
        for (int tick = 1; tick <= 49; ++tick) {
            gmdj_ym2612_step(ym, channels, &left, &right);
            gmdj_ym2612_get_state(ym, &state);
            const gmdj_ym2612_operator_state *op = state.channels[0].operators;
            if (tick == 2) {
                CHECK(op[0].envelope == 0); /* M1 was still in instant attack. */
                CHECK(op[3].envelope == (discrete ? 32 : 0));
            }
            if (tick == 3) CHECK(op[0].envelope == (discrete ? 0 : 32));
            if (discrete && tick == 48) {
                CHECK(op[3].envelope == 512);
                CHECK(op[3].phase == 48u * op[3].phase_increment);
            }
            if (discrete && tick == 49) {
                CHECK(op[3].envelope == 0);
                CHECK(op[3].phase == op[3].phase_increment);
            }
        }
    }
    free(memory);
    return 1;
}

static int test_live_decay_write(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    int32_t channels[6], left, right;
    CHECK(ym);
    /* F1 carrier: the /3 pulse at tick 2 can still see a write at
     * tick 2 or 3. Once settled it must not be undone by a later edit.
     * F2 keeps its own rate and the historical clock never replays. */
    for (int discrete = 0; discrete <= 1; ++discrete) {
        for (int tick = 2; tick <= 4; ++tick) {
            if (discrete) gmdj_ym2612_reset_discrete(ym);
            else gmdj_ym2612_reset(ym);
            for (int c = 0; c < 2; ++c) {
                gmdj_ym2612_write(ym, 0, 0x5c+c, 31);
                gmdj_ym2612_write(ym, 0, 0x6c+c, 31);
                gmdj_ym2612_write(ym, 0, 0x8c+c, 0xff);
                gmdj_ym2612_write(ym, 0, 0x9c+c, 8);
                gmdj_ym2612_write(ym, 0, 0x28, 0x80+c);
            }
            for (int i = 0; i < tick; ++i)
                gmdj_ym2612_step(ym, channels, &left, &right);
            gmdj_ym2612_write(ym, 0, 0x6c, 0);
            for (int i = tick; i < 7; ++i)
                gmdj_ym2612_step(ym, channels, &left, &right);
            gmdj_ym2612_get_state(ym, &state);
            CHECK(state.channels[0].operators[3].envelope ==
                  (tick >= (discrete ? 4 : 3) ? 32 : 0));
            CHECK(state.channels[1].operators[3].envelope == 64);
        }
    }
    free(memory);
    return 1;
}

static int test_discrete_inverted_key_off(void) {
    void *memory;
    gmdj_ym2612 *ym = new_ym(&memory);
    gmdj_ym2612_state state;
    const gmdj_ym2612_operator_state *op = &state.channels[0].operators[3];
    int32_t channels[6], left, right;
    CHECK(ym);
    gmdj_ym2612_reset_discrete(ym);
    gmdj_ym2612_write(ym, 0, 0x3c, 1);
    gmdj_ym2612_write(ym, 0, 0x5c, 31);
    gmdj_ym2612_write(ym, 0, 0x6c, 31);
    gmdj_ym2612_write(ym, 0, 0x8c, 0xff);
    gmdj_ym2612_write(ym, 0, 0x9c, 12);
    gmdj_ym2612_write(ym, 0, 0x28, 0x80);
    for (int i = 0; i < 8; ++i) gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(op->envelope == 96 && op->ssg_inverted);
    gmdj_ym2612_write(ym, 0, 0x28, 0);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(!op->key_on && !op->ssg_inverted);
    CHECK(op->envelope == 480); /* (512 - 64) + 32, not 512 - 96. */
    for (int i = 0; i < 3; ++i) gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(op->envelope == 512 && op->envelope_state == GMDJ_YM2612_RELEASE);
    gmdj_ym2612_step(ym, channels, &left, &right);
    gmdj_ym2612_get_state(ym, &state);
    CHECK(op->envelope_state == GMDJ_YM2612_OFF);
    free(memory);
    return 1;
}

int main(void) {
    RUN(test_reset_state);
    RUN(test_discrete_unwritten_sustain);
    RUN(test_discrete_manual_envelope_slots);
    RUN(test_discrete_preroll);
    RUN(test_live_decay_write);
    RUN(test_discrete_inverted_key_off);
    RUN(test_alpha_phase_sign_and_eg);
    RUN(test_discrete_alpha_timer_restart);
    RUN(test_beta_broadcast_and_release);
    RUN(test_discrete_dac_return);
    RUN(test_converter_windows);
    RUN(test_register_decode_and_slot_order);
    RUN(test_frequency_and_phase_increment);
    RUN(test_discrete_pitch_read_slots);
    RUN(test_discrete_f3_split_slots);
    RUN(test_discrete_operator_slots);
    RUN(test_discrete_patch_edits);
    RUN(test_discrete_envelope_edits);
    RUN(test_key_edges_and_envelope);
    RUN(test_pan_and_dac);
    RUN(test_f6_runs_behind_dac);
    RUN(test_six_channel_addressing);
    RUN(test_shared_frequency_latch);
    RUN(test_channel_three_special_mode);
    RUN(test_lfo_and_timers);
    RUN(test_enabled_lfo_rate_change_preserves_elapsed_time);
    RUN(test_bitwise_lfo_phase_modulation);
    RUN(test_special_mode_lfo_rounds_fnum_bits_independently);
    RUN(test_key_code_detune_table);
    RUN(test_mid_note_rate_write_uses_full_key_code_threshold);
    RUN(test_decay_transition_keeps_overshoot_and_sl_write_is_immediate);
    RUN(test_slow_attack_enters_sustain_directly_at_zero_level);
    RUN(test_attack_rate_boundary_and_live_blocking);
    RUN(test_envelope_counter_wrap_skips_zero);
    RUN(test_ssg_envelope_hold_and_alternate);
    RUN(test_ssg_envelope_silent_hold);
    RUN(test_ssg_slow_attack_transitions_before_each_sample);
    RUN(test_ssg_key_off_converts_inverted_attenuation);
    RUN(test_ssg_shape_write_cannot_invert_silent_off_state);
    RUN(test_ssg_shape_write_preserves_raw_inversion_latch);
    RUN(test_csm_reload_and_consecutive_key_timing);
    RUN(test_buffered_csm_transitions);
    RUN(test_discrete_csm_edits);
    RUN(test_csm_route_edits);
    RUN(test_f3_split_pitch_and_live_ssg);
    RUN(test_csm_level_and_manual_key);
    RUN(test_csm_releases_ssg_at_audible_level);
    return EXIT_SUCCESS;
}
