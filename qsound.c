/*
 * qsound.c - QSound Emulation for Sinclair QL (sQLux)
 * Accurate Bus Decoding (Byte & Word writes) & JT49 Noise Engine
 * Tone and noise generators follow jt49 by Jose Tejada: a null
 * period mutes the generator (MUTE_NULL_PERIOD) and the noise output is
 * the inverted LFSR bit.
 */

#include "qsound.h"
#include "QL_sound.h"
#include <string.h>
#include <stdio.h>

typedef struct {
    int enabled;
    double chip_freq;
    double sound_freq;
    int stereo_mode;

    // AY-3-8910 / AY-3-8912 internal registers (14 active registers)
    uint8_t regs[14];
    uint8_t ay_addr;

    // MC6821 PIA I/O ports
    uint8_t port_a;
    uint8_t port_b;

    // Fixed-point sample accumulator
    double tacts_per_sample;
    double tact_accum;

    // Tone generators (Channels A, B, C)
    int cnt_a, cnt_b, cnt_c;
    int bit_a, bit_b, bit_c;

    // JT49-style noise engine (strict 17-bit LFSR)
    int cnt_n;
    uint32_t seed;
    int bit_n;
    int div_n;              // noise divider output (jt49_div)

    // Envelope generator
    int cnt_e;
    int env_step;
    int env_vol;
    int env_holding;

    // Single-pole analog low-pass filter
    double lpf_l;
    double lpf_r;

    double gain;            // of the sum of the channels, from SOUND

} QSoundState;

static QSoundState qs;

// DAC level of each volume, measured on a real AY-3-8910 by Hacker KAY (the
// table of libayemu), scaled to SOUND_PEAK. The steps are not even: from 3-4 dB
// in the low volumes to 1.5 dB in the high ones.
static const int16_t ayemu_dac_table[16] = {
       0,  105,  152,  222,  327,  484,  675, 1103,
    1299, 2088, 2917, 3662, 4621, 5803, 6899, SOUND_PEAK
};

extern char *emulatorOptionString(const char *name);

// The chip is on the bus, with or without sound: its registers can be written
// and read. qsound_init() comes later, and only if there is an audio device
int qsound_fit(void) {
    qs.enabled = 1;
    qsound_reset();
    return 0;
}

void qsound_init(int clock_hz, int sample_rate, int stereo_mode, int peak) {
    memset(&qs, 0, sizeof(qs));
    qs.enabled = 1;
    // Default to Sinclair QL QSound clock (750 kHz)
    qs.chip_freq = (clock_hz > 0) ? (double)clock_hz : 750000.0;
    qs.sound_freq = (sample_rate > 0) ? (double)sample_rate : 44100.0;
    qs.stereo_mode = stereo_mode;
    // The 3 keeps the three channels together within the peak
    qs.gain = (double)peak / (3.0 * SOUND_PEAK);
    qs.tacts_per_sample = qs.chip_freq / (8.0 * qs.sound_freq);
    qsound_reset();
}

void qsound_reset(void) {
    memset(qs.regs, 0, sizeof(qs.regs));
    qs.regs[7] = 0xFF; // Silence by default (all tone and noise disabled)
    qs.ay_addr = 0;
    qs.port_a = 0;
    qs.port_b = 0;
    qs.tact_accum = 0;
    qs.lpf_l = 0.0;
    qs.lpf_r = 0.0;

    qs.cnt_a = qs.cnt_b = qs.cnt_c = 0;
    qs.bit_a = qs.bit_b = qs.bit_c = 0;

    qs.cnt_n = 0;
    qs.seed = 0;            // jt49 starts at 0 and leaves it via poly17_zero
    qs.bit_n = 1;           // ~poly17[0]
    qs.div_n = 0;

    qs.cnt_e = 0;
    qs.env_step = 0;
    qs.env_vol = 0;
    qs.env_holding = 0;
}

// TODO: next three funcions are unused, confirm and delete. (also from qsound.h)
/*
void qsound_set_enabled(int enabled) { qs.enabled = enabled; }
int  qsound_is_enabled(void)         { return qs.enabled; }

int qsound_is_read_active(uint32_t addr) {
    if (!qs.enabled) return 0;
    uint32_t a = addr & 0xFFFF;
    if ((a & 0xF000) == QSOUND_DIRECT_PSG_OFFSET && a != QSOUND_DIRECT_PSG_OFFSET) {
        return 1;
    }
    if ((a & 0xF000) == QSOUND_REG_OFFSET && (a == QSOUND_REG_OFFSET || a == QSOUND_REG_OFFSET+1)) {
        return (qs.port_b & 0x01);
    }
    return 0;
}
*/

