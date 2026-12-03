// biquads from the RBJ cookbook, computed in double off the audio task.
// LR4 = 2x butterworth (Q 0.707) per side, LP+HP sum flat.

#include "dsp.h"

#include <math.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "dsp";

#define RING_LEN 256                 // pow2 > DSP_DELAY_MAX
#define RING_MASK (RING_LEN - 1)

typedef struct { float b0, b1, b2, a1, a2; } bq_t;
typedef struct { float z1, z2; } bq_state_t;

typedef struct {
    float pre;                       // 0.5 mono * headroom
    bq_t  peq[DSP_NUM_PEQ];
    bool  peq_on[DSP_NUM_PEQ];
    bool  eq_bypass;
    bq_t  lp, hp;                    // each run twice
    float gain[2];                   // incl polarity + volume
    int   delay[2];
    float xover_hz;                  // clamped
} coeffs_t;

// double buffered. audio task acks the set it's using in s_in_use
static coeffs_t s_set[2];
static const coeffs_t *volatile s_active;
static const coeffs_t *volatile s_in_use;

static float s_fs;
static dsp_params_t s_params;
static SemaphoreHandle_t s_lock;     // writers only

// audio task state
static bq_state_t s_peq_st[DSP_NUM_PEQ];
static bq_state_t s_lp_st[2], s_hp_st[2];
static float s_ring[2][RING_LEN];
static uint32_t s_widx;

static double db_to_lin(double db) { return pow(10.0, db / 20.0); }

static double clampd(double x, double lo, double hi) { return x < lo ? lo : (x > hi ? hi : x); }

static bq_t bq_norm(double b0, double b1, double b2, double a0, double a1, double a2)
{
    bq_t c = {
        .b0 = (float)(b0 / a0), .b1 = (float)(b1 / a0), .b2 = (float)(b2 / a0),
        .a1 = (float)(a1 / a0), .a2 = (float)(a2 / a0),
    };
    return c;
}

static bq_t design_lowpass(double fs, double f, double q)
{
    double w0 = 2.0 * M_PI * f / fs, cw = cos(w0), al = sin(w0) / (2.0 * q);
    return bq_norm((1 - cw) / 2, 1 - cw, (1 - cw) / 2, 1 + al, -2 * cw, 1 - al);
}

static bq_t design_highpass(double fs, double f, double q)
{
    double w0 = 2.0 * M_PI * f / fs, cw = cos(w0), al = sin(w0) / (2.0 * q);
    return bq_norm((1 + cw) / 2, -(1 + cw), (1 + cw) / 2, 1 + al, -2 * cw, 1 - al);
}

static bq_t design_peaking(double fs, double f, double q, double gain_db)
{
    double A = pow(10.0, gain_db / 40.0);
    double w0 = 2.0 * M_PI * f / fs, cw = cos(w0), al = sin(w0) / (2.0 * q);
    return bq_norm(1 + al * A, -2 * cw, 1 - al * A, 1 + al / A, -2 * cw, 1 - al / A);
}

static bq_t design_lowshelf(double fs, double f, double q, double gain_db)
{
    double A = pow(10.0, gain_db / 40.0);
    double w0 = 2.0 * M_PI * f / fs, cw = cos(w0), al = sin(w0) / (2.0 * q);
    double k = 2.0 * sqrt(A) * al;
    return bq_norm(A * ((A + 1) - (A - 1) * cw + k),
                   2 * A * ((A - 1) - (A + 1) * cw),
                   A * ((A + 1) - (A - 1) * cw - k),
                   (A + 1) + (A - 1) * cw + k,
                   -2 * ((A - 1) + (A + 1) * cw),
                   (A + 1) + (A - 1) * cw - k);
}

static bq_t design_highshelf(double fs, double f, double q, double gain_db)
{
    double A = pow(10.0, gain_db / 40.0);
    double w0 = 2.0 * M_PI * f / fs, cw = cos(w0), al = sin(w0) / (2.0 * q);
    double k = 2.0 * sqrt(A) * al;
    return bq_norm(A * ((A + 1) + (A - 1) * cw + k),
                   -2 * A * ((A - 1) + (A + 1) * cw),
                   A * ((A + 1) + (A - 1) * cw - k),
                   (A + 1) - (A - 1) * cw + k,
                   2 * ((A - 1) - (A + 1) * cw),
                   (A + 1) - (A - 1) * cw - k);
}

// clamp the stored params too so old presets show the real value
static void limit_gains(dsp_params_t *p)
{
    for (int k = 0; k < DSP_NUM_PEQ; k++)
        p->peq[k].gain_db = (float)clampd(p->peq[k].gain_db, PEQ_GAIN_MIN_DB, PEQ_GAIN_MAX_DB);
    for (int o = 0; o < 2; o++)
        p->out[o].gain_db = (float)clampd(p->out[o].gain_db, OUT_GAIN_MIN_DB, OUT_GAIN_MAX_DB);
}

