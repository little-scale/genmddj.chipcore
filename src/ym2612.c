#include "gmdj/ym2612.h"

#include <string.h>

#include "ym2612_tables.inc"

enum {
    YM_OPERATORS = 4,
    YM_CHANNELS = 6,
    YM_ENV_MAX = 1023,
    YM_PHASE_MODULATION_SHIFT = 1
};

/* A manual key edge can replace the previous EG step. Timer A
 * instead owns the F3 release and retrigger latches. */
enum { YM_NO_MANUAL_RELEASE, YM_MANUAL_RELEASE, YM_RELEASE_ON_REPEAT };

struct ym_operator {
    uint32_t phase;
    uint32_t phase_increment;
    int32_t previous_output[2];
    uint16_t envelope;
    uint16_t envelope_before_step;
    /* The discrete EG uses a register slot before its result reaches
     * the converter. Preserve one /3 pulse across a live edit. */
    uint16_t pulse_level, pulse_counter;
    uint8_t pulse_age, pulse_state, pulse_deferred, sustain_age;
    uint16_t sustain_threshold;
    uint8_t multiplier;
    uint8_t detune;
    uint8_t total_level;
    uint8_t scan_level; /* bit 7: render one step with a different TL */
    uint8_t scan_mul;   /* bit 7: phase increment uses a pending DT/MUL */
    uint8_t scan_sens;  /* bit 7: pending AMS/FMS for this operator */
    uint8_t scan_test;  /* bit 7: pending phase/sign or EG test bits */
    uint8_t rate_late;  /* register sampled after this step's EG pulse */
    uint8_t rate_scale;
    uint8_t attack_rate;
    uint8_t first_decay_rate;
    uint8_t second_decay_rate;
    uint8_t release_rate;
    uint8_t sustain_level;
    uint8_t amplitude_modulation;
    uint8_t ssg_eg;
    uint8_t ssg_late;
    uint8_t ssg_inverted;
    uint8_t ssg_holding;
    uint8_t ssg_high_latch;
    uint8_t ssg_prior_high;
    uint8_t ssg_fast_latch;
    uint8_t ssg_increment;
    uint8_t manual_release;
    uint8_t attack_wait;
    uint8_t key_on;
    uint8_t envelope_state;
    uint8_t effective_rate;
    uint8_t rate_row;
    uint8_t rate_shift;
};

struct ym_channel {
    struct ym_operator operators[YM_OPERATORS];
    int32_t memory;
    int16_t accumulator;
    int16_t carrier[4]; /* signed 9-bit contributions in OPN scan order */
    uint16_t frequency_number;
    uint16_t preview_pitch[4];
    uint8_t preview_mask;
    uint8_t route_old, route_new, route_cut;
    uint8_t block;
    uint8_t algorithm;
    uint8_t feedback;
    uint8_t pan_left;
    uint8_t pan_right;
    uint8_t ams;
    uint8_t fms;
};

struct converter_write {
    uint8_t slot, reg, value;
};

/* Four pin clocks per voice. The output mux is not in register order. */
static const uint8_t converter_order[YM_CHANNELS] = {1, 5, 3, 0, 4, 2};

struct ym_converter {
    int16_t acc[6], output[6], latch;
    int16_t c2[6], f1[4];
    int16_t tail[6][2];
    uint8_t origin;
    uint8_t pan[6], data, enable, test, count;
    /* One write per slot plus late pan/data latches from the prior scan. */
    struct converter_write writes[32];
};

struct gmdj_ym2612 {
    struct ym_converter converter;
    uint32_t f1_m1_phase, f1_m1_increment;
    uint8_t f1_m1_test, early_timing;
    struct ym_channel channels[YM_CHANNELS];
    uint8_t registers[2][256];
    uint8_t frequency_high[2];
    uint8_t special_frequency_high;
    uint16_t special_frequency_number[3];
    uint8_t special_block[3];
    uint8_t lfo;
    uint8_t lfo_phase;
    uint8_t lfo_countdown;
    uint8_t lfo_divider;
    uint8_t mode;
    uint8_t dac_enabled;
    uint8_t dac_data;
    uint8_t broadcast;
    uint8_t dac_return;
    int16_t dac_latch;
    uint8_t status;
    uint8_t timer_a_low;
    uint8_t timer_b_value;
    uint8_t timer_b_prescaler;
    uint16_t timer_a_value;
    uint16_t timer_a_counter;
    uint16_t timer_b_counter;
    uint8_t csm_key_off_pending;
    uint8_t csm_release; /* wait for the next manual key latch */
    uint8_t csm_m1;      /* $28 is sampled after M1, before M2/C1/C2 */
    uint8_t csm_level[YM_OPERATORS]; /* bit 7 marks a TL override at reload */
    uint8_t csm_repeat_mask;
    uint8_t csm_fast_mask; /* instantaneous attacks at the release latch */
    uint8_t csm_load_late;
    uint8_t f3_feedback; /* M1 feedback read on the previous scan */
    uint8_t csm_join, csm_leave, csm_stop_early;
    uint8_t envelope_subcycle;
    uint8_t discrete;
    uint32_t envelope_counter;
    uint8_t eg_restart;
    uint8_t bus_clock;
    uint16_t eg_serial, eg_latched;
    uint32_t eg_test_slots;
};

/* Native-output samples per LFO phase step for rates 0..7. */
static const uint8_t lfo_period[8] = {108, 77, 71, 67, 62, 44, 8, 5};

/* Yamaha YM2608 application manual table 2-6. OPN-family detune is a
 * key-code-indexed phase-frequency offset, not a percentage. Each table unit
 * is one OPN frequency quantum (2^12 in this core's 32-bit phase domain). */
static const uint8_t detune_increment[4][32] = {
    {0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
     0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0},
    {0,0,0,0, 1,1,1,1, 1,1,1,1, 2,2,2,2,
     2,3,3,3, 4,4,4,5, 5,6,6,7, 8,8,8,8},
    {1,1,1,1, 2,2,2,2, 2,3,3,3, 4,4,4,5,
     5,6,6,7, 8,8,9,10, 11,12,13,14, 16,16,16,16},
    {2,2,2,2, 2,3,3,3, 4,4,4,5, 5,6,6,7,
     8,8,9,10, 11,12,13,14, 16,17,19,20, 22,22,22,22}
};

/* OPN envelope increment patterns. Rows are selected by effective rate. */
static const uint8_t envelope_increment[19][8] = {
    { 0, 1, 0, 1, 0, 1, 0, 1 },
    { 0, 1, 0, 1, 1, 1, 0, 1 },
    { 0, 1, 1, 1, 0, 1, 1, 1 },
    { 0, 1, 1, 1, 1, 1, 1, 1 },
    { 1, 1, 1, 1, 1, 1, 1, 1 },
    { 1, 1, 1, 2, 1, 1, 1, 2 },
    { 1, 2, 1, 2, 1, 2, 1, 2 },
    { 1, 2, 2, 2, 1, 2, 2, 2 },
    { 2, 2, 2, 2, 2, 2, 2, 2 },
    { 2, 2, 2, 4, 2, 2, 2, 4 },
    { 2, 4, 2, 4, 2, 4, 2, 4 },
    { 2, 4, 4, 4, 2, 4, 4, 4 },
    { 4, 4, 4, 4, 4, 4, 4, 4 },
    { 4, 4, 4, 8, 4, 4, 4, 8 },
    { 4, 8, 4, 8, 4, 8, 4, 8 },
    { 4, 8, 8, 8, 4, 8, 8, 8 },
    { 8, 8, 8, 8, 8, 8, 8, 8 },
    {16,16,16,16,16,16,16,16 },
    { 0, 0, 0, 0, 0, 0, 0, 0 }
};

/* Register slot order is 1,3,2,4; synthesis order is logical 1,2,3,4. */
static const uint8_t register_slot_to_logical[4] = {0, 2, 1, 3};

/* Carrier bits in logical synthesis order (operator 1,2,3,4). */
static const uint8_t logical_carrier_mask[8] = {
    0x08, 0x08, 0x08, 0x08, 0x0a, 0x0e, 0x0e, 0x0f
};

static uint8_t frequency_key_code(uint16_t frequency_number, uint8_t block) {
    uint8_t upper = (uint8_t)((frequency_number >> 7) & 15u);
    uint8_t n4 = (uint8_t)((upper >> 3) & 1u);
    uint8_t n3 = n4 != 0u ? (uint8_t)((upper & 7u) != 0u) :
                             (uint8_t)((upper & 7u) == 7u);
    return (uint8_t)((block << 2) | (n4 << 1) | n3);
}

static void set_envelope_state(struct ym_operator *op, uint8_t state,
                               uint8_t key_code) {
    uint8_t register_rate;
    uint8_t rate;
    uint8_t rate_set;

    op->envelope_state = state;
    if (state == GMDJ_YM2612_ATTACK) {
        register_rate = op->attack_rate;
    } else if (state == GMDJ_YM2612_DECAY) {
        register_rate = op->first_decay_rate;
    } else if (state == GMDJ_YM2612_SUSTAIN) {
        register_rate = op->second_decay_rate;
    } else if (state == GMDJ_YM2612_RELEASE) {
        register_rate = (uint8_t)(op->release_rate * 2u + 1u);
    } else {
        op->effective_rate = 0u;
        op->rate_row = 18u;
        op->rate_shift = 0u;
        return;
    }

    if (register_rate == 0u) {
        op->effective_rate = 0u;
        op->rate_row = 18u;
        op->rate_shift = 0u;
        return;
    }
    rate = (uint8_t)(register_rate * 2u +
                     (key_code >> (3u - op->rate_scale)));
    if (rate > 63u) {
        rate = 63u;
    }
    op->effective_rate = rate;
    rate_set = (uint8_t)(rate >> 2);
    if (rate_set <= 11u) {
        op->rate_row = (uint8_t)(rate & 3u);
        op->rate_shift = (uint8_t)(11u - rate_set);
    } else if (rate_set == 12u) {
        op->rate_row = (uint8_t)(4u + (rate & 3u));
        op->rate_shift = 0u;
    } else if (rate_set == 13u) {
        op->rate_row = (uint8_t)(8u + (rate & 3u));
        op->rate_shift = 0u;
    } else if (rate_set == 14u) {
        op->rate_row = (uint8_t)(12u + (rate & 3u));
        op->rate_shift = 0u;
    } else {
        op->rate_row = state == GMDJ_YM2612_ATTACK && rate >= 62u ?
            18u : 16u;
        op->rate_shift = 0u;
    }
}

static uint32_t phase_increment_for(const struct ym_operator *op,
                                    uint16_t frequency_number,
                                    uint8_t block, uint8_t fms,
                                    uint8_t lfo_phase, uint8_t lfo_enabled, uint8_t discrete) {
    uint32_t doubled_fnum = (uint32_t)frequency_number << 1;
    uint32_t base_frequency;
    uint32_t increment;
    uint32_t detune;
    uint8_t key_code;
    if (lfo_enabled != 0u && fms != 0u) {
        uint8_t pm_phase = (uint8_t)(lfo_phase >> 2);
        uint8_t level = (uint8_t)(pm_phase & 15u);
        uint32_t fnum_high = frequency_number >> 4;
        uint32_t modulation;
        if ((level & 8u) != 0u) {
            level ^= 15u;
        }
        unsigned row = (unsigned)fms * 8u + level;
        if (discrete) {
            uint8_t shifts = ym_pm_shifts[row];
            modulation = (fnum_high >> (shifts >> 4)) + (fnum_high >> (shifts & 15u));
            if (fms > 5u) modulation <<= fms - 5u;
            modulation >>= 2;
        } else {
            modulation = ym_lfo_pm[row * 128u + fnum_high];
        }
        if ((pm_phase & 16u) != 0u) {
            doubled_fnum = (doubled_fnum - modulation) & 0x0fffu;
        } else {
            doubled_fnum = (doubled_fnum + modulation) & 0x0fffu;
        }
    }
    base_frequency = (doubled_fnum << block) >> 2;
    key_code = frequency_key_code(frequency_number, block);
    unsigned dt = op->scan_mul ? op->scan_mul >> 4 : op->detune;
    unsigned mul = op->scan_mul ? op->scan_mul & 15u : op->multiplier;
    detune = detune_increment[dt & 3u][key_code];
    if ((dt & 4u) != 0u) {
        base_frequency -= detune;
    } else {
        base_frequency += detune;
    }
    base_frequency &= 0x1ffffu;
    if (mul == 0u) {
        increment = base_frequency >> 1;
    } else {
        increment = base_frequency * mul;
    }
    return (increment & 0x0fffffu) << 12;
}

static void refresh_phase_increment(struct ym_operator *op,
                                    uint16_t frequency_number,
                                    uint8_t block) {
    op->phase_increment = phase_increment_for(op, frequency_number, block,
                                              0u, 0u, 0u, 0u);
}

static const uint8_t special_map[3] = {1, 2, 0};

static void operator_frequency(const gmdj_ym2612 *ym, size_t channel_index,
                               size_t operator_index, uint16_t *frequency_number,
                               uint8_t *block) {
    const struct ym_channel *channel = &ym->channels[channel_index];
    *frequency_number = channel->frequency_number;
    *block = channel->block;
    if (channel_index == 2u && operator_index < 3u &&
        (ym->mode & 0xc0u) != 0u) {
        uint8_t special = special_map[operator_index];
        *frequency_number = ym->special_frequency_number[special];
        *block = ym->special_block[special];
    }
}

static uint8_t current_operator_key_code(const gmdj_ym2612 *ym,
                                         const struct ym_channel *channel,
                                         const struct ym_operator *op) {
    size_t channel_index = (size_t)(channel - ym->channels);
    size_t operator_index = (size_t)(op - channel->operators);
    uint16_t frequency_number;
    uint8_t block;
    operator_frequency(ym, channel_index, operator_index, &frequency_number,
                       &block);
    return frequency_key_code(frequency_number, block);
}