static void ayemu_step_envelope(void) {
    if (qs.env_holding) return;

    uint8_t shape  = qs.regs[13] & 0x0F;
    uint8_t attack = (shape & 0x04) ? 1 : 0;
    uint8_t alt    = (shape & 0x02) ? 1 : 0;
    uint8_t hold   = (shape & 0x01) ? 1 : 0;

    if (qs.env_step < 16) {
        qs.env_vol = attack ? qs.env_step : (15 - qs.env_step);
    } else if (qs.env_step < 32) {
        if (!(shape & 0x08)) {
            qs.env_vol = 0;
            qs.env_holding = 1;
        } else {
            if (hold) {
                qs.env_vol = alt ? (attack ? 0 : 15) : (attack ? 15 : 0);
                qs.env_holding = 1;
            } else {
                int step16 = qs.env_step - 16;
                qs.env_vol = alt ? (attack ? (15 - step16) : step16) : (attack ? step16 : (15 - step16));
            }
        }
    } else {
        if ((shape & 0x08) && !hold) {
            qs.env_step = 0;
            qs.env_vol = attack ? 0 : 15;
        } else {
            qs.env_holding = 1;
        }
    }

    if (!qs.env_holding) {
        qs.env_step++;
    }
}

static void ayemu_write_reg(uint8_t reg, uint8_t val) {
    if (reg > 13) return;
    qs.regs[reg] = val;
    if (reg == 13) {
        qs.cnt_e = 0;
        qs.env_step = 0;
        qs.env_holding = 0;
        uint8_t attack = (val & 0x04) ? 1 : 0;
        qs.env_vol = attack ? 0 : 15;
    }
}

// Accurate bus decoding for both byte and word writes
void qsound_write_byte(uint32_t addr, uint8_t val) {
    if (!qs.enabled) return;

    uint32_t a = addr & 0xFFFF;

    // --- DIRECT ACCESS (0xC3000 = Register Index, 0xC3001..0xC3003 = Data) ---
    if ((a & 0xF000) == QSOUND_DIRECT_PSG_OFFSET) {
        if (a == QSOUND_DIRECT_PSG_OFFSET) {
            qs.ay_addr = val & 0x0F;
        } else {
            ayemu_write_reg(qs.ay_addr, val);
        }
        return;
    }

    // --- MC6821 PIA ACCESS (0xC2000/1 = Data, 0xC2002/3 = BDIR/BC1 Control) ---
    if ((a & 0xF000) == QSOUND_REG_OFFSET) {
        if (a == QSOUND_REG_OFFSET || a == QSOUND_REG_OFFSET+1) {
            qs.port_a = val;
        } else {
            qs.port_b = val;
            if ((val & 0x05) == 0x05) {
                // BDIR=1, BC1=1 -> Latch Address
                qs.ay_addr = qs.port_a & 0x0F;
            } else if ((val & 0x05) == 0x04) {
                // BDIR=1, BC1=0 -> Write Data
                ayemu_write_reg(qs.ay_addr, qs.port_a);
            }
        }
        return;
    }
}

uint8_t qsound_read_byte(uint32_t addr)
{
    if (!qs.enabled) return 0xFF;

    // Hardware I/O ports (offsets $2000 and $3000 from the QSound base).
    // The expansion ROM is plain memory and is not handled here.
    uint32_t a = addr & 0xFFFF;
    if ((a & 0xF000) == QSOUND_DIRECT_PSG_OFFSET) {
        if (a != QSOUND_DIRECT_PSG_OFFSET) {
            return (qs.ay_addr < 14) ? qs.regs[qs.ay_addr] : 0xFF;
        }
    } else if ((a & 0xF000) == QSOUND_REG_OFFSET) {
        if (a == QSOUND_REG_OFFSET || a == QSOUND_REG_OFFSET+1) {
            if (qs.port_b & 0x01) {
                return (qs.ay_addr < 14) ? qs.regs[qs.ay_addr] : 0xFF;
            }
            return qs.port_a;
        }
    }
    return 0xFF;
}

// QLIONT AY: the control register selects the AY register, the data register
// reads and writes it. Only the even addresses ($80002A and $800028) decode.
void qliont_ay_write_byte(uint32_t off, uint8_t val) {
    if (!qs.enabled) return;
    if (off == 2) {
        qs.ay_addr = val & 0x0F;
    } else if (off == 0) {
        ayemu_write_reg(qs.ay_addr, val);
    }
}

uint8_t qliont_ay_read_byte(uint32_t off) {
    if (!qs.enabled || off != 0) return 0xFF;
    return (qs.ay_addr < 14) ? qs.regs[qs.ay_addr] : 0xFF;
}

