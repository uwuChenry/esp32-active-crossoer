// mono -> headroom -> 3 peq -> LR4 -> delay/gain/polarity -> volume
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define XOVER_HZ          1900.0f
#define XOVER_MIN_HZ      1500.0f   // ~2x tweeter fs
#define DSP_HEADROOM_DB   (-6.0f)
#define DSP_NUM_PEQ       3
#define DSP_DELAY_MAX     255       // samples

#define DSP_DEFAULT_VOLUME_DB  (-12.0f)

// boost capped at the headroom, trims cut only -> no clipping
#define PEQ_GAIN_MIN_DB   (-15.0f)
#define PEQ_GAIN_MAX_DB   (-DSP_HEADROOM_DB)
#define OUT_GAIN_MIN_DB   (-20.0f)
#define OUT_GAIN_MAX_DB   (0.0f)

// bump when dsp_params_t changes
#define DSP_PARAMS_VERSION 2

enum { OUT_W = 0, OUT_T = 1 };

typedef enum {
    PEQ_PEAK,
    PEQ_LOWSHELF,
    PEQ_HIGHSHELF,
    PEQ_TYPE_COUNT
} peq_type_t;

typedef struct {
    bool       on;
    peq_type_t type;
    float      hz;
    float      q;
    float      gain_db;
} peq_band_t;

typedef struct {
    float gain_db;                  // cut only
    int   delay;                    // samples
    bool  invert;
} out_cfg_t;

typedef struct {
    float      xover_hz;
    peq_band_t peq[DSP_NUM_PEQ];
    bool       eq_bypass;           // peq only, never the crossover
    out_cfg_t  out[2];
    float      volume_db;
} dsp_params_t;

void dsp_default_params(dsp_params_t *p);

void dsp_init(float sample_rate, const dsp_params_t *p);

// not from the audio task
void dsp_set_params(const dsp_params_t *p);
void dsp_get_params(dsp_params_t *p);

float dsp_xover_hz(void);

// audio task only. out_wt = interleaved woofer, tweeter
void dsp_process(const float *in_lr, float *out_wt, int frames);