static void refresh_channel(gmdj_ym2612 *ym, size_t channel_index) {
    struct ym_channel *channel = &ym->channels[channel_index];
    size_t index;
    for (index = 0; index < YM_OPERATORS; ++index) {
        struct ym_operator *op = &channel->operators[index];
        uint16_t frequency_number;
        uint8_t block;
        operator_frequency(ym, channel_index, index, &frequency_number, &block);
        refresh_phase_increment(op, frequency_number, block);
        set_envelope_state(op, op->envelope_state,
                           frequency_key_code(frequency_number, block));
    }
}

static int at_sustain(const struct ym_operator *op, uint8_t discrete) {
    /* The discrete comparator ignores four low bits. Fast SSG decay
     * can jump over the target window without entering sustain. */
    if (discrete) return (op->envelope >> 4) == (op->sustain_threshold >> 4);
    return op->envelope >= op->sustain_threshold;
}

static void envelope_step(struct ym_operator *op, uint32_t counter,
                          uint8_t key_code, uint8_t discrete) {
    uint8_t increment;
    uint8_t ssg_enabled;
    uint32_t mask;
    if (op->envelope_state == GMDJ_YM2612_OFF || op->effective_rate == 0u ||
        (op->ssg_holding && !discrete)) {
        return;
    }
    mask = op->rate_shift == 0u ? 0u : ((uint32_t)1u << op->rate_shift) - 1u;
    if ((counter & mask) != 0u) {
        return;
    }
    /* Zero is not part of the normal EG count. With $21.5 asserted the
     * divider has no set bit, so slow envelopes stop. Fast rates still
     * step with the low timer bits pinned at zero (end of a rate group). */
    if (!counter && op->effective_rate < 48u) return;
    unsigned phase = counter ? (counter >> op->rate_shift) & 7u : 7u;
    /* At rates 48+ the discrete extra steps fall at the start of the
     * four-step pattern. Read each legacy group in reverse. A pinned
     * test timer already selects its last (fast) entry above. */
    if (discrete && counter && op->effective_rate >= 48u) phase ^= 3u;
    increment = envelope_increment[op->rate_row][phase];
    if (op->envelope_state == GMDJ_YM2612_ATTACK) {
        int32_t envelope = op->envelope;
        envelope += ((~envelope) * increment) >> 4;
        if (envelope <= 0) {
            op->envelope = 0u;
            set_envelope_state(op,
                               op->sustain_threshold == 0u ?
                               GMDJ_YM2612_SUSTAIN : GMDJ_YM2612_DECAY,
                               key_code);
        } else {
            op->envelope = (uint16_t)envelope;
        }
        return;
    }

    ssg_enabled = (uint8_t)((op->ssg_eg & 8u) != 0u);
    if (ssg_enabled != 0u) {
        increment = (uint8_t)(increment * 4u);
        /* Even held slots have a rate pulse. A simultaneous manual
         * key-off can expose it after converting an inverted level. */
        op->ssg_increment = increment;
        if (op->ssg_holding) return;
        if (op->envelope < 512u) {
            op->envelope = (uint16_t)(op->envelope + increment);
        }
        /* The discrete release keeps the crossing sample, including
         * a timer-triggered release. It can still modulate a carrier. */
        if (!discrete && op->envelope_state == GMDJ_YM2612_RELEASE &&
            op->envelope >= 512u) {
            op->envelope = YM_ENV_MAX;
            set_envelope_state(op, GMDJ_YM2612_OFF, key_code);
            return;
        }
    } else {
        if ((uint32_t)op->envelope + increment >= YM_ENV_MAX) {
            op->envelope = YM_ENV_MAX;
            if (op->envelope_state == GMDJ_YM2612_RELEASE) {
                set_envelope_state(op, GMDJ_YM2612_OFF, key_code);
            }
        } else {
            op->envelope = (uint16_t)(op->envelope + increment);
        }
    }
    if (op->envelope_state == GMDJ_YM2612_DECAY &&
        at_sustain(op, discrete)) {
        set_envelope_state(op, GMDJ_YM2612_SUSTAIN, key_code);
    }
}

static uint16_t effective_envelope(const struct ym_operator *op, int gx_output) {
    if ((op->ssg_eg & 8u) != 0u &&
        op->envelope_state != GMDJ_YM2612_RELEASE &&
        op->envelope_state != GMDJ_YM2612_OFF) {
        /* GX reads direction before the current output, one slot before
         * the repeat changes the envelope. LLE uses the previous latch.
         * Keep the stored latch intact: key-off samples the direction
         * independently, using the level before the last pulse. */
        unsigned inverted = op->ssg_inverted;
        if (gx_output && op->key_on && op->envelope >= 512u &&
            (op->ssg_eg & 0x0au) == 0x0au) {
            if (op->ssg_eg & 1u) inverted = 1u ^ ((op->ssg_eg >> 2) & 1u);
            else inverted ^= 1u;
        }
        return inverted ?
            (uint16_t)((512u - op->envelope) & YM_ENV_MAX) : op->envelope;
    }
    return op->envelope;
}

static int instant_attack(const struct ym_operator *op, uint8_t key_code) {
    return 2u * op->attack_rate + (key_code >> (3u - op->rate_scale)) >= 62u;
}

/* A live edit can recompute the previous envelope pulse. Latch
 * the repeat threshold and its rate together on either path. */
static void latch_ssg_level(struct ym_operator *op, uint8_t key_code) {
    op->ssg_high_latch = op->envelope >= 512u;
    if (op->ssg_high_latch && op->key_on)
        op->ssg_fast_latch = instant_attack(op, key_code);
}

static void start_attack(struct ym_operator *op, uint8_t key_code, int fast) {
    set_envelope_state(op, GMDJ_YM2612_ATTACK, key_code);
    if (fast) {
        op->envelope = 0u;
        set_envelope_state(op,
                           op->sustain_threshold == 0u ?
                           GMDJ_YM2612_SUSTAIN : GMDJ_YM2612_DECAY,
                           key_code);
    } else if (op->envelope == 0u) {
        set_envelope_state(op,
                           op->sustain_threshold == 0u ?
                           GMDJ_YM2612_SUSTAIN : GMDJ_YM2612_DECAY,
                           key_code);
    }
}

static void restart_envelope(struct ym_operator *op, uint8_t key_code) {
    start_attack(op, key_code, instant_attack(op, key_code));
}

/* The SSG transition circuit is evaluated before every native sample, not
 * only on an envelope-counter tick. This matters during a slow attack: while
 * attenuation remains above $1FF, alternate shapes can invert on each sample
 * and non-alternate shapes repeatedly reset phase. */
static void update_ssg_envelope(struct ym_operator *op, uint8_t key_code,
                                uint8_t discrete, int bus_clock) {
    uint8_t attack_inverted;
    /* A manually keyed slot sees the high bit latched before the last
     * EG step. Delay both the rising edge in decay and the falling
     * edge during a slow attack. CSM instead strobes TL directly. */
    int high = discrete && op->key_on ? op->ssg_high_latch : op->envelope >= 512u;
    if ((op->ssg_eg & 8u) == 0u || !high ||
        op->envelope_state == GMDJ_YM2612_RELEASE ||
        op->envelope_state == GMDJ_YM2612_OFF) {
        return;
    }
    attack_inverted = (uint8_t)((op->ssg_eg >> 2) & 1u);
    if ((op->ssg_eg & 1u) != 0u) {
        if ((op->ssg_eg & 2u) != 0u) {
            op->ssg_inverted = (uint8_t)(1u ^ attack_inverted);
        }
        if (op->envelope_state != GMDJ_YM2612_ATTACK) {
            /* Only B and D inhibit muting. A live write can leave
             * the alternating direction set even on shape 9. */
            if (discrete ? op->ssg_eg != 11 && op->ssg_eg != 13 : !op->ssg_inverted) {
                op->envelope = YM_ENV_MAX;
            }
            op->ssg_holding = 1u;
        }
        return;
    }
    if ((op->ssg_eg & 2u) != 0u) {
        op->ssg_inverted ^= 1u;
    } else {
        op->phase = 0u;
    }
    /* The high bit and fast-attack decision travel together, even if
     * a scheduled pitch change crosses the threshold mid-attack. Direct
     * writes already resolve their overlap with a running attack. */
    int attacking = op->envelope_state == GMDJ_YM2612_ATTACK;
    int held = discrete && op->key_on;
    int fast = held && (bus_clock || !attacking) ?
               op->ssg_fast_latch : instant_attack(op, key_code);
    if (!attacking || (held && fast && op->attack_wait <= 1)) {
        /* An instant restart uses this slot; D1 waits for the next pulse. */
        start_attack(op, key_code, fast);
        if (held && attacking && fast) op->attack_wait = 1;
        if (!op->ssg_holding) op->pulse_age = 0;
        op->sustain_age = op->envelope_state == GMDJ_YM2612_SUSTAIN;
        if (discrete && op->key_on && !op->envelope && !op->sustain_threshold)
            op->attack_wait = 2;
    }
}

static int32_t exponential_output(uint32_t phase, int32_t modulation,
                                  uint16_t envelope, uint8_t total_level,
                                  uint16_t amplitude_modulation) {
    uint32_t index = (phase >> 22) & 0x03ffu;
    uint32_t quarter;
    uint32_t attenuation;
    uint32_t shift;
    int32_t result;
    /* The signed 14-bit operator result enters the ten-bit phase address one
     * bit below its output scale. Spell out an arithmetic right shift so the
     * negative half does not depend on the C implementation. */
    if (modulation < 0) {
        int64_t magnitude = -(int64_t)modulation;
        modulation = -(int32_t)((magnitude +
                    (((int64_t)1 << YM_PHASE_MODULATION_SHIFT) - 1)) >>
                    YM_PHASE_MODULATION_SHIFT);
    } else {
        modulation >>= YM_PHASE_MODULATION_SHIFT;
    }
    index = (index + (uint32_t)modulation) & 0x03ffu;
    quarter = index & 0xffu;
    if ((index & 0x100u) != 0u) {
        quarter = 255u - quarter;
    }
    attenuation = (uint32_t)ym_sin_log[quarter] +
                  (((uint32_t)envelope + amplitude_modulation) << 2) +
                  ((uint32_t)total_level << 5);
    shift = (attenuation & 0x7f00u) >> 8;
    if (shift >= 16u) {
        return 0;
    }
    /* The OPN2 expands to its 14-bit value before applying the integer
     * attenuation shift.  Reversing these operations discards low bits and
     * becomes audibly unstable under strong operator feedback. */
    result = ((ym_exp[(attenuation & 0xffu) ^ 0xffu] + 1024) << 2) >>
             shift;
    return (index & 0x200u) != 0u ? -result : result;
}

static int32_t signed_floor_shift(int64_t value, unsigned shift) {
    if (value < 0) {
        uint64_t magnitude = (uint64_t)(-value);
        return -(int32_t)((magnitude + (((uint64_t)1u << shift) - 1u)) >>
                          shift);
    }
    return (int32_t)((uint64_t)value >> shift);
}

static int32_t quantize_carrier(int32_t output) {
    /* The original YM2612 exposes carrier outputs through a 9-bit DAC. */
    return signed_floor_shift(output, 5u) * 32;
}

static int32_t run_operator(const gmdj_ym2612 *ym, struct ym_operator *op, int32_t modulation,
                            uint32_t phase_increment,
                            uint16_t amplitude_modulation,
                            uint8_t carrier, uint8_t test, uint8_t csm) {
    /* $21.5 bypasses EG attenuation, not TL or AM, even on idle slots. */
    if (op->scan_test) test = op->scan_test;
    uint16_t envelope = (test & 0x20u) ? 0u :
        effective_envelope(op, ym->bus_clock && !ym->early_timing);
    int32_t output;
    if (envelope >= YM_ENV_MAX) {
        output = 0;
    } else {
        output = exponential_output(op->phase, modulation,
                                    envelope, op->scan_level ? op->scan_level & 127u :
                                              csm ? 0u : op->total_level,
                                    amplitude_modulation);
    }
    /* Toggle bit 13 of the signed fourteen-bit result before it feeds
     * either another operator or the channel accumulator. Zero becomes
     * -8192; a polarity inversion of the mixed signal would miss this. */
    if (test & 0x10u) output += output < 0 ? 8192 : -8192;
    if (carrier != 0u) {
        output = quantize_carrier(output);
    }
    /* The phase test clears before ADD. A repeating SSG saw in CSM
     * still resets phase after release reaches the silent boundary.
     * Normally inaudible, this is exposed by the EG bypass. */
    if (csm && (op->ssg_eg & 0x0bu) == 8u &&
        (op->envelope_state == GMDJ_YM2612_OFF ||
         (op->envelope_state == GMDJ_YM2612_RELEASE && op->envelope >= 512u))) {
        op->phase = 0u;
    } else {
        op->phase = ((test & 8u) ? 0u : op->phase) + phase_increment;
    }
    op->previous_output[1] = op->previous_output[0];
    op->previous_output[0] = output;
    return output;
}

static int32_t clamp_channel_output(int32_t output) {
    if (output > 8191) {
        return 8191;
    }
    if (output < -8192) {
        return -8192;
    }
    return output;
}

/* The discrete part saturates at each carrier, not just the final sum.
 * The original GX path keeps its rounding except in test mode. */
static int32_t carrier_sum(int32_t sum, int32_t add, uint8_t slot_output) {
    sum += add;
    if (!slot_output) return sum;
    return sum < -8192 ? -8192 : (sum > 8160 ? 8160 : sum);
}

static uint8_t lfo_amplitude_triangle(uint8_t phase) {
    return phase < 64u ? (uint8_t)((63u - phase) * 2u) :
                         (uint8_t)((phase - 64u) * 2u);
}

