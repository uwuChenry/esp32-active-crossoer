// Crossover DSP: mono downmix -> headroom -> 3 PEQ -> LR4 split -> per-output
// delay / gain / polarity -> volume. Float32, transposed direct form II biquads.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define XOVER_HZ          1900.0f
#define XOVER_MIN_HZ      1500.0f   // ~2x tweeter fs (700 Hz). The HP is never set below this.
#define DSP_HEADROOM_DB   (-6.0f)
#define DSP_NUM_PEQ       3
#define DSP_DELAY_MAX     255       // samples (5.3 ms at 48 kHz)

// Default master volume. Headroom (-6) + volume (-12) = -18 dB total.
#define DSP_DEFAULT_VOLUME_DB  (-12.0f)

// Gain limits. PEQ boost is capped at the headroom (+6) and the per-output trim
// is cut-only, so at full volume a full-scale input with one boosted band
// still can't clip. (Overlapping boosted bands can add past +6.)
#define PEQ_GAIN_MIN_DB   (-15.0f)
#define PEQ_GAIN_MAX_DB   (-DSP_HEADROOM_DB)
#define OUT_GAIN_MIN_DB   (-20.0f)
#define OUT_GAIN_MAX_DB   (0.0f)

// Bump when dsp_params_t changes, so old presets in NVS are ignored, not misread.
#define DSP_PARAMS_VERSION 2

enum { OUT_W = 0, OUT_T = 1 };      // woofer = DAC left, tweeter = DAC right

typedef enum {
    PEQ_PEAK,                       // bell around hz, width set by q
    PEQ_LOWSHELF,                   // boost/cut everything below hz
    PEQ_HIGHSHELF,                  // boost/cut everything above hz
    PEQ_TYPE_COUNT
} peq_type_t;

typedef struct {
    bool       on;                  // off = band skipped entirely
    peq_type_t type;
    float      hz;
    float      q;                   // peak: bandwidth. shelf: slope (0.707 = no overshoot)
    float      gain_db;             // -15..+6 dB (PEQ_GAIN_MIN_DB..PEQ_GAIN_MAX_DB)
} peq_band_t;

typedef struct {
    float gain_db;                  // trim, OUT_GAIN_MIN_DB..0 (cut only)
    int   delay;                    // samples, 0..DSP_DELAY_MAX
    bool  invert;                   // polarity flip
} out_cfg_t;

typedef struct {
    float      xover_hz;            // clamped to >= XOVER_MIN_HZ
    peq_band_t peq[DSP_NUM_PEQ];
    bool       eq_bypass;           // bypasses the PEQ only, never the crossover
    out_cfg_t  out[2];
    float      volume_db;
} dsp_params_t;

void dsp_default_params(dsp_params_t *p);

// Call once before the audio task starts.
void dsp_init(float sample_rate, const dsp_params_t *p);

// Not from the audio task. Computes coefficients into the spare set and swaps
// it in atomically; the audio task picks it up at its next block. Thread-safe.
void dsp_set_params(const dsp_params_t *p);
void dsp_get_params(dsp_params_t *p);

// Effective (clamped) crossover frequency currently in use.
float dsp_xover_hz(void);

// Audio task only. in_lr: interleaved stereo input. out_wt: interleaved
// woofer, tweeter. Values are floats in [-1, 1].
void dsp_process(const float *in_lr, float *out_wt, int frames);
