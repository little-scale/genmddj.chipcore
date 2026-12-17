#ifndef GMDJ_YM2612_H
#define GMDJ_YM2612_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One gmdj_ym2612_step() produces one native OPN2 sample (chip clock / 144). */
typedef struct gmdj_ym2612 gmdj_ym2612;

enum gmdj_ym2612_envelope_state {
    GMDJ_YM2612_ATTACK = 0,
    GMDJ_YM2612_DECAY = 1,
    GMDJ_YM2612_SUSTAIN = 2,
    GMDJ_YM2612_RELEASE = 3,
    GMDJ_YM2612_OFF = 4
};

typedef struct {
    uint32_t phase;
    uint32_t phase_increment;
    uint16_t envelope;
    uint16_t effective_envelope;
    uint8_t multiplier;
    uint8_t detune;
    uint8_t total_level;
    uint8_t rate_scale;
    uint8_t attack_rate;
    uint8_t first_decay_rate;
    uint8_t second_decay_rate;
    uint8_t release_rate;
    uint8_t sustain_level;
    uint8_t amplitude_modulation;
    uint8_t ssg_eg;
    uint8_t ssg_inverted;
    uint8_t ssg_holding;
    uint8_t key_on;
    uint8_t envelope_state;
    uint8_t effective_rate;
} gmdj_ym2612_operator_state;

typedef struct {
    uint16_t frequency_number;
    uint8_t block;
    uint8_t algorithm;
    uint8_t feedback;
    uint8_t pan_left;
    uint8_t pan_right;
    uint8_t ams;
    uint8_t fms;
    gmdj_ym2612_operator_state operators[4];
} gmdj_ym2612_channel_state;

typedef struct {
    gmdj_ym2612_channel_state channels[6];
    uint8_t lfo;
    uint8_t mode;
    uint8_t dac_enabled;
    uint8_t dac_data;
    uint8_t status;
    uint8_t lfo_phase;
    uint16_t timer_a_value;
    uint8_t timer_b_value;
    uint32_t envelope_counter;
} gmdj_ym2612_state;

size_t gmdj_ym2612_size(void);
gmdj_ym2612 *gmdj_ym2612_init(void *memory, size_t size);
void gmdj_ym2612_reset(gmdj_ym2612 *ym);
/* Reset with discrete-chip envelope timing. init() and reset() retain
 * the original GX-compatible timing used by the v0.20 player. */
void gmdj_ym2612_reset_discrete(gmdj_ym2612 *ym);
/* For the player's timestamped bus: step zero renders the operator
 * scan before the first full bus scan. Direct chip users retain the
 * discrete reset above, which counts the initial converter clock. */
void gmdj_ym2612_reset_discrete_bus(gmdj_ym2612 *ym);
/* Advance silent startup once, immediately after either discrete reset and
 * optional unkeyed FM patch writes. Not for seeking an active chip. */
void gmdj_ym2612_preroll_discrete(gmdj_ym2612 *ym, uint32_t samples);
void gmdj_ym2612_write(gmdj_ym2612 *ym, uint8_t port,
                       uint8_t address, uint8_t value);
/* Buffered discrete $27: present at ahead=2, 1 and 0. Commit at 0;
 * the Timer A load is sampled separately from the operator TL gates. */
void gmdj_ym2612_scan_mode(gmdj_ym2612 *ym, uint8_t value, unsigned slot, unsigned ahead);
/* Buffered discrete $21: present at ahead=2, 1 and 0. At 0 record
 * the serial counter edge immediately before the normal register write. */
void gmdj_ym2612_preview_test(gmdj_ym2612 *ym, uint8_t value, unsigned slot, unsigned ahead);
/* Discrete mode: for the next step only, expose an upcoming A0-A2 or A8-AA
 * low byte to slots already computing pitch. Supply the data slot
 * (1..24) and distance to its scan (1 or 2). Still deliver the write
 * normally at its bus time. The A4 or AC high latch must be stable.
 * For A8-AA also call with ahead=0 immediately before the bus write:
 * a late split pitch can miss this scan's CSM read. */
void gmdj_ym2612_preview_pitch(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                               uint8_t value, unsigned slot, unsigned ahead);
/* Discrete $B0-$B2: account for a routing change during accumulation.
 * Same delivery convention as the TL preview below. */
void gmdj_ym2612_preview_route(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                               uint8_t value, unsigned slot, unsigned ahead);
/* Discrete $B4-$B6: align AMS/FMS reads without advancing pan.
 * Same delivery convention as the TL preview below. */
void gmdj_ym2612_preview_sensitivity(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                                     uint8_t value, unsigned slot, unsigned ahead);
/* Discrete $30-$3E: align detune and multiplier for a single phase
 * increment. Same delivery convention as the TL preview below. */
void gmdj_ym2612_preview_mul(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                             uint8_t value, unsigned slot, unsigned ahead);
/* Discrete $40-$4E: align the operator's attenuation for the next
 * step. Supply the same slot as for pitch. Use ahead=1,2 for future
 * scans and ahead=0 immediately BEFORE committing this scan's write. */
void gmdj_ym2612_preview_tl(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                            uint8_t value, unsigned slot, unsigned ahead);
/* Buffered discrete $50-$8E: present at ahead=2, 1 and 0 like SSG-EG.
 * The operator samples its rate once; the register commits at ahead=0. */
void gmdj_ym2612_scan_envelope(gmdj_ym2612 *ym, uint8_t port,
                               uint8_t address, uint8_t value, unsigned slot, unsigned ahead);
/* Unbuffered $80-$8E: commit once at the data slot (1..24). */
void gmdj_ym2612_write_sl_rr(gmdj_ym2612 *ym, uint8_t port,
                             uint8_t address, uint8_t value, unsigned slot);
/* Buffered discrete SSG-EG writes: present at ahead=2, 1 and 0.
 * Unlike TL preview this commits the register itself at ahead=0. */
void gmdj_ym2612_scan_ssg(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                         uint8_t value, unsigned slot, unsigned ahead);
uint8_t gmdj_ym2612_status(const gmdj_ym2612 *ym);
void gmdj_ym2612_step(gmdj_ym2612 *ym, int32_t channels[6],
                      int32_t *left, int32_t *right);
/* Optional v0.29 bus output. Set the converter's slot-zero position
 * in the host scan (0..23) once after reset. Present $2A-$2C and pan
 * at ahead=1 and 2, then read one L/R pair per lane after each step. */
void gmdj_ym2612_converter_origin(gmdj_ym2612 *ym, unsigned slot);
/* After bus reset: select first-clock output, broadcast latch, earlier
 * $21 sign and CSM/SSG direction reads (experimental low-level model).
 * The default is GX fourth-clock output. */
void gmdj_ym2612_set_early_timing(gmdj_ym2612 *ym, int early);
void gmdj_ym2612_converter_write(gmdj_ym2612 *ym, uint8_t port, uint8_t address,
                                 uint8_t value, unsigned slot, unsigned ahead);
void gmdj_ym2612_converter_step(gmdj_ym2612 *ym, int32_t stereo[6][2]);
/* Model one panned side of a clean channel from the most recent step.
 * Includes the discrete converter's idle slots during DAC hand-back. */
int32_t gmdj_ym2612_ladder_sample(const gmdj_ym2612 *ym, size_t lane,
                                   int32_t sample, uint8_t routed);
void gmdj_ym2612_get_state(const gmdj_ym2612 *ym,
                           gmdj_ym2612_state *state);

#ifdef __cplusplus
}
#endif

#endif