static uint16_t operator_amplitude_modulation(const struct ym_operator *op,
                                              uint8_t ams,
                                              uint8_t lfo_phase) {
    static const uint8_t ams_shift[4] = {7, 3, 1, 0};
    if (op->amplitude_modulation == 0u) {
        return 0u;
    }
    return (uint16_t)(lfo_amplitude_triangle(lfo_phase) >>
                      ams_shift[ams]);
}

static int32_t m1_feedback(const struct ym_operator *op, unsigned fb) {
    if (!fb) return 0;
    int64_t sum = (int64_t)op->previous_output[0] + op->previous_output[1];
    return signed_floor_shift(sum, 9u - fb);
}

/* The hardware EG counter is 12-bit and skips zero on wrap. */
static uint32_t next_eg_counter(const gmdj_ym2612 *ym) {
    if (ym->bus_clock) return ym->eg_latched;
    if (ym->eg_restart || (ym->registers[0][0x21] & 0x20u)) return 0;
    return ym->envelope_counter == 4095u ? 1u : ym->envelope_counter + 1u;
}

/* Retire the crossing after this operator has fed the mixer/modulator.
 * The discrete EG tests bit 9 in SSG mode, bits 9..4 all set otherwise.
 * The latter range is already silent, but a slow retrigger can reveal
 * the difference between starting at 1008..1022 and starting at OFF.
 * Test every scan (including M1 at CSM exit), not just the /3 pulse. */
static int finish_release(struct ym_operator *op) {
    unsigned threshold = (op->ssg_eg & 8u) ? 512u : 1008u;
    if (op->envelope_state != GMDJ_YM2612_RELEASE || op->envelope < threshold) return 0;
    op->envelope = YM_ENV_MAX;
    set_envelope_state(op, GMDJ_YM2612_OFF, 0);
    return 1;
}

/* The CSM sample just retired using all four simultaneous operators.
 * Ordinary M1 feeds the NEXT sample. Prepare its feedback after the
 * final automatic release (which can itself reset the SSG phase). */
static void resume_f3_m1(gmdj_ym2612 *ym, uint8_t lfo_phase) {
    struct ym_channel *ch = &ym->channels[2];
    struct ym_operator *op = &ch->operators[0];
    uint16_t fnum;
    uint8_t block;
    operator_frequency(ym, 2, 0, &fnum, &block);
    int32_t fb = m1_feedback(op, ym->f3_feedback);
    uint32_t inc = phase_increment_for(op, fnum, block, ch->fms, lfo_phase, ym->lfo & 8u, 1);
    run_operator(ym, op, fb, inc, operator_amplitude_modulation(op, ch->ams, lfo_phase),
                 0, ym->registers[0][0x21] & 0x38, 0);
    /* The repeat consumes this slot even when the next /3 pulse
     * isn't until later; don't consume that later slot instead. */
    if (ym->csm_repeat_mask & 1u) {
        ym->csm_repeat_mask &= ~1u;
    } else if (!finish_release(op) && ym->envelope_subcycle == 2 && !op->attack_wait) {
        envelope_step(op, next_eg_counter(ym), frequency_key_code(fnum, block), 1);
    }
}

static int32_t run_channel(gmdj_ym2612 *ym, size_t channel_index,
                           const uint8_t phases[3], uint8_t lfo_enabled) {
    struct ym_channel *channel = &ym->channels[channel_index];
    struct ym_operator *op = channel->operators;
    int32_t output[4] = {0, 0, 0, 0};
    int32_t m2 = 0;
    int32_t c1 = 0;
    int32_t c2 = 0;
    int32_t memory = 0;
    int32_t result = 0;
    uint8_t carriers = logical_carrier_mask[channel->algorithm];
    uint8_t test = ym->registers[0][0x21] & 0x38u;
    uint8_t csm = channel_index == 2u && (ym->mode & 0xc0u) == 0x80u;
    uint32_t phase_increment[4];
    uint16_t amplitude_modulation[4] = {0, 0, 0, 0};
    size_t index;
    for (index = 0; index < 4u; ++index) {
        uint16_t frequency_number;
        uint8_t block;
        uint8_t lfo_phase = phases[(channel_index == 0) + (index == 0 && !csm)];
        operator_frequency(ym, channel_index, index, &frequency_number, &block);
        if (channel->preview_mask & (1u << index)) {
            frequency_number = channel->preview_pitch[index] & 2047u;
            block = channel->preview_pitch[index] >> 11;
        }
        uint8_t sens = op[index].scan_sens;
        uint8_t fms = sens ? sens & 7u : channel->fms;
        uint8_t ams = sens ? (sens >> 4) & 3u : channel->ams;
        phase_increment[index] = phase_increment_for(
            &op[index], frequency_number, block, fms, lfo_phase,
            lfo_enabled, ym->discrete);
        /* Disabling the discrete LFO holds phase zero (maximum AM
         * attenuation). It does not bypass an operator's AM switch. */
        if (ym->discrete || lfo_enabled != 0u) {
            amplitude_modulation[index] = operator_amplitude_modulation(
                &op[index], ams, lfo_phase);
        }
    }
    unsigned fb = channel->feedback;
    if (channel->route_cut) {
        /* In GX the last channel visit reads feedback before a B0
         * latch at that visit. The low-level model already sees the
         * new feedback there. Carrier routing has the same cuts. */
        unsigned control = channel->route_cut > 3 && !ym->early_timing ?
                           channel->route_old : channel->route_new;
        fb = (control >> 3) & 7;
    }
    /* Feedback is prepared one M1 visit ahead of the carrier.
     * CSM delays M1 to line up with the other operators, but does
     * not move the feedback read. Save it even across a mode edge. */
    if (channel_index == 2 && ym->discrete) {
        unsigned prior = ym->f3_feedback;
        ym->f3_feedback = (uint8_t)fb;
        if (csm || ym->csm_leave) fb = prior;
    }
    int32_t feedback = m1_feedback(op, fb);

    uint8_t slot_output = ym->discrete || test;
    /* A mid-scan algorithm write needs both the current and prior M1.
     * Timer A synchronizes M1 with the other slots through the exit scan. */
    int sync = csm || (channel_index == 2 && ym->csm_leave);
    int32_t prior_m1 = op[0].previous_output[sync ? 0 : 1];
    /* On entry M1 has already computed this scan. Retire its output
     * without adding an extra sample to the feedback delay line. */
    int hold = channel_index == 2 && ym->csm_join;
    if (!channel_index && ym->discrete) {
        ym->f1_m1_phase = op[0].phase;
        ym->f1_m1_increment = phase_increment[0];
        ym->f1_m1_test = op[0].scan_test ? op[0].scan_test : test;
    }
    if (!hold) {
        output[0] = run_operator(ym, &op[0], feedback, phase_increment[0],
                                 amplitude_modulation[0],
                                 (uint8_t)((carriers & 1u) && !slot_output), test, csm);
    }
    if (channel->route_cut) {
        /* A B0 write can split this scan. The modulation read comes
         * two channel visits before that operator's carrier add. Use
         * the previous C1/M1 directly, not the old algorithm's MEM. */
        unsigned cut = channel->route_cut - 1;
        unsigned old = channel->route_old & 7, next = channel->route_new & 7;
        unsigned route1 = cut >= 1 ? old : next;
        unsigned route2 = cut >= 2 ? old : next;
        unsigned route3 = cut >= 3 ? old : next;
        int32_t prior_c1 = op[1].previous_output[0];
        int32_t m1 = op[0].previous_output[sync ? 0 : 1];
        m2 = (old <= 2 ? prior_c1 : 0) + (old == 1 || old == 5 ? prior_m1 : 0);
        c1 = route1 == 0 || (route1 >= 3 && route1 <= 6) ? m1 : 0;
        output[2] = run_operator(ym, &op[2], m2, phase_increment[2], amplitude_modulation[2], 0, test, csm);
        output[1] = run_operator(ym, &op[1], c1, phase_increment[1], amplitude_modulation[1], 0, test, csm);
        c2 = (route2 <= 4 ? output[2] : 0) + (route2 == 3 ? prior_c1 : 0)
             + (route2 == 2 || route2 == 5 ? m1 : 0);
        output[3] = run_operator(ym, &op[3], c2, phase_increment[3], amplitude_modulation[3], 1, test, csm);
        channel->carrier[0] = route1 == 7 ? quantize_carrier(m1) / 32 : 0;
        channel->carrier[1] = route2 >= 5 ? quantize_carrier(output[2]) / 32 : 0;
        channel->carrier[2] = route3 >= 4 ? quantize_carrier(output[1]) / 32 : 0;
        channel->carrier[3] = output[3] / 32;
        if (route1 == 7) result = quantize_carrier(m1);
        if (route2 >= 5) result = carrier_sum(result, quantize_carrier(output[2]), 1);
        if (route3 >= 4) result = carrier_sum(result, quantize_carrier(output[1]), 1);
        channel->memory = (next <= 3 ? output[1] : 0) + (next == 1 || next == 5 ? m1 : 0);
        channel->route_cut = 0;
        return carrier_sum(result, output[3], 1);
    }
    /* In the slot-oriented path ordinary M1 arrives one tick
     * behind the other operators. The synchronized F3 pulse does not
     * have this skew: delaying M1 splits a single CSM attack in two. */
    if (slot_output) {
        if (!sync)
            output[0] = op[0].previous_output[hold ? 0 : 1];
        /* Algorithm 7 still feeds back the full precision M1 result. */
        if (carriers & 1u) output[0] = quantize_carrier(output[0]);
    }

    /* Operators are evaluated as M1, M2, C1, C2. Algorithms 0-3 and 5
     * route one value through the chip's one-sample MEM delay. */
    switch (channel->algorithm) {
    case 0:
        m2 = channel->memory;
        c1 = output[0];
        break;
    case 1:
        m2 = channel->memory;
        memory = output[0];
        break;
    case 2:
        m2 = channel->memory;
        c2 = output[0];
        break;
    case 3:
        c2 = channel->memory;
        c1 = output[0];
        break;
    case 4:
        memory = channel->memory;
        c1 = output[0];
        break;
    case 5:
        m2 = channel->memory;
        memory = c1 = c2 = output[0];
        break;
    case 6:
        memory = channel->memory;
        c1 = output[0];
        break;
    default:
        memory = channel->memory;
        result = output[0];
        break;
    }

    output[2] = run_operator(ym, &op[2], m2, phase_increment[2],
                             amplitude_modulation[2],
                             (uint8_t)(carriers & 4u), test, csm);
    if (channel->algorithm <= 4u) {
        c2 += output[2];
    } else {
        result = carrier_sum(result, output[2], slot_output);
    }

    /* Keep C1's full output: a B0 edit can make yesterday's carrier
     * today's modulation input. Only the carrier sum loses low bits. */
    output[1] = run_operator(ym, &op[1], c1, phase_increment[1],
                             amplitude_modulation[1], 0, test, csm);
    if (channel->algorithm <= 3u) {
        memory += output[1];
    } else {
        result = carrier_sum(result, quantize_carrier(output[1]), slot_output);
    }

    output[3] = run_operator(ym, &op[3], c2, phase_increment[3],
                             amplitude_modulation[3],
                             (uint8_t)(carriers & 8u), test, csm);
    result = carrier_sum(result, output[3], slot_output);
    if (ym->discrete) {
        channel->carrier[0] = carriers & 1u ? output[0] / 32 : 0;
        channel->carrier[1] = carriers & 4u ? output[2] / 32 : 0;
        channel->carrier[2] = carriers & 2u ? quantize_carrier(output[1]) / 32 : 0;
        channel->carrier[3] = output[3] / 32;
    }
    channel->memory = memory;
    return result;
}

static struct ym_operator *operator_for_register(gmdj_ym2612 *ym,
                                                  uint8_t port,
                                                  uint8_t address,
                                                  struct ym_channel **channel_out) {
    uint8_t local_channel = (uint8_t)(address & 3u);
    uint8_t register_slot;
    uint8_t logical_slot;
    uint8_t channel_index;
    if (local_channel == 3u) {
        return NULL;
    }
    channel_index = (uint8_t)(local_channel + (port != 0u ? 3u : 0u));
    register_slot = (uint8_t)((address >> 2) & 3u);
    logical_slot = register_slot_to_logical[register_slot];
    *channel_out = &ym->channels[channel_index];
    return &ym->channels[channel_index].operators[logical_slot];
}

/* At a native boundary some slots have already read the new register
 * for a pending increment. F1 and the outer slots have the longest
 * overlap. Index by register position, not the logical key mask. */
static unsigned register_overlap(unsigned first, unsigned slot) {
    static const uint8_t overlap[2][4] = {{1,0,1,1}, {2,1,1,2}};
    return overlap[first][slot];
}

/* Re-evaluate just the most recent /3 pulse from its input, never
 * integrate it twice. Entering sustain occupies a slot: SL=0 may have
 * deferred the pulse entirely until this edit cancelled that transition. */
static void update_pending_rate(struct ym_operator *op, uint8_t key_code, unsigned overlap) {
    if (op->pulse_age > overlap) return;
    if (op->pulse_deferred && op->envelope_state != GMDJ_YM2612_DECAY) return;
    if (op->pulse_state == GMDJ_YM2612_SUSTAIN && op->sustain_age > op->pulse_age &&
        op->envelope_state == GMDJ_YM2612_DECAY) {
        op->pulse_state = GMDJ_YM2612_DECAY;
    }
    op->envelope = op->pulse_level;
    set_envelope_state(op, op->pulse_state, key_code);
    int crossing = op->envelope_state == GMDJ_YM2612_DECAY && at_sustain(op, 1);
    if (crossing)
        set_envelope_state(op, GMDJ_YM2612_SUSTAIN, key_code);
    op->ssg_increment = 0;
    if (!crossing || op->pulse_age != overlap)
        envelope_step(op, op->pulse_counter, key_code, 1);
    if (op->pulse_age == 2) {
        op->envelope_before_step = op->envelope;
        latch_ssg_level(op, key_code);
        op->ssg_increment = 0;
    }
}