static void compute(coeffs_t *c, const dsp_params_t *p)
{
    const double nyq_safe = 0.45 * s_fs;

    // tweeter protection
    double fc = clampd(p->xover_hz, XOVER_MIN_HZ, nyq_safe);
    c->xover_hz = (float)fc;
    c->lp = design_lowpass(s_fs, fc, M_SQRT1_2);
    c->hp = design_highpass(s_fs, fc, M_SQRT1_2);

    for (int k = 0; k < DSP_NUM_PEQ; k++) {
        const peq_band_t *b = &p->peq[k];
        double f = clampd(b->hz, 20.0, nyq_safe);
        double q = clampd(b->q, 0.1, 10.0);
        double g = b->gain_db;
        switch (b->type) {
        case PEQ_LOWSHELF:  c->peq[k] = design_lowshelf(s_fs, f, q, g);  break;
        case PEQ_HIGHSHELF: c->peq[k] = design_highshelf(s_fs, f, q, g); break;
        default:            c->peq[k] = design_peaking(s_fs, f, q, g);   break;
        }
        c->peq_on[k] = b->on;
    }
    c->eq_bypass = p->eq_bypass;

    c->pre = (float)(0.5 * db_to_lin(DSP_HEADROOM_DB));
    double vol = db_to_lin(clampd(p->volume_db, -90.0, 0.0));
    for (int o = 0; o < 2; o++) {
        double g = db_to_lin(p->out[o].gain_db) * vol;
        c->gain[o]  = (float)(p->out[o].invert ? -g : g);
        c->delay[o] = (int)clampd(p->out[o].delay, 0, DSP_DELAY_MAX);
    }
}

void dsp_default_params(dsp_params_t *p)
{
    memset(p, 0, sizeof(*p));
    p->xover_hz = XOVER_HZ;
    p->peq[0] = (peq_band_t){ .on = false, .type = PEQ_LOWSHELF,  .hz = 100.0f,  .q = 0.707f, .gain_db = 0.0f };
    p->peq[1] = (peq_band_t){ .on = false, .type = PEQ_PEAK,      .hz = 1000.0f, .q = 1.0f,   .gain_db = 0.0f };
    p->peq[2] = (peq_band_t){ .on = false, .type = PEQ_HIGHSHELF, .hz = 8000.0f, .q = 0.707f, .gain_db = 0.0f };
    p->eq_bypass = false;
    p->out[OUT_W] = (out_cfg_t){ .gain_db = 0.0f, .delay = 0, .invert = false };
    p->out[OUT_T] = (out_cfg_t){ .gain_db = 0.0f, .delay = 0, .invert = false };
    p->volume_db = DSP_DEFAULT_VOLUME_DB;
}

void dsp_init(float sample_rate, const dsp_params_t *p)
{
    s_lock = xSemaphoreCreateMutex();
    s_fs = sample_rate;
    s_params = *p;
    limit_gains(&s_params);
    compute(&s_set[0], &s_params);
    s_active = s_in_use = &s_set[0];
    memset(s_peq_st, 0, sizeof(s_peq_st));
    memset(s_lp_st, 0, sizeof(s_lp_st));
    memset(s_hp_st, 0, sizeof(s_hp_st));
    memset(s_ring, 0, sizeof(s_ring));
    ESP_LOGI(TAG, "fs=%.0f Hz, LR4 at %.1f Hz (min %.0f)", sample_rate, s_set[0].xover_hz,
             XOVER_MIN_HZ);
}

void dsp_set_params(const dsp_params_t *in)
{
    dsp_params_t lim = *in;
    limit_gains(&lim);
    const dsp_params_t *p = &lim;

    xSemaphoreTake(s_lock, portMAX_DELAY);

    // wait for the audio task to pick up the newest set so the spare is free
    for (int i = 0; i < 20 && s_in_use != s_active; i++) vTaskDelay(1);

    coeffs_t *spare = (s_active == &s_set[0]) ? &s_set[1] : &s_set[0];
    compute(spare, p);
    s_params = *p;
    __sync_synchronize();            // coeffs before pointer
    s_active = spare;

    xSemaphoreGive(s_lock);
}

void dsp_get_params(dsp_params_t *p)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *p = s_params;
    xSemaphoreGive(s_lock);
}

float dsp_xover_hz(void) { return s_active->xover_hz; }

// TDF-II
static inline float bq_run(const bq_t *c, bq_state_t *s, float x)
{
    float y = c->b0 * x + s->z1;
    s->z1 = c->b1 * x - c->a1 * y + s->z2;
    s->z2 = c->b2 * x - c->a2 * y;
    return y;
}

void dsp_process(const float *in_lr, float *out_wt, int frames)
{
    const coeffs_t *c = s_active;
    s_in_use = c;

    // clear state of off bands so they start clean
    bool run[DSP_NUM_PEQ];
    for (int k = 0; k < DSP_NUM_PEQ; k++) {
        run[k] = c->peq_on[k] && !c->eq_bypass;
        if (!run[k]) s_peq_st[k].z1 = s_peq_st[k].z2 = 0.0f;
    }

    for (int i = 0; i < frames; i++) {
        float m = (in_lr[2 * i] + in_lr[2 * i + 1]) * c->pre;

        for (int k = 0; k < DSP_NUM_PEQ; k++) {
            if (run[k]) m = bq_run(&c->peq[k], &s_peq_st[k], m);
        }

        float w = bq_run(&c->lp, &s_lp_st[1], bq_run(&c->lp, &s_lp_st[0], m));
        float t = bq_run(&c->hp, &s_hp_st[1], bq_run(&c->hp, &s_hp_st[0], m));

        s_ring[OUT_W][s_widx] = w;
        s_ring[OUT_T][s_widx] = t;
        out_wt[2 * i]     = s_ring[OUT_W][(s_widx - c->delay[OUT_W]) & RING_MASK] * c->gain[OUT_W];
        out_wt[2 * i + 1] = s_ring[OUT_T][(s_widx - c->delay[OUT_T]) & RING_MASK] * c->gain[OUT_T];
        s_widx = (s_widx + 1) & RING_MASK;
    }
}