// -----------------------------------------------------------------------------
//                          16-BIT AUDIO RENDERER
// -----------------------------------------------------------------------------
void qsound_render_mix_s16(int16_t *stream, int len) {
    if (!qs.enabled) return;

    for (int i = 0; i < len; i++) {
        qs.tact_accum += qs.tacts_per_sample;
        int tacts = (int)qs.tact_accum;
        qs.tact_accum -= (double)tacts;

        while (tacts > 0) {
            tacts--;

            // 1. Channel A Tone Generator
            int tone_a = ((qs.regs[1] & 0x0F) << 8) | qs.regs[0];
            if (tone_a == 0) {
                qs.bit_a = 0;          // jt49 MUTE_NULL_PERIOD: a null period mutes the channel
            } else if (++qs.cnt_a >= tone_a) {
                qs.cnt_a = 0;
                qs.bit_a = !qs.bit_a;
            }

            // 2. Channel B Tone Generator
            int tone_b = ((qs.regs[3] & 0x0F) << 8) | qs.regs[2];
            if (tone_b == 0) {
                qs.bit_b = 0;          // jt49 MUTE_NULL_PERIOD: a null period mutes the channel
            } else if (++qs.cnt_b >= tone_b) {
                qs.cnt_b = 0;
                qs.bit_b = !qs.bit_b;
            }

            // 3. Channel C Tone Generator
            int tone_c = ((qs.regs[5] & 0x0F) << 8) | qs.regs[4];
            if (tone_c == 0) {
                qs.bit_c = 0;          // jt49 MUTE_NULL_PERIOD: a null period mutes the channel
            } else if (++qs.cnt_c >= tone_c) {
                qs.cnt_c = 0;
                qs.bit_c = !qs.bit_c;
            }

            // 4. Noise: as jt49_noise + jt49_div (MUTE_NULL_PERIOD).
            //    The divider toggles every NP steps and the LFSR shifts on
            //    every rising edge (every 2*NP steps). With NP = 0 the
            //    divider stays low and the noise does not advance.
            int noise_period = qs.regs[6] & 0x1F;
            if (noise_period == 0) {
                qs.div_n = 0;
            } else if (++qs.cnt_n >= noise_period) {
                qs.cnt_n = 0;
                qs.div_n = !qs.div_n;
                if (qs.div_n) {         // rising edge: shift the LFSR
                    uint32_t in = (qs.seed ^ (qs.seed >> 3) ^ (qs.seed == 0)) & 1;
                    qs.seed = (qs.seed >> 1) | (in << 16);
                }
            }
            qs.bit_n = !(qs.seed & 1);  // noise <= ~poly17[0]

            // 5. Envelope Generator
            int env_period = ((qs.regs[12] << 8) | qs.regs[11]) * 2;
            if (env_period == 0) env_period = 2;
            if (++qs.cnt_e >= env_period) {
                qs.cnt_e = 0;
                ayemu_step_envelope();
            }
        }

        uint8_t r7 = qs.regs[7];
        int out_a = 0, out_b = 0, out_c = 0;
        
        // Channel A Output
        if ((qs.bit_a || (r7 & 0x01)) && (qs.bit_n || (r7 & 0x08))) {
            int v = (qs.regs[8] & 0x10) ? qs.env_vol : (qs.regs[8] & 0x0F);
            out_a = ayemu_dac_table[v];
        }

        // Channel B Output
        if ((qs.bit_b || (r7 & 0x02)) && (qs.bit_n || (r7 & 0x10))) {
            int v = (qs.regs[9] & 0x10) ? qs.env_vol : (qs.regs[9] & 0x0F);
            out_b = ayemu_dac_table[v];
        }

        // Channel C Output
        if ((qs.bit_c || (r7 & 0x04)) && (qs.bit_n || (r7 & 0x20))) {
            int v = (qs.regs[10] & 0x10) ? qs.env_vol : (qs.regs[10] & 0x0F);
            out_c = ayemu_dac_table[v];
        }

        // -------------------------------------------------------------
        // Stereo panning according to configured mode (ABC, ACB or Mono)
        // -------------------------------------------------------------
        double raw_l = 0.0;
        double raw_r = 0.0;

        switch (qs.stereo_mode) {
        case QSOUND_MODE_STEREO_ABC:
            // Channel A = Left, Channel B = Center (50/50), Channel C = Right
            raw_l = (out_a * 2 + out_b) * qs.gain;
            raw_r = (out_c * 2 + out_b) * qs.gain;
            break;

        case QSOUND_MODE_STEREO_ACB:
            // Channel A = Left, Channel C = Center (50/50), Channel B = Right
            raw_l = (out_a * 2 + out_c) * qs.gain;
            raw_r = (out_b * 2 + out_c) * qs.gain;
            break;

        case QSOUND_MODE_MONO:
        default:
            // Mono mixdown: sum all channels equally
            raw_l = raw_r = (out_a + out_b + out_c) * qs.gain;
            break;
        }

        // Apply smooth single-pole low-pass filter to both channels (alpha = 0.90)
        qs.lpf_l += 0.90 * (raw_l - qs.lpf_l);
        qs.lpf_r += 0.90 * (raw_r - qs.lpf_r);

        // Mix Left channel (interleaved index i * 2)
        int32_t mix_l = (int32_t)stream[i * 2] + (int32_t)qs.lpf_l;
        if (mix_l > 32767)  mix_l = 32767;
        if (mix_l < -32768) mix_l = -32768;
        stream[i * 2] = (int16_t)mix_l;

        // Mix Right channel (interleaved index i * 2 + 1)
        int32_t mix_r = (int32_t)stream[i * 2 + 1] + (int32_t)qs.lpf_r;
        if (mix_r > 32767)  mix_r = 32767;
        if (mix_r < -32768) mix_r = -32768;
        stream[i * 2 + 1] = (int16_t)mix_r;
    }
}