/* SSG shape is read once per slot, not just on a /3 rate pulse.
 * With one overlapping sample the ordinary next step is sufficient.
 * With two, the address step already sees the new shape; with zero,
 * the data step still finishes the old shape. */
static void write_ssg_shape(struct ym_operator *op, uint8_t value, uint8_t code,
                            unsigned overlap, int live) {
    uint8_t previous = op->ssg_eg;
    uint8_t prior_mode = previous & 0x0bu; /* ignore attack polarity */
    uint8_t mode = value & 0x0bu;
    int attacking = op->envelope_state == GMDJ_YM2612_ATTACK;
    if (live && !overlap && !attacking && !op->ssg_holding &&
        (previous == 9 || previous == 15) && op->ssg_high_latch)
        update_ssg_envelope(op, code, 1, 0);

    /* Preserve the raw direction latch through a polarity change. */
    op->ssg_inverted ^= (uint8_t)(((previous ^ value) >> 2) & 1u);
    op->ssg_eg = value & 15u;
    if (live && attacking) {
        /* While high, saws reset phase and triangles toggle direction
         * on every slot. Replace only the overlapping clock. */
        if (overlap == 2 && op->ssg_prior_high) {
            if (prior_mode == 8 && mode != 8) op->phase += op->phase_increment;
            op->ssg_inverted ^= (prior_mode == 10) ^ (mode == 10);
        } else if (!overlap && op->ssg_high_latch) {
            if (prior_mode == 8) op->phase = 0;
            if (prior_mode == 10) op->ssg_inverted ^= 1;
            op->ssg_high_latch = 0;
        }
    } else if (live && (mode == 8 || mode == 10) &&
               (op->ssg_holding || (!(previous & 8u) && op->ssg_high_latch))) {
        /* Leaving hold, or enabling SSG on a faded carrier, clocks
         * the first repeat immediately if the high bit was latched. */
        int instant = instant_attack(op, code);
        if (overlap == 2 && op->ssg_prior_high) {
            update_ssg_envelope(op, code, 1, 0);
            if (mode == 8) op->phase = op->phase_increment;
            latch_ssg_level(op, code);
            if (!instant && op->pulse_age == 1)
                envelope_step(op, op->pulse_counter, code, 1);
        } else {
            if (!overlap) op->ssg_high_latch = 0;
            op->attack_wait = instant ? (uint8_t)(3 - overlap) : 0;
        }
        op->pulse_age = 0;
    }
    op->ssg_holding = 0;
}

static void write_operator_register(gmdj_ym2612 *ym, uint8_t port,
                                    uint8_t address, uint8_t value, unsigned overlap) {
    struct ym_channel *channel = NULL;
    struct ym_operator *op = operator_for_register(ym, port, address, &channel);
    uint8_t group = (uint8_t)(address & 0xf0u);
    if (op == NULL || channel == NULL) {
        return;
    }
    uint8_t key_code = group >= 0x50 ? current_operator_key_code(ym, channel, op) : 0;
    switch (group) {
    case 0x30:
        op->detune = (uint8_t)((value >> 4) & 7u);
        op->multiplier = (uint8_t)(value & 15u);
        refresh_channel(ym, (size_t)(channel - ym->channels));
        break;
    case 0x40:
        op->total_level = (uint8_t)(value & 0x7fu);
        break;
    case 0x50:
        op->rate_scale = (uint8_t)((value >> 6) & 3u);
        op->attack_rate = (uint8_t)(value & 0x1fu);
        set_envelope_state(op, op->envelope_state, key_code);
        break;
    case 0x60:
        op->amplitude_modulation = (uint8_t)((value >> 7) & 1u);
        op->first_decay_rate = (uint8_t)(value & 0x1fu);
        set_envelope_state(op, op->envelope_state, key_code);
        break;
    case 0x70:
        op->second_decay_rate = (uint8_t)(value & 0x1fu);
        set_envelope_state(op, op->envelope_state, key_code);
        break;
    case 0x80:
    {
        op->sustain_level = (uint8_t)((value >> 4) & 15u);
        op->release_rate = (uint8_t)(value & 15u);
        op->sustain_threshold = (uint16_t)((op->sustain_level == 15u ? 31u :
                                            op->sustain_level) * 32u);
        /* The sustain comparator is one slot ahead of rate selection.
         * A new SL can cancel a pending transition, not undo a settled one. */
        if (ym->discrete && op->key_on && op->sustain_age &&
            op->sustain_age <= overlap + 1 && !at_sustain(op, 1)) {
            if (op->attack_wait) --op->attack_wait;
            set_envelope_state(op, GMDJ_YM2612_DECAY, key_code);
        } else if (op->envelope_state == GMDJ_YM2612_DECAY &&
                   at_sustain(op, ym->discrete)) {
            /* Just like SL zero at key-on, a live SL match occupies
             * the current slot. Do not apply D2 until the next one. */
            if (ym->bus_clock && op->key_on) op->attack_wait = 2;
            set_envelope_state(op, GMDJ_YM2612_SUSTAIN, key_code);
        } else {
            set_envelope_state(op, op->envelope_state, key_code);
        }
        break;
    }
    case 0x90:
        write_ssg_shape(op, value, key_code, overlap, ym->discrete && op->key_on);
        break;
    default:
        return;
    }
    if (!ym->discrete || group < 0x50) return;
    if (op->pulse_age) update_pending_rate(op, key_code, overlap);
    /* Only repeating SSG shapes can re-key on the high bit while
     * attack is still running. A write to AR alone is not a key-on. */
    if (group == 0x50 && op->key_on && op->ssg_high_latch &&
        op->envelope_state == GMDJ_YM2612_ATTACK && op->effective_rate >= 62 &&
        (op->ssg_eg & 9u) == 8u) {
        if (overlap == 2) {
            restart_envelope(op, key_code);
            op->ssg_high_latch = 0;
        } else {
            op->attack_wait = (uint8_t)(3 - overlap);
        }
    }
}

static void write_frequency(gmdj_ym2612 *ym, uint8_t port,
                            uint8_t address, uint8_t value) {
    uint8_t local_channel = (uint8_t)(address & 3u);
    uint8_t channel_index;
    struct ym_channel *channel;
    if (local_channel == 3u) {
        return;
    }
    channel_index = (uint8_t)(local_channel + (port != 0u ? 3u : 0u));
    channel = &ym->channels[channel_index];
    /* The discrete OPN2 has one A4 latch across both banks. Only the
     * low-byte write selects the destination. Keep v0.20's per-bank
     * model, and leave F3's separate AC latch untouched. */
    uint8_t *latch = &ym->frequency_high[ym->discrete ? 0u : port];
    if ((address & 4u) != 0u) {
        *latch = (uint8_t)(value & 0x3fu);
    } else {
        uint8_t high = *latch;
        channel->frequency_number = (uint16_t)(((uint16_t)(high & 7u) << 8) | value);
        channel->block = (uint8_t)((high >> 3) & 7u);
        refresh_channel(ym, channel_index);
    }
}

static void write_special_frequency(gmdj_ym2612 *ym, uint8_t address,
                                    uint8_t value) {
    uint8_t index = (uint8_t)(address & 3u);
    if (index >= 3u) {
        return;
    }
    if ((address & 4u) != 0u) {
        ym->special_frequency_high = (uint8_t)(value & 0x3fu);
    } else {
        uint8_t high = ym->special_frequency_high;
        ym->special_frequency_number[index] =
            (uint16_t)(((uint16_t)(high & 7u) << 8) | value);
        ym->special_block[index] = (uint8_t)((high >> 3) & 7u);
        refresh_channel(ym, 2u);
    }
}

static void write_channel_register(gmdj_ym2612 *ym, uint8_t port,
                                   uint8_t address, uint8_t value) {
    uint8_t local_channel = (uint8_t)(address & 3u);
    uint8_t channel_index;
    struct ym_channel *channel;
    if (local_channel == 3u) {
        return;
    }
    channel_index = (uint8_t)(local_channel + (port != 0u ? 3u : 0u));
    channel = &ym->channels[channel_index];
    if ((address & 0xfcu) == 0xb0u) {
        channel->algorithm = (uint8_t)(value & 7u);
        channel->feedback = (uint8_t)((value >> 3) & 7u);
    } else if ((address & 0xfcu) == 0xb4u) {
        channel->pan_left = (uint8_t)((value >> 7) & 1u);
        channel->pan_right = (uint8_t)((value >> 6) & 1u);
        channel->ams = (uint8_t)((value >> 4) & 3u);
        channel->fms = (uint8_t)(value & 7u);
    }
}

static void begin_key_on(struct ym_operator *op, uint8_t key_code) {
    op->pulse_age = 0;
    op->ssg_prior_high = 0;
    op->manual_release = YM_NO_MANUAL_RELEASE;
    op->phase = 0u;
    op->ssg_inverted = (uint8_t)((op->ssg_eg >> 2) & 1u);
    op->ssg_holding = 0u;
    restart_envelope(op, key_code);
    op->sustain_age = 0;
    op->envelope_before_step = op->envelope;
    op->ssg_increment = 0;
}

/* A manual key edge replaces the last slot's envelope update. Attack
 * requires a held key. Decay and sustain still contribute their rate
 * pulse, but only AFTER SSG inversion has been removed. Reversing that
 * order starts a release on the wrong side of the step. */
static void prepare_manual_release(struct ym_operator *op, uint8_t key_code, int gx) {
    uint16_t previous = op->envelope_before_step;
    op->manual_release = YM_MANUAL_RELEASE;
    if (!(op->ssg_eg & 8u)) {
        if (op->envelope < previous) op->envelope = previous;
        return;
    }
    /* On a falling manual key the GX direction clock still sees the
     * old gate. For alternating repeats (A and E) at the boundary,
     * release the newly inverted level. A slow attack can remain at
     * exactly 512 for several scans: this selects 0 instead of 512
     * or vice versa. Don't advance the persistent direction twice. */
    int inverted = op->ssg_inverted;
    if (gx && previous >= 512u && (op->ssg_eg & 0x0bu) == 0x0au)
        inverted ^= 1;
    uint16_t level = inverted ? (512u - previous) & YM_ENV_MAX : previous;
    if (!(op->ssg_eg & 1u) && previous >= 512u) {
        /* An already latched repeat is not cancelled by the falling
         * key. A saw resets phase, an alternating shape preserves it. */
        if (!(op->ssg_eg & 2u)) op->phase = 0;
        /* Even when the previous slot was still in decay, a slow
         * repeat takes the attack slot before entering release. */
        int fast = instant_attack(op, key_code);
        if (fast) level = 0;
        if (op->envelope_state == GMDJ_YM2612_ATTACK || (gx && !fast))
            op->manual_release = YM_RELEASE_ON_REPEAT;
    }
    /* Removing inversion can itself yield 512. In that case no
     * decay step was applied, so this isn't a crossing sample. */
    if (level >= 512u) op->ssg_increment = 0;
    op->envelope = (uint16_t)(level + op->ssg_increment);
    op->ssg_inverted = 0;
}

/* Both the manual key register and a Timer A pulse release the audible
 * SSG level. Convert before changing state: RELEASE itself is never
 * inverted. A timer pulse can leave one last high-attenuation sample
 * in the modulation path. finish_release retires it after output. */
static void release_key(struct ym_operator *op, uint8_t key_code, int keep_crossing) {
    op->pulse_age = 0;
    op->sustain_age = 0;
    if (op->envelope_state == GMDJ_YM2612_OFF ||
        op->envelope_state == GMDJ_YM2612_RELEASE) return;
    op->envelope = effective_envelope(op, 0);
    op->ssg_inverted = 0u;
    op->ssg_holding = 0u;
    if (!keep_crossing && (op->ssg_eg & 8u) != 0u && op->envelope >= 512u &&
        !(op->manual_release && op->envelope_state == GMDJ_YM2612_ATTACK)) {
        op->envelope = YM_ENV_MAX;
        set_envelope_state(op, GMDJ_YM2612_OFF, key_code);
    } else {
        set_envelope_state(op, GMDJ_YM2612_RELEASE, key_code);
    }
}

static void write_key(gmdj_ym2612 *ym, uint8_t value, int delayed_m1) {
    uint8_t code = (uint8_t)(value & 7u);
    uint8_t channel_index;
    uint8_t key_code;
    size_t index;
    struct ym_channel *channel;
    if (code == 3u || code == 7u) {
        return;
    }
    channel_index = code >= 4u ? (uint8_t)(code - 1u) : code;
    channel = &ym->channels[channel_index];
    /* Ordinary M1 already runs a scan ahead. In CSM the four outputs
     * line up, revealing the extra scan before M1 reads a manual key. */
    int csm = ym->discrete && channel_index == 2 && (ym->mode & 0xc0) == 0x80;
    if (csm && !delayed_m1) ym->csm_m1 = value;
    for (index = csm && !delayed_m1; index < (delayed_m1 ? 1 : YM_OPERATORS); ++index) {
        struct ym_operator *op = &channel->operators[index];
        uint8_t on = (uint8_t)((value >> (4u + index)) & 1u);
        /* The effective gate is manual OR Timer A. Changing the source
         * of a held key does not restart its phase or envelope. */
        if (csm && (ym->csm_key_off_pending || ym->csm_release)) {
            op->key_on = on;
            continue;
        }
        uint16_t frequency_number;
        uint8_t block;
        operator_frequency(ym, channel_index, index, &frequency_number, &block);
        key_code = frequency_key_code(frequency_number, block);
        if (on != 0u && op->key_on == 0u) {
            /* Retrigger supersedes a coincident release step, even
             * if that step would have crossed the silence threshold. */
            if (op->manual_release ||
                (ym->discrete && op->envelope_state == GMDJ_YM2612_RELEASE))
                op->envelope = op->envelope_before_step;
            op->key_on = 1u;
            begin_key_on(op, key_code);
            op->ssg_high_latch = 0;
            /* Even an instant attack occupies a slot. SL zero needs
             * one more slot to go from decay to sustain. */
            if (ym->discrete && !op->envelope)
                op->attack_wait = 2u + (op->sustain_threshold == 0);
        } else if (on == 0u && op->key_on != 0u) {
            if (ym->discrete)
                prepare_manual_release(op, key_code, ym->bus_clock && !ym->early_timing);
            op->key_on = 0u;
            op->attack_wait = 0;
            /* A release that just crossed into silence has one last
             * output. Test the level before the overlapping EG pulse. */
            int crossed = op->ssg_increment && op->envelope >= 512 &&
                          op->envelope - op->ssg_increment < 512;
            /* At zero attenuation the attack-to-decay latch trails
             * the final /3 pulse. Inversion can expose level 512 for
             * that slot, unlike a note already settled in decay. */
            int just_attacked = op->pulse_age == 2 && op->pulse_state == GMDJ_YM2612_ATTACK &&
                                !op->envelope_before_step;
            /* An instant SSG repeat already reads as decay here, but
             * key-off still sees its last attack slot. An inverted
             * level of zero gives one output at 512 before OFF. */
            int just_repeated = op->ssg_prior_high && (op->ssg_eg & 9u) == 8u &&
                                !op->envelope_before_step;
            int repeating = op->manual_release == YM_RELEASE_ON_REPEAT || just_repeated;
            release_key(op, key_code, ym->discrete && (crossed || just_attacked || repeating));
        }
    }
}

static void csm_key_on(gmdj_ym2612 *ym) {
    size_t index;
    struct ym_channel *channel = &ym->channels[2];
    for (index = 0; index < YM_OPERATORS; ++index) {
        struct ym_operator *op = &channel->operators[index];
        uint16_t frequency_number;
        uint8_t block;
        operator_frequency(ym, 2u, index, &frequency_number, &block);
        uint8_t key_code = frequency_key_code(frequency_number, block);
        if (!op->key_on) {
            if (!ym->csm_key_off_pending) {
                /* A fresh attack replaces a coincident release pulse.
                 * finish_release may already have retired the high
                 * value as OFF. The key strobe still sees the pre-step
                 * value, not the silence sentinel, on that scan. */
                if (ym->discrete && (op->envelope_state == GMDJ_YM2612_RELEASE ||
                    (op->envelope_state == GMDJ_YM2612_OFF && (op->ssg_eg & 8) &&
                     op->ssg_high_latch && op->envelope_before_step >= 512)))
                    op->envelope = op->envelope_before_step;
                begin_key_on(op, key_code);
                op->ssg_high_latch = 0;
            } else if (op->envelope_state != GMDJ_YM2612_ATTACK) {
                /* Consecutive pulses: resolve the previous crossing
                 * before latching TL again, without a release slot. */
                update_ssg_envelope(op, key_code, ym->discrete, ym->bus_clock);
                /* A held SSG normally clamps to silence. A continuous
                 * load replaces that clamp with the next TL value. */
                if (op->ssg_holding) op->envelope = 0u;
            }
        }
        /* In CSM the pulse loads TL into the envelope itself. A held
         * manual key blocks the attack but not this level strobe. */
        uint8_t level = ym->csm_level[index];
        uint8_t tl = level ? level & 127u : op->total_level;
        if (ym->discrete && op->key_on && !(op->ssg_eg & 8u)) {
            /* On a held note the strobe precedes this slot's signed
             * EG increment. ORing the updated value instead can
             * double the attenuation when an attack crosses a bit. */
            unsigned before = op->envelope_before_step;
            int change = (int)op->envelope - (int)before;
            op->envelope = ((before | (tl << 3)) + change) & YM_ENV_MAX;
            if (change < 0 && op->envelope)
                set_envelope_state(op, GMDJ_YM2612_ATTACK, key_code);
        } else {
            op->envelope |= (uint16_t)(tl << 3);
        }
        if (!ym->discrete) continue;
        /* GX reads the direction after a fresh TL crossing on an
         * instant attack. The low-level model and unbuffered chip API
         * read it before. Slow attacks and held pulses already clock
         * the direction in update_ssg_envelope. */
        if (ym->bus_clock && !ym->early_timing && !op->key_on &&
            !ym->csm_key_off_pending && op->envelope_state != GMDJ_YM2612_ATTACK &&
            (op->ssg_eg & 0x0au) == 0x0au && op->envelope >= 512u)
            op->ssg_inverted ^= 1u;
        /* An instant attack writes zero BEFORE the TL strobe. If the
         * result is nonzero the EG hasn't reached decay yet. A high
         * SSG level instead needs the repeat/hold check at key-off. */
        if (tl && !op->key_on && !ym->csm_key_off_pending &&
            (!(op->ssg_eg & 8u) || tl < 64))
            set_envelope_state(op, GMDJ_YM2612_ATTACK, key_code);
        /* A manual attack one slot earlier is already in decay but
         * has not compared the new level with SL zero yet. */
        if (op->key_on && op->attack_wait == 2 &&
            op->envelope_state == GMDJ_YM2612_SUSTAIN && !at_sustain(op, 1)) {
            --op->attack_wait;
            set_envelope_state(op, GMDJ_YM2612_DECAY, key_code);
        }
    }
}

static void csm_key_off(gmdj_ym2612 *ym) {
    size_t index;
    struct ym_channel *channel = &ym->channels[2];
    for (index = 0; index < YM_OPERATORS; ++index) {
        struct ym_operator *op = &channel->operators[index];
        uint16_t frequency_number;
        uint8_t block;
        operator_frequency(ym, 2u, index, &frequency_number, &block);
        if (op->key_on == 0u) {
            /* Just like a manual key-off, a falling timer gate cannot
             * clock another attack increment on the way out. */
            if (ym->discrete && op->envelope_state == GMDJ_YM2612_ATTACK)
                op->envelope = op->envelope_before_step;
            if ((op->ssg_eg & 9u) == 8u && op->envelope >= 512u &&
                (ym->csm_release ? (ym->csm_fast_mask & (1u << index)) :
                                   op->envelope_state != GMDJ_YM2612_ATTACK)) {
                /* The CSM level crossed the SSG boundary on the same
                 * tick as key-off. The repeat wins before release.
                 * Non-alternating shapes also retrigger phase. */
                if (!(op->ssg_eg & 2u)) op->phase = 0u;
                op->envelope = 0u;
                op->ssg_inverted = 0u;
                ym->csm_repeat_mask |= (uint8_t)(1u << index);
            } else if (ym->discrete && (op->ssg_eg & 9u) == 8u &&
                       op->envelope >= 512u && op->envelope_state == GMDJ_YM2612_ATTACK) {
                /* A slow repeat also occupies the release slot. It
                 * resets saw phase, but does not zero the envelope. */
                op->manual_release = YM_RELEASE_ON_REPEAT;
                if (!(op->ssg_eg & 2u)) op->phase = 0;
            }
            release_key(op, frequency_key_code(frequency_number, block), ym->discrete);
        }
    }
}

static void write_mode(gmdj_ym2612 *ym, uint8_t value) {
    uint8_t previous = ym->mode;
    if ((value & 0x10u) != 0u) {
        ym->status &= (uint8_t)~1u;
    }
    if ((value & 0x20u) != 0u) {
        ym->status &= (uint8_t)~2u;
    }
    if ((value & 0xc0u) != 0x80u && ym->csm_key_off_pending != 0u && !ym->csm_leave) {
        csm_key_off(ym);
        ym->csm_key_off_pending = 0u;
    }
    ym->mode = value;
    if ((value & 1u) != 0u && (previous & 1u) == 0u) {
        ym->timer_a_counter = ym->timer_a_value;
    }
    if ((value & 2u) != 0u && (previous & 2u) == 0u) {
        ym->timer_b_counter = ym->timer_b_value;
        ym->timer_b_prescaler = 0u;
    }
    if (((value ^ previous) & 0xc0u) != 0u) {
        refresh_channel(ym, 2u);
    }
    /* The F3 strobe follows Timer A's reload signal, including the
     * rising load edge. A period change alone is NOT another pulse.
     * Loading does not set the overflow flag or advance the counter. */
    if ((value & 0xc1u) == 0x81u && !(previous & 1u) && !ym->csm_key_off_pending) {
        csm_key_on(ym);
        ym->csm_key_off_pending = 1u;
    }
}

static void timer_step(gmdj_ym2612 *ym) {
    uint8_t csm_was_pending = ym->csm_key_off_pending;
    uint8_t csm_overflow = 0u;
    if ((ym->mode & 1u) != 0u) {
        if (++ym->timer_a_counter >= 1024u) {
            ym->timer_a_counter = ym->timer_a_value;
            if ((ym->mode & 4u) != 0u) {
                ym->status |= 1u;
            }
            if ((ym->mode & 0xc0u) == 0x80u && !ym->csm_stop_early) {
                /* Consecutive pulses hold the same key but still clock TL. */
                csm_key_on(ym);
                csm_overflow = 1u;
            }
        }
    }
    if ((ym->mode & 2u) != 0u && ++ym->timer_b_prescaler >= 16u) {
        ym->timer_b_prescaler = 0u;
        if (++ym->timer_b_counter >= 256u) {
            ym->timer_b_counter = ym->timer_b_value;
            if ((ym->mode & 8u) != 0u) {
                ym->status |= 2u;
            }
        }
    }
    if (csm_was_pending != 0u && csm_overflow == 0u) {
        if (ym->discrete && !ym->csm_leave) {
            /* Release can wait for the manual key, but not for another
             * rate write. SSG repeat tests AR again after the TL load. */
            struct ym_channel *channel = &ym->channels[2];
            ym->csm_fast_mask = 0;
            for (unsigned i = 0; i < YM_OPERATORS; ++i) {
                struct ym_operator *op = &channel->operators[i];
                uint8_t code = current_operator_key_code(ym, channel, op);
                if (instant_attack(op, code))
                    ym->csm_fast_mask |= (uint8_t)(1u << i);
            }
            ym->csm_release = 1;
        } else csm_key_off(ym);
    }
    ym->csm_key_off_pending = csm_overflow;
}

size_t gmdj_ym2612_size(void) {
    return sizeof(gmdj_ym2612);
}

gmdj_ym2612 *gmdj_ym2612_init(void *memory, size_t size) {
    gmdj_ym2612 *ym;
    if (memory == NULL || size < sizeof(gmdj_ym2612)) {
        return NULL;
    }
    ym = (gmdj_ym2612 *)memory;
    gmdj_ym2612_reset(ym);
    return ym;
}

static void reset_chip(gmdj_ym2612 *ym, uint8_t discrete) {
    size_t channel_index;
    size_t operator_index;
    if (ym == NULL) {
        return;
    }
    memset(ym, 0, sizeof(*ym));
    ym->discrete = discrete;
    ym->dac_data = 0x80u;
    ym->converter.data = 0x80u;
    memset(ym->converter.pan, 0xc0, sizeof(ym->converter.pan));
    for (channel_index = 0; channel_index < YM_CHANNELS; ++channel_index) {
        struct ym_channel *channel = &ym->channels[channel_index];
        for (operator_index = 0; operator_index < YM_OPERATORS; ++operator_index) {
            struct ym_operator *op = &channel->operators[operator_index];
            op->envelope = YM_ENV_MAX;
            /* Reset leaves SL at zero, even if a partial patch never
             * writes $80. Keep the historical v0.20 decay default. */
            op->sustain_threshold = discrete ? 0u : YM_ENV_MAX;
            op->envelope_state = GMDJ_YM2612_OFF;
            op->rate_row = 18u;
        }
    }
}

void gmdj_ym2612_reset(gmdj_ym2612 *ym) {
    reset_chip(ym, 0);
}

void gmdj_ym2612_reset_discrete(gmdj_ym2612 *ym) {
    if (!ym) return;
    reset_chip(ym, 1);
    /* The discrete native boundary includes two divider clocks:
     * one from reset and one for the first slot to be rendered. */
    ym->lfo_divider = 2;
}

void gmdj_ym2612_reset_discrete_bus(gmdj_ym2612 *ym) {
    if (!ym) return;
    gmdj_ym2612_reset_discrete(ym);
    /* Slot zero reads the count before the end-of-scan increment.
     * The player's operator epoch is one scan before its bus epoch. */
    ym->lfo_divider = 1;
    ym->bus_clock = 1;
}

void gmdj_ym2612_preroll_discrete(gmdj_ym2612 *ym, uint32_t samples) {
    if (!ym || !ym->discrete || !samples) return;
    /* The EG skips count zero, whereas the free-running disabled LFO
     * wraps every 108 samples. Reducing both by the EG period alone
     * changes the first tremolo cycle. Unkeyed detuned phases advance
     * too; a global test write may expose them before the first key. */
    uint32_t skip = samples > 2 ? samples - 2 : 0;
    uint32_t pulses = skip / 3u;
    ym->envelope_counter = pulses ? 1u + (pulses - 1u) % 4095u : 0u;
    ym->envelope_subcycle = (uint8_t)(skip % 3u);
    if (ym->bus_clock) {
        /* The leading slots already read the next rate count. */
        ym->eg_serial = ym->eg_latched = (uint16_t)ym->envelope_counter;
        if (ym->envelope_subcycle)
            ym->eg_serial = ym->eg_latched = ym->eg_serial % 4095u + 1u;
    }
    ym->lfo_divider = (uint8_t)((ym->lfo_divider + skip) % lfo_period[0]);
    for (unsigned c = 0; c < YM_CHANNELS; ++c) {
        for (unsigned i = 0; i < YM_OPERATORS; ++i) {
            struct ym_operator *op = &ym->channels[c].operators[i];
            op->phase += skip * op->phase_increment;
        }
    }
    /* Fill both stages of the envelope history normally. */
    int32_t channels[6], left, right;
    for (uint32_t n = skip; n < samples; ++n)
        gmdj_ym2612_step(ym, channels, &left, &right);
}

/* The subcounter runs even with the LFO disabled. A new speed can
 * match its current bits; it does not undo an already clocked carry. */
static void lfo_compare(uint8_t control, uint8_t *divider, uint8_t *phase) {
    uint8_t mask = lfo_period[control & 7u];
    if ((*divider & mask) == mask) {
        *divider = 0;
        if (control & 8u) *phase = (*phase + 1u) & 127u;
    }
}

/* Native slots read the LFO on the same staggered grid as the EG.
 * The shortest period is five samples. */
static void lfo_slots(const gmdj_ym2612 *ym, uint8_t phases[3]) {
    uint8_t phase = ym->lfo_phase;
    uint8_t divider = ym->lfo_divider;
    phases[0] = phase;
    for (unsigned i = 1; i < 3; ++i) {
        ++divider;
        lfo_compare(ym->lfo, &divider, &phase);
        phases[i] = phase;
    }
}

static void write_discrete_lfo(gmdj_ym2612 *ym, uint8_t value) {
    uint8_t before[3], after[3];
    lfo_slots(ym, before);
    ym->lfo = value;
    if (!(value & 8u)) ym->lfo_phase = 0;
    lfo_compare(value, &ym->lfo_divider, &ym->lfo_phase);
    lfo_slots(ym, after);

    /* A write can still change the one or two phase increments
     * pending for F1 and M1, without resetting oscillator phase. */
    for (unsigned c = 0; c < YM_CHANNELS; ++c) {
        uint8_t fms = ym->channels[c].fms;
        if (!fms || (c == 2 && (ym->mode & 0xc0u) == 0x80u)) continue;
        for (unsigned i = 0; i < (c ? 1u : 4u); ++i) {
            struct ym_operator *op = &ym->channels[c].operators[i];
            uint16_t fnum;
            uint8_t block;
            operator_frequency(ym, c, i, &fnum, &block);
            for (int j = 0; j < (c == 0) + (i == 0); ++j) {
                if ((before[j] >> 2) == (after[j] >> 2)) continue;
                op->phase -= phase_increment_for(op, fnum, block, fms, before[j], 1, 1);
                op->phase += phase_increment_for(op, fnum, block, fms, after[j], 1, 1);
            }
        }
    }
}

void gmdj_ym2612_preview_test(gmdj_ym2612 *ym, uint8_t value, unsigned slot, unsigned ahead) {
    if (!ym || !ym->discrete || slot < 1 || slot > 24 || ahead > 2) return;
    if (!ahead) {
        unsigned later = (0xffffffu << slot) & 0xffffffu;
        if (value & 32) ym->eg_test_slots |= later;
        else ym->eg_test_slots &= ~later;
        return;
    }
    /* Ordinary F1 M1 wraps into the next scan. A write in the first
     * four slots can reach its sign/phase tests after evaluation but
     * before feedback, modulation or the delayed carrier consume it. */
    unsigned sign_slot = 5u - ym->early_timing;
    if (ahead == 2 && slot < 5) {
        struct ym_operator *op = &ym->channels[0].operators[0];
        unsigned mask = slot < sign_slot ? 24 : 8;
        unsigned changed = (ym->f1_m1_test ^ value) & mask;
        if (changed & 16) {
            int32_t sample = op->previous_output[0];
            op->previous_output[0] = sample + (sample < 0 ? 8192 : -8192);
        }
        if (changed & 8) {
            uint32_t before = (ym->f1_m1_test & 8) ? 0 : ym->f1_m1_phase;
            if (op->phase == before + ym->f1_m1_increment)
                op->phase = ((value & 8) ? 0 : ym->f1_m1_phase) + ym->f1_m1_increment;
        }
        ym->f1_m1_test ^= changed;
    }
    /* The EG bypass samples $21 four clocks before the phase test.
     * LLE reads sign one clock before phase; GX uses the same clock.
     * F1 wraps; ordinary M1 is ahead of CSM M1 by one scan. */
    for (unsigned ch = 0; ch < 6; ++ch) {
        int synced = ch == 2 && (ym->mode & 0xc0) == 0x80;
        for (unsigned pos = 0; pos < 4; ++pos) {
            int lead = 1 + (ch == 0) + (pos == 0 && !synced);
            int read = (lead - (int)ahead)*24 + (int)ch + 6*(int)pos;
            unsigned mask = (read+1 > (int)slot ? 32 : 0) | (read+5 > (int)slot ? 8 : 0)
                          | (read + (int)sign_slot > (int)slot ? 16 : 0);
            if (!mask) continue;
            struct ym_operator *op = &ym->channels[ch].operators[register_slot_to_logical[pos]];
            uint8_t old = op->scan_test ? op->scan_test : ym->registers[0][0x21];
            op->scan_test = 128 | (old & ~mask) | (value & mask);
        }
    }
}

void gmdj_ym2612_scan_mode(gmdj_ym2612 *ym, uint8_t value, unsigned slot, unsigned ahead) {
    if (!ym || slot < 1 || slot > 24 || ahead > 2) return;
    if (!ym->discrete) {
        if (!ahead) gmdj_ym2612_write(ym, 0, 0x27, value);
        return;
    }
    struct ym_channel *ch = &ym->channels[2];
    unsigned before = ym->mode & 0xc0, after = value & 0xc0;
    if ((!before) != (!after)) {
        /* Split pitch is selected at the F-number fetch (slots 1, 7,
         * 13); C2 always reads the ordinary A2 latch. */
        for (unsigned pos = 0; pos < 3; ++pos) {
            if (ahead + (slot >= 1 + 6*pos) > 1u + (pos == 0)) continue;
            unsigned op = register_slot_to_logical[pos], i = special_map[op];
            ch->preview_pitch[op] = (value & 0xc0) ?
                (ym->special_block[i] << 11) | ym->special_frequency_number[i] :
                (ch->block << 11) | ch->frequency_number;
            ch->preview_mask |= 1u << op;
        }
    }
    if (before == 0x80 && after != 0x80) {
        /* A stop before slot 2 cancels the pending pulse. Otherwise
         * let that pulse finish, even if TL has already switched. */
        if (!ahead) ym->csm_leave = 1;
        if (ahead == 1) {
            ym->csm_stop_early = slot < 2;
            for (unsigned pos = 0; pos < 4; ++pos) {
                struct ym_operator *op = &ch->operators[register_slot_to_logical[pos]];
                if (slot < 3 + 6*pos) op->scan_level = 128u | op->total_level;
            }
        }
    }
    if (after == 0x80 && (value & 1) && !(ym->mode & 1)) {
        if (before != 0x80 && ahead + (slot >= 2) == 1) ym->csm_join = 1;
        /* The output level reads CSM at slots 3, 9, 15 and 21,
         * before the bus latch. The first operator runs a scan ahead.
         * Timer A samples load earlier, at slot 2. */
        for (unsigned pos = 0; pos < 4; ++pos) {
            if (ahead + (slot >= 3 + 6*pos) <= 1u + (pos == 0))
                ch->operators[register_slot_to_logical[pos]].scan_level = 128;
        }
        if (!ahead && slot >= 2) {
            ym->csm_load_late = value;
            return;
        }
    }
    if (!ahead) gmdj_ym2612_write(ym, 0, 0x27, value);
}

void gmdj_ym2612_preview_pitch(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                               uint8_t value, unsigned slot, unsigned ahead) {
    if (!ym || !ym->discrete || port > 1 || slot < 1 || slot > 24 || ahead > 2) return;
    int split = !port && address >= 0xa8 && address <= 0xaa;
    if (split) {
        if (!(ym->mode & 0xc0)) return;
    } else if (address < 0xa0 || address > 0xa2 || !ahead) return;
    /* A8/A9/AA latch at channel positions 0/1/2 respectively, but
     * their consumers are three different operators, all on F3. */
    unsigned target = port * 3u + (address & 3u);
    unsigned lane = split ? 2u : target;
    struct ym_channel *channel = &ym->channels[lane];
    /* Data becomes visible at the next occurrence of this channel,
     * strictly after the write. Each slot fetches frequency one clock
     * before its increment, before that clock's register write. */
    unsigned latch = slot + 1 + (target + 5 - slot % 6) % 6;
    for (unsigned pos = 0; pos < 4; ++pos) {
        unsigned op = register_slot_to_logical[pos];
        if (split) {
            if (op == 3 || special_map[op] != target) continue;
        } else if (lane == 2 && (ym->mode & 0xc0) && op != 3) continue;
        unsigned read = lane + 6 * pos;
        unsigned scan = (latch + 2 + 23 - read) / 24;
        /* Only ordinary M1 has the extra scan of lead. */
        unsigned lead = 1u + (lane == 0) + (!op && !(split && (ym->mode & 0xc0) == 0x80));
        if (ahead && scan + ahead <= lead) {
            uint8_t high = split ? ym->special_frequency_high : ym->frequency_high[0];
            channel->preview_pitch[op] = (uint16_t)((high << 8) | value);
            channel->preview_mask |= (uint8_t)(1u << op);
        } else if (!ahead && scan > lead) {
            /* A late A9 can miss the synchronized M1 read. */
            channel->preview_pitch[op] = (ym->special_block[target] << 11) |
                                          ym->special_frequency_number[target];
            channel->preview_mask |= (uint8_t)(1u << op);
        }
    }
}

/* DT/MUL, TL and SSG-EG latches are visited every 12 slots. Phase and
 * envelope preparation sample before the write, so the last usable latch is 12
 * clocks before the operator's 24-slot read. Relative to this step:
 * negative means already visible, zero means newly visible, +1 is late. */
static int operator_scan(const gmdj_ym2612 *ym, unsigned lane, unsigned pos,
                         unsigned slot, unsigned ahead) {
    unsigned read = lane + 6 * pos;
    unsigned arrival = (slot + 36 - read) / 24;
    /* CSM aligns M1 with the other operators for DT/MUL as well
     * as the level, rate and SSG latches. */
    int synced = lane == 2 && (ym->mode & 0xc0) == 0x80;
    unsigned lead = 1u + (lane == 0) + (pos == 0 && !synced);
    return (int)(arrival + ahead) - (int)lead;
}

void gmdj_ym2612_preview_route(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                               uint8_t value, unsigned slot, unsigned ahead) {
    if (!ym || !ym->discrete || port > 1 || address < 0xb0 || address > 0xb2 ||
        slot < 1 || slot > 24 || ahead > 2) return;
    unsigned lane = port * 3u + (address & 3u);
    struct ym_channel *ch = &ym->channels[lane];
    unsigned old = ch->algorithm | (ch->feedback << 3);
    if (old == (value & 63)) return;
    /* Latch on the next channel visit, after that visit's reads. Count
     * visits from M2 modulation through M1 feedback. F1 wraps one scan
     * earlier. The new routing may already cover the whole step before
     * the corresponding bus write is committed. */
    int cut = (int)((slot + 6 - lane) / 6 + 4 * ahead) - 4 * (1 + (lane == 0));
    if (cut > 3) return;
    if (cut < 0) {
        if (!ahead) return;
        old = value;
        cut = 0;
    }
    ch->route_cut = (uint8_t)(cut + 1);
    ch->route_old = (uint8_t)old;
    ch->route_new = value;
}

void gmdj_ym2612_preview_sensitivity(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                                     uint8_t value, unsigned slot, unsigned ahead) {
    if (!ym || !ym->discrete || port > 1 || address < 0xb4 || address > 0xb6 ||
        slot < 1 || slot > 24 || ahead > 2) return;
    unsigned lane = port * 3u + (address & 3u);
    if (lane == 2 && (ym->mode & 0xc0) == 0x80) return;
    struct ym_channel *ch = &ym->channels[lane];
    /* Sensitivities are sampled before the channel latch is updated.
     * Channel registers recur every six slots, not twelve like DT/MUL. */
    for (unsigned pos = 0; pos < 4; ++pos) {
        unsigned read = lane + 6 * pos;
        unsigned arrival = (slot + 30 - read) / 24;
        unsigned lead = 1u + (lane == 0) + (pos == 0);
        struct ym_operator *op = &ch->operators[register_slot_to_logical[pos]];
        if (ahead && arrival + ahead <= lead) op->scan_sens = 128u | (value & 0x37);
        if (!ahead && arrival > lead) op->scan_sens = 128u | (ch->ams << 4) | ch->fms;
    }
}

void gmdj_ym2612_preview_mul(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                             uint8_t value, unsigned slot, unsigned ahead) {
    if (!ym || !ym->discrete || port > 1 || (address & 0xf0) != 0x30 ||
        (address & 3) == 3 || slot < 1 || slot > 24 || ahead > 2) return;
    unsigned lane = port * 3u + (address & 3u);
    unsigned pos = (address >> 2) & 3;
    struct ym_operator *op = &ym->channels[lane].operators[register_slot_to_logical[pos]];
    int scan = operator_scan(ym, lane, pos, slot, ahead);
    if (ahead && scan <= 0) op->scan_mul = 128u | value;
    if (!ahead && scan > 0) op->scan_mul = 128u | (op->detune << 4) | op->multiplier;
}

void gmdj_ym2612_preview_tl(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                            uint8_t value, unsigned slot, unsigned ahead) {
    if (!ym || !ym->discrete || port > 1 || (address & 0xf0) != 0x40 ||
        (address & 3) == 3 || slot < 1 || slot > 24 || ahead > 2) return;
    unsigned lane = port * 3u + (address & 3u);
    unsigned pos = (address >> 2) & 3;
    struct ym_operator *op = &ym->channels[lane].operators[register_slot_to_logical[pos]];
    int scan = operator_scan(ym, lane, pos, slot, ahead);
    uint8_t *level = &op->scan_level;
    if (lane == 2 && (ym->mode & 0xc0) == 0x80) {
        /* Timer A takes TL into the EG, not the output adder. */
        level = &ym->csm_level[register_slot_to_logical[pos]];
    }
    if (ahead && scan <= 0) *level = 128u | value;
    if (!ahead && scan > 0) *level = 128u | op->total_level;
}

/* A scheduled shape write is already aligned to the operator read.
 * An ordinary decay or a held SSG level can already have bit 9 set.
 * That bit did not request a repeat or mute under the new shape. Let
 * the next scan latch it, including the rate for an instant restart. */
static void scan_ssg_shape(struct ym_operator *op, uint8_t value, uint8_t code) {
    if (op->ssg_eg == (value & 15u)) return;
    /* A pending repeat still uses the OLD saw/triangle for phase and
     * direction. Consume it once, before changing the output polarity. */
    if (op->key_on && op->ssg_high_latch && (op->ssg_eg & 9u) == 8u) {
        update_ssg_envelope(op, code, 1, 1);
        op->ssg_high_latch = 0;
    }
    int relatch = (value & 8u) && (!(op->ssg_eg & 8u) || op->ssg_holding);
    write_ssg_shape(op, value, code, relatch ? 0 : 1, op->key_on);
    if (relatch && op->key_on) op->ssg_high_latch = 0;
}

void gmdj_ym2612_scan_ssg(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                         uint8_t value, unsigned slot, unsigned ahead) {
    if (!ym || port > 1 || (address & 0xf0) != 0x90 || (address & 3) == 3 ||
        slot < 1 || slot > 24 || ahead > 2) return;
    unsigned lane = port * 3u + (address & 3u);
    if (!ym->discrete) {
        if (!ahead) gmdj_ym2612_write(ym, port, address, value);
        return;
    }
    unsigned pos = (address >> 2) & 3;
    struct ym_channel *channel = &ym->channels[lane];
    struct ym_operator *op = &channel->operators[register_slot_to_logical[pos]];
    int scan = operator_scan(ym, lane, pos, slot, ahead);
    if (!ahead) ym->registers[port][address] = value;
    if (scan == 0)
        scan_ssg_shape(op, value, current_operator_key_code(ym, channel, op));
    else if (!ahead && scan > 0)
        op->ssg_late = 0x80 | value;
}

void gmdj_ym2612_write(gmdj_ym2612 *ym, uint8_t port,
                       uint8_t address, uint8_t value) {
    uint8_t part;
    if (ym == NULL) {
        return;
    }
    part = port != 0u ? 1u : 0u;
    /* The rate logic uses the last latched /3 count. After $21.5
     * releases the timer the first pulse still reads zero. Keep that
     * count for the leading F1/M1 reads too, even if $21 is rewritten. */
    if (ym->discrete && !ym->bus_clock && !part && address == 0x21 &&
        (ym->registers[0][0x21] & 0x20u) && !(value & 0x20u))
        ym->eg_restart = 1;
    ym->registers[part][address] = value;
    if (part == 0u) {
        switch (address) {
        case 0x22:
        {
            uint8_t previous_lfo = ym->lfo;
            if (ym->discrete) {
                write_discrete_lfo(ym, value);
                return;
            }
            if ((value & 8u) != 0u && (previous_lfo & 8u) != 0u) {
                uint8_t old_period = lfo_period[previous_lfo & 7u];
                uint8_t new_period = lfo_period[value & 7u];
                uint8_t elapsed = ym->lfo_countdown == 0u ? 0u :
                    (uint8_t)(old_period - ym->lfo_countdown);
                ym->lfo_countdown = elapsed >= new_period ? 1u :
                    (uint8_t)(new_period - elapsed);
            }
            ym->lfo = value;
            if ((value & 8u) == 0u) {
                ym->lfo_phase = 0u;
                ym->lfo_countdown = 0u;
            }
            return;
        }
        case 0x24:
            ym->timer_a_value = (uint16_t)(((uint16_t)value << 2) |
                                            ym->timer_a_low);
            return;
        case 0x25:
            ym->timer_a_low = (uint8_t)(value & 3u);
            ym->timer_a_value = (uint16_t)(((uint16_t)ym->registers[0][0x24] << 2) |
                                            ym->timer_a_low);
            return;
        case 0x26:
            ym->timer_b_value = value;
            return;
        case 0x27:
            write_mode(ym, value);
            return;
        case 0x28:
            write_key(ym, value, 0);
            return;
        case 0x2a:
            ym->dac_data = value;
            return;
        case 0x2b:
            ym->dac_enabled = (uint8_t)((value >> 7) & 1u);
            return;
        default:
            break;
        }
    }
    /* In split mode both banks feed the same AC-AE high latch on the
     * discrete chip. Only bank zero's A8-AA commit a pitch to F3.
     * Keep this latch separate from A4-A6 and preserve legacy bank 0. */
    if (address >= 0xa8u && address <= 0xaeu &&
        (part == 0u || (ym->discrete && address >= 0xacu))) {
        write_special_frequency(ym, address, value);
    } else if (address >= 0x30u && address <= 0x9fu) {
        unsigned overlap = register_overlap(!part && !(address & 3u), (address >> 2) & 3u);
        write_operator_register(ym, part, address, value, overlap);
    } else if (address >= 0xa0u && address <= 0xa6u) {
        write_frequency(ym, part, address, value);
    } else if (address >= 0xb0u && address <= 0xb6u) {
        write_channel_register(ym, part, address, value);
    }
}

void gmdj_ym2612_scan_envelope(gmdj_ym2612 *ym, uint8_t port,
                               uint8_t address, uint8_t value, unsigned slot, unsigned ahead) {
    if (!ym || port > 1 || address < 0x50 || address >= 0x90 || (address & 3) == 3 ||
        slot < 1 || slot > 24 || ahead > 2) return;
    unsigned lane = port * 3u + (address & 3u);
    unsigned pos = (address >> 2) & 3u;
    if (!ym->discrete) {
        if (!ahead) gmdj_ym2612_write(ym, port, address, value);
        return;
    }
    /* Sample the rate exactly once, at the operator's own latch. F1
     * can see an edit two scans ahead; a late M2 can miss this pulse. */
    int scan = operator_scan(ym, lane, pos, slot, ahead);
    if (!ahead) ym->registers[port][address] = value;
    if (scan == 0) write_operator_register(ym, port, address, value, 0);
    else if (!ahead && scan > 0)
        ym->channels[lane].operators[register_slot_to_logical[pos]].rate_late = address;
}

void gmdj_ym2612_write_sl_rr(gmdj_ym2612 *ym, uint8_t port,
                             uint8_t address, uint8_t value, unsigned slot) {
    if (!ym || port > 1 || (address & 0xf0) != 0x80 || (address & 3) == 3 ||
        slot < 1 || slot > 24) return;
    unsigned lane = port * 3u + (address & 3u);
    unsigned pos = (address >> 2) & 3u;
    struct ym_operator *op = &ym->channels[lane].operators[register_slot_to_logical[pos]];
    if (!ym->discrete || (lane == 2 && (ym->mode & 0xc0) == 0x80) ||
        op->envelope_state != GMDJ_YM2612_RELEASE) {
        gmdj_ym2612_write(ym, port, address, value);
        return;
    }
    /* Only replay a pending release pulse that sampled the new rate. */
    int scan = operator_scan(ym, lane, pos, slot, 0);
    ym->registers[port][address] = value;
    write_operator_register(ym, port, address, value, scan < 0 ? (unsigned)-scan : 0);
}

uint8_t gmdj_ym2612_status(const gmdj_ym2612 *ym) {
    return ym != NULL ? ym->status : 0u;
}

int32_t gmdj_ym2612_ladder_sample(const gmdj_ym2612 *ym, size_t lane,
                                   int32_t sample, uint8_t routed) {
    int32_t output = routed ? sample : 0;
    if (sample >= 0) return output + 4 * 32;
    /* At the native write boundary only the first F2 slot is still
     * driven by the DAC. Its other three slots have returned positive. */
    if (lane == 1 && ym->dac_return == 2) return output + (2 + !!routed) * 32;
    return output - (4 - (routed ? (ym->broadcast ? 4 : 1) : 0)) * 32;
}

/* $2C.5 substitutes a +1 for each of the four carrier additions and
 * inhibits clearing on OP1. Retain one count of overflow to distinguish
 * the penultimate latch from the last one at the saturation boundary.
 * At the native sample boundary F2 is still on the previous DAC code;
 * F4 and F6 expose two latches. The other three return in one sample. */
static int32_t return_from_dac(gmdj_ym2612 *ym, size_t lane, int32_t fm) {
    int acc = ym->channels[lane].accumulator;
    if (ym->dac_return == 2) {
        if (lane == 1) return ym->dac_latch;
        if (lane == 3 || lane == 5) --acc;
    } else if (lane != 1 && lane != 3 && lane != 5) return fm;
    return (acc > 255 ? 255 : acc) * 32;
}

void gmdj_ym2612_step(gmdj_ym2612 *ym, int32_t channels[6],
                      int32_t *left, int32_t *right) {
    int32_t left_sum = 0;
    int32_t right_sum = 0;
    size_t channel_index;
    if (ym == NULL || channels == NULL || left == NULL || right == NULL) {
        return;
    }
    if (ym->csm_release) {
        csm_key_off(ym);
        ym->csm_release = 0;
    }
    uint8_t test_dac = ym->registers[0][0x2c];
    uint8_t phases[3] = {ym->lfo_phase, ym->lfo_phase, ym->lfo_phase};
    if (ym->discrete && (ym->lfo & 8u)) lfo_slots(ym, phases);
    int broadcast = (test_dac & 0x20u) != 0u;
    int slots = broadcast ? 4 : 1;
    if (ym->discrete) {
        if (broadcast) ym->dac_return = 0;
        else if (ym->broadcast) ym->dac_return = 2;
        else if (ym->dac_return) --ym->dac_return;
    }
    ym->broadcast = (uint8_t)broadcast;

    for (channel_index = 0; channel_index < YM_CHANNELS; ++channel_index) {
        size_t operator_index;
        for (operator_index = 0u; operator_index < YM_OPERATORS;
             ++operator_index) {
            uint16_t frequency_number;
            uint8_t block;
            operator_frequency(ym, channel_index, operator_index,
                               &frequency_number, &block);
            struct ym_operator *op = &ym->channels[channel_index].operators[operator_index];
            /* F3 M1 normally runs one scan ahead. At CSM entry its
             * existing output is reused. Keep the pre-step envelope
             * too: the incoming attack can replace that release pulse. */
            if (ym->csm_join && channel_index == 2 && operator_index == 0) continue;
            /* Resolve a fresh TL crossing with the automatic release,
             * not as a held manual note before its first output. */
            if (channel_index == 2u && ym->csm_key_off_pending &&
                !op->key_on && op->envelope_state != GMDJ_YM2612_ATTACK) continue;
            if (op->pulse_age && ++op->pulse_age > 2) op->pulse_age = 0;
            if (op->sustain_age && ++op->sustain_age > 3) op->sustain_age = 0;
            if (op->attack_wait) --op->attack_wait;
            if (op->attack_wait == 2 && op->envelope_state == GMDJ_YM2612_SUSTAIN)
                op->sustain_age = 1;
            op->ssg_prior_high = op->ssg_high_latch;
            uint8_t code = frequency_key_code(frequency_number, block);
            update_ssg_envelope(op, code, ym->discrete, ym->bus_clock);
            /* Use the same pending pitch as the phase and EG pulse
             * below, without committing it ahead of the register write. */
            const struct ym_channel *ch = &ym->channels[channel_index];
            if (ch->preview_mask & (1u << operator_index)) {
                uint16_t pitch = ch->preview_pitch[operator_index];
                code = frequency_key_code(pitch & 2047u, pitch >> 11);
            }
            latch_ssg_level(op, code);
            op->envelope_before_step = op->envelope;
            op->ssg_increment = 0;
        }
    }

    for (channel_index = 0; channel_index < YM_CHANNELS; ++channel_index) {
        struct ym_channel *channel = &ym->channels[channel_index];
        int32_t sample;
        if (broadcast || (channel_index == 5u && ym->dac_enabled != 0u)) {
            /* $2C.3 is a separate ninth bit, unaffected by $2A writes.
             * $2C.5 connects the DAC to every slot (even with $2B off).
             * The FM operators keep running behind the forced output. */
            (void)run_channel(ym, channel_index, phases, (uint8_t)((ym->lfo & 8u) != 0u));
            sample = ((int32_t)ym->dac_data - 128) * 64 +
                     ((test_dac & 8u) ? 32 : 0);
            if (broadcast && ym->discrete) {
                ym->dac_latch = (int16_t)sample;
                int acc = channel->accumulator + 4;
                channel->accumulator = (int16_t)(acc > 256 ? 256 : acc);
            }
        } else {
            sample = run_channel(ym, channel_index, phases,
                                 (uint8_t)((ym->lfo & 8u) != 0u));
            if (ym->discrete) {
                int32_t fm = sample;
                if (ym->dac_return) sample = return_from_dac(ym, channel_index, fm);
                if (ym->dac_return != 2) channel->accumulator = (int16_t)(fm / 32);
            }
        }
        sample = clamp_channel_output(sample) * slots;
        channels[channel_index] = sample;
        left_sum += gmdj_ym2612_ladder_sample(ym, channel_index, sample, channel->pan_left);
        right_sum += gmdj_ym2612_ladder_sample(ym, channel_index, sample, channel->pan_right);
    }
    *left = left_sum;
    *right = right_sum;

    /* OPN2 latches the current phase/envelope state for this sample and then
     * advances the global LFO and envelope generator for the next one. */
    if (ym->discrete) {
        ++ym->lfo_divider;
        lfo_compare(ym->lfo, &ym->lfo_divider, &ym->lfo_phase);
    } else if ((ym->lfo & 8u) != 0u) {
        if (ym->lfo_countdown == 0u) {
            ym->lfo_countdown = lfo_period[ym->lfo & 7u];
        }
        if (--ym->lfo_countdown == 0u) {
            ym->lfo_phase = (uint8_t)((ym->lfo_phase + 1u) & 127u);
        }
    }

    if (ym->bus_clock) {
        /* $21.5 clears one bit per clock, low bit first, twice per
         * scan. A mid-scan write can leave only the low bits intact.
         * All three operator leads consume the same latched count,
         * even if the timer is cleared again before they finish. */
        if (!ym->envelope_subcycle) ym->eg_serial = ym->eg_serial % 4095u + 1u;
        ym->eg_serial &= ~(ym->eg_test_slots | (ym->eg_test_slots >> 12));
        if (!ym->envelope_subcycle) ym->eg_latched = ym->eg_serial;
        ym->eg_test_slots = (ym->registers[0][0x21] & 0x20u) ? 0xffffffu : 0;
    } else if (ym->registers[0][0x21] & 0x20u) ym->envelope_counter = 0u;
    ym->envelope_subcycle = (uint8_t)((ym->envelope_subcycle + 1u) % 3u);
    if (ym->discrete || !ym->envelope_subcycle) {
        uint32_t counter = next_eg_counter(ym);
        if (!ym->envelope_subcycle) {
            ym->envelope_counter = counter;
            ym->eg_restart = 0;
        }
        for (channel_index = 0; channel_index < YM_CHANNELS; ++channel_index) {
            struct ym_channel *channel = &ym->channels[channel_index];
            size_t operator_index;
            for (operator_index = 0; operator_index < YM_OPERATORS; ++operator_index) {
                uint16_t frequency_number;
                uint8_t block;
                struct ym_operator *op = &channel->operators[operator_index];
                /* The crossing sample is audible. Terminate on the
                 * following native slot, not the next /3 rate pulse.
                 * A pending repeat first consumes its attack slot. */
                if (op->manual_release == YM_RELEASE_ON_REPEAT) {
                    op->manual_release = YM_MANUAL_RELEASE;
                    continue;
                }
                /* On CSM entry the held M1 does not consume a second
                 * slot, even if its previous release just crossed 511. */
                if (ym->csm_join && channel_index == 2 && operator_index == 0) continue;
                if (ym->discrete && finish_release(op)) continue;
                /* Relative to the F3 carrier, F1 and M1 each see the
                 * new EG count one native sample earlier. Both offsets
                 * apply to F1 M1. CSM aligns all four F3 slots instead.
                 * The counter itself still ticks at /3. */
                int synced = channel_index == 2 && ((ym->mode & 0xc0u) == 0x80u || ym->csm_leave);
                unsigned lead = (channel_index == 0) + (operator_index == 0 && !synced);
                if (ym->discrete && (ym->envelope_subcycle + lead) % 3u) continue;
                /* An automatic attack takes a slot even when AR is
                 * instant. At the falling gate D1/D2 must not advance.
                 * A continuing timer pulse or manual key stays held. */
                if (ym->discrete && channel_index == 2 && ym->csm_key_off_pending &&
                    !op->key_on && ym->timer_a_counter != 1023u) continue;
                if (op->attack_wait && !(op->attack_wait == 1 && op->sustain_age == 2)) continue;
                operator_frequency(ym, channel_index, operator_index,
                                   &frequency_number, &block);
                /* An overlapping SSG restart takes the next envelope
                 * slot. A release step is possible one sample later. */
                if (channel_index == 2u && (ym->csm_repeat_mask & (1u << operator_index)) &&
                    op->envelope_state == GMDJ_YM2612_RELEASE)
                    continue;
                if (ym->discrete && !synced && op->envelope_state != GMDJ_YM2612_OFF) {
                    op->pulse_age = 1;
                    op->pulse_level = op->envelope;
                    op->pulse_counter = (uint16_t)counter;
                    op->pulse_state = op->envelope_state;
                    op->pulse_deferred = op->attack_wait;
                }
                if (op->attack_wait) continue;
                uint8_t key_code = frequency_key_code(frequency_number, block);
                const struct ym_channel *ch = &ym->channels[channel_index];
                if (ch->preview_mask & (1u << operator_index)) {
                    /* The same pitch latch feeds rate scaling for the
                     * pending envelope pulse. Leave the committed pitch
                     * and rate visible to later register writes. */
                    uint8_t preview = frequency_key_code(ch->preview_pitch[operator_index] & 2047u,
                                                         ch->preview_pitch[operator_index] >> 11);
                    set_envelope_state(op, op->envelope_state, preview);
                    envelope_step(op, counter, preview, ym->discrete);
                    set_envelope_state(op, op->envelope_state, key_code);
                } else envelope_step(op, counter, key_code, ym->discrete);
                if (op->pulse_age == 1 && op->pulse_state != GMDJ_YM2612_SUSTAIN &&
                    op->envelope_state == GMDJ_YM2612_SUSTAIN) op->sustain_age = 1;
            }
        }
    }
    /* Timer A samples the rates and levels before late operator
     * writes, after this scan's ordinary envelope pulse. */
    ym->csm_repeat_mask = 0u;
    timer_step(ym);
    memset(ym->csm_level, 0, sizeof(ym->csm_level));
    for (unsigned i = 0; i < YM_CHANNELS; ++i) {
        ym->channels[i].preview_mask = 0;
        for (unsigned j = 0; j < YM_OPERATORS; ++j) {
            struct ym_operator *op = &ym->channels[i].operators[j];
            op->scan_level = 0;
            op->scan_mul = 0;
            op->scan_sens = 0;
            op->scan_test = 0;
            if (op->rate_late) {
                uint8_t reg = op->rate_late;
                write_operator_register(ym, i/3, reg, ym->registers[i/3][reg], 0);
                op->rate_late = 0;
            }
            if (op->ssg_late) {
                uint8_t code = current_operator_key_code(ym, &ym->channels[i], op);
                scan_ssg_shape(op, op->ssg_late, code);
                op->ssg_late = 0;
            }
        }
    }
    ym->csm_join = 0;
    if (ym->csm_m1) {
        write_key(ym, ym->csm_m1, 1);
        ym->csm_m1 = 0;
    }
    if (ym->csm_leave) resume_f3_m1(ym, phases[1]);
    ym->csm_leave = 0;
    ym->csm_stop_early = 0;
    if (ym->csm_load_late) {
        gmdj_ym2612_write(ym, 0, 0x27, ym->csm_load_late);
        ym->csm_load_late = 0;
    }
}

void gmdj_ym2612_set_early_timing(gmdj_ym2612 *ym, int early) {
    if (ym) ym->early_timing = early != 0;
}

void gmdj_ym2612_converter_origin(gmdj_ym2612 *ym, unsigned slot) {
    if (!ym || slot >= 24) return;
    struct ym_converter *c = &ym->converter;
    c->origin = (uint8_t)slot;
    /* The previous window was idle, not disconnected. Preserve its
     * +1 ladder bias from the very first (partial) group onward. */
    memset(c->tail, 0, sizeof(c->tail));
    for (unsigned i = 24 - slot; i < 24; ++i) {
        unsigned lane = converter_order[i / 4];
        ++c->tail[lane][0];
        ++c->tail[lane][1];
    }
}

void gmdj_ym2612_converter_write(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                                 uint8_t value, unsigned slot, unsigned ahead) {
    if (!ym || port > 1 || slot < 1 || slot > 24 || !ahead || ahead > 2) return;
    struct ym_converter *c = &ym->converter;
    slot += (ahead - 1u) * 24u;
    if (slot <= c->origin || slot > c->origin + 24u) return;
    slot -= c->origin;
    if (address >= 0xb4 && address <= 0xb6) {
        address = 3u * port + (address & 3u);
        slot += 1u + (address + 5u - slot % 6u) % 6u;
    } else if (port || address < 0x2a || address > 0x2c) return;
    /* Pan waits for the channel decoder. A subsequent direct write
     * can take effect before it, even across the host scan boundary. */
    if (c->count == sizeof(c->writes) / sizeof(c->writes[0])) return;
    unsigned i = c->count++;
    while (i && c->writes[i-1].slot > slot + 1) {
        c->writes[i] = c->writes[i-1];
        --i;
    }
    c->writes[i] = (struct converter_write){slot + 1, address, value};
}

void gmdj_ym2612_converter_step(gmdj_ym2612 *ym, int32_t stereo[6][2]) {
    if (!ym || !stereo) return;
    struct ym_converter *c = &ym->converter;
    unsigned next = 0;
    for (unsigned group = 0; group < 6; ++group) {
        unsigned lane = converter_order[group];
        int left = c->tail[lane][0], right = c->tail[lane][1];
        c->tail[lane][0] = c->tail[lane][1] = 0;
        uint8_t pan = 0;
        for (unsigned pos = 0; pos < 4; ++pos) {
            unsigned slot = 4*group + pos;
            while (next < c->count && c->writes[next].slot <= slot) {
                struct converter_write w = c->writes[next++];
                if (w.reg == 0x2a) c->data = w.value;
                else if (w.reg == 0x2b) c->enable = w.value >> 7;
                else if (w.reg == 0x2c) c->test = w.value;
                else c->pan[w.reg] = w.value;
            }
            int force = c->test & 0x20;
            if (!pos) {
                pan = c->pan[lane];
                if (!force) c->latch = c->output[lane];
            }
            /* On the early-pulse path the hidden FM latch follows the
             * rotating channel buffer during broadcast. A release partway
             * through the group exposes its sign until the next load. */
            if (force && ym->early_timing) c->latch = c->output[slot % 6];
            int code = force || (lane == 5 && c->enable)
                       ? 2*(c->data - 128) + !!(c->test & 8) : c->latch;
            int sign = code < 0 ? -1 : 1;
            int active = force || pos == (ym->early_timing ? 0u : 3u);
            int l = active && (pan & 128) ? code + (code >= 0) : sign;
            int r = active && (pan & 64) ? code + (code >= 0) : sign;
            if (slot + c->origin < 24) {
                left += l;
                right += r;
            } else {
                c->tail[lane][0] += l;
                c->tail[lane][1] += r;
            }

            /* Accumulation runs in parallel, starting with the prior
             * C2 contribution. Broadcast replaces each add by +1 and
             * inhibits the usual M1 clear. */
            unsigned ch = slot % 6, op = (slot / 6 + 3) % 4;
            const int16_t *parts = ch ? ym->channels[ch].carrier : c->f1;
            int add = op == 3 ? c->c2[ch] : parts[op];
            if (!op || force) c->output[ch] = c->acc[ch];
            int sum = force ? c->acc[ch] + 1 : (op ? c->acc[ch] : 0) + add;
            c->acc[ch] = sum < -256 ? -256 : sum > 255 ? 255 : sum;
            if (op == 3) c->c2[ch] = parts[3];
        }
        stereo[lane][0] = left * 32;
        stereo[lane][1] = right * 32;
    }
    memcpy(c->f1, ym->channels[0].carrier, sizeof(c->f1));
    c->count -= next;
    for (unsigned i = 0; i < c->count; ++i) {
        c->writes[i] = c->writes[i + next];
        c->writes[i].slot -= 24;
    }
}

void gmdj_ym2612_get_state(const gmdj_ym2612 *ym,
                           gmdj_ym2612_state *state) {
    size_t channel_index;
    if (ym == NULL || state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
    for (channel_index = 0; channel_index < YM_CHANNELS; ++channel_index) {
        const struct ym_channel *source_channel = &ym->channels[channel_index];
        gmdj_ym2612_channel_state *target_channel = &state->channels[channel_index];
        size_t operator_index;
        target_channel->frequency_number = source_channel->frequency_number;
        target_channel->block = source_channel->block;
        target_channel->algorithm = source_channel->algorithm;
        target_channel->feedback = source_channel->feedback;
        target_channel->pan_left = source_channel->pan_left;
        target_channel->pan_right = source_channel->pan_right;
        target_channel->ams = source_channel->ams;
        target_channel->fms = source_channel->fms;
        for (operator_index = 0; operator_index < YM_OPERATORS; ++operator_index) {
            const struct ym_operator *source = &source_channel->operators[operator_index];
            gmdj_ym2612_operator_state *target = &target_channel->operators[operator_index];
            target->phase = source->phase;
            target->phase_increment = source->phase_increment;
            target->envelope = source->envelope;
            target->effective_envelope = (ym->registers[0][0x21] & 0x20u) ?
                                         0u : effective_envelope(source, 0);
            target->multiplier = source->multiplier;
            target->detune = source->detune;
            target->total_level = source->total_level;
            target->rate_scale = source->rate_scale;
            target->attack_rate = source->attack_rate;
            target->first_decay_rate = source->first_decay_rate;
            target->second_decay_rate = source->second_decay_rate;
            target->release_rate = source->release_rate;
            target->sustain_level = source->sustain_level;
            target->amplitude_modulation = source->amplitude_modulation;
            unsigned reg = 0x90 + channel_index % 3 + 4 * register_slot_to_logical[operator_index];
            target->ssg_eg = ym->registers[channel_index / 3][reg] & 15u;
            target->ssg_inverted = source->ssg_inverted;
            target->ssg_holding = source->ssg_holding;
            target->key_on = source->key_on;
            target->envelope_state = source->envelope_state;
            target->effective_rate = source->effective_rate;
        }
    }
    state->lfo = ym->lfo;
    state->mode = ym->mode;
    state->dac_enabled = ym->dac_enabled;
    state->dac_data = ym->dac_data;
    state->status = ym->status;
    state->lfo_phase = ym->lfo_phase;
    state->timer_a_value = ym->timer_a_value;
    state->timer_b_value = ym->timer_b_value;
    state->envelope_counter = ym->envelope_counter;
}
