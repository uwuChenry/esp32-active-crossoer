// Audio task: stream buffer -> DSP (crossover) -> mute/mode -> I2S -> PCM5102A.
//
// The audio task owns core 1. Each loop takes one 48-frame block from the
// source, runs the DSP, then calls i2s_channel_write(), which blocks until DMA
// has room, so the I2S clock paces the loop. No logging, malloc, LCD or flash
// access here. The task is subscribed to the task watchdog and feeds it every
// block: if it ever hangs, the chip resets (and the DAC goes quiet as soon as
// BCK stops).

#include "audio.h"

#include <string.h>
#include "freertos/task.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_cpu.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "sdkconfig.h"
#include "dsp.h"
#include "pins.h"
#include "source.h"

static const char *TAG = "audio";

#define DMA_DESC_NUM    4
#define BLOCK_BYTES_IN  (AUDIO_BLOCK_FRAMES * SRC_FRAME_BYTES)   // stereo int32 in

static i2s_chan_handle_t s_tx;
static StreamBufferHandle_t s_src;
static size_t s_prime_bytes;        // buffer this much before (re)starting playback
static float s_mute_step;           // mute gain change per sample

static volatile uint32_t s_blocks;
static volatile uint32_t s_underruns;
static volatile uint32_t s_short_writes;
static volatile uint32_t s_max_cycles;
static volatile out_mode_t s_mode = OUT_DEFAULT_MODE;
static volatile uint32_t s_mute = MUTE_BOOT;
static volatile uint32_t s_silent_blocks;   // consecutive fully-silent blocks
static volatile bool s_primed;
static volatile bool s_hang;                // watchdog demo
static volatile float s_in_gain = 1.0f;     // computer's volume slider, linear

static void i2s_init(uint32_t sample_rate)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = DMA_DESC_NUM;        // 4 blocks of buffering
    chan_cfg.dma_frame_num = AUDIO_BLOCK_FRAMES; // one DMA buffer = one block
    chan_cfg.auto_clear = true;                  // send silence if we ever underrun
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_tx, NULL));

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
        // Philips I2S, 32-bit data in 32-bit slots, stereo -> BCK = 64 x fs
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = PIN_I2S_BCK,
            .ws   = PIN_I2S_WS,
            .dout = PIN_I2S_DOUT,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
}

static inline int32_t float_to_i32(float x)
{
    // Clip to [-1, 1) and scale to a full-range int32 (MSB-aligned for the DAC).
    if (x >  0.999999f) x =  0.999999f;
    if (x < -1.0f)      x = -1.0f;
    return (int32_t)(x * 2147483647.0f);
}

static void audio_task(void *arg)
{
    static int32_t in32[AUDIO_BLOCK_FRAMES * 2];
    static float   in_f[AUDIO_BLOCK_FRAMES * 2];
    static float   out_f[AUDIO_BLOCK_FRAMES * 2];
    static int32_t out32[AUDIO_BLOCK_FRAMES * 2];

    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));     // watchdog now watches this task

    bool primed = false;
    float g_w = 0.0f, g_t = 0.0f;   // output-mode gains (0 or 1), ramped per block
    float g_m = 0.0f;               // mute gain, ramped over AUDIO_MUTE_RAMP_MS
    float g_in = 1.0f;              // input (host volume) gain, ramped per block

    for (;;) {
        esp_task_wdt_reset();                     // "still alive"
        if (s_hang) {
            for (;;) { }                          // watchdog demo: hang without feeding
        }

        gpio_set_level(PIN_SCOPE, 1);
        uint32_t t0 = esp_cpu_get_cycle_count();

        // 1. Input. Only take whole blocks, so L/R alignment can never slip.
        size_t avail = xStreamBufferBytesAvailable(s_src);
        if (!primed && avail >= s_prime_bytes) primed = true;
        if (primed && avail >= BLOCK_BYTES_IN) {
            xStreamBufferReceive(s_src, in32, BLOCK_BYTES_IN, 0);
        } else {
            if (primed) { primed = false; s_underruns++; }
            memset(in32, 0, sizeof(in32));
        }
        s_primed = primed;

        // int32 -> float, with the computer's volume applied here in float
        // (ramped across the block) so turning it down loses no resolution.
        const float tgt_in  = s_in_gain;
        const float step_in = (tgt_in - g_in) / AUDIO_BLOCK_FRAMES;
        for (int i = 0; i < AUDIO_BLOCK_FRAMES; i++) {
            g_in += step_in;
            const float k = g_in * (1.0f / 2147483648.0f);
            in_f[2 * i]     = (float)in32[2 * i] * k;
            in_f[2 * i + 1] = (float)in32[2 * i + 1] * k;
        }
        g_in = tgt_in;

        // 2. DSP: mono, headroom, PEQ, LR4 split, delay/gain/polarity, volume.
        dsp_process(in_f, out_f, AUDIO_BLOCK_FRAMES);

        // 3. Output mode (button) and mute, both ramped so nothing clicks.
        const out_mode_t mode = s_mode;
        const float tgt_w  = (mode == OUT_TWEETER_ONLY) ? 0.0f : 1.0f;
        const float tgt_t  = (mode == OUT_WOOFER_ONLY)  ? 0.0f : 1.0f;
        const float step_w = (tgt_w - g_w) / AUDIO_BLOCK_FRAMES;
        const float step_t = (tgt_t - g_t) / AUDIO_BLOCK_FRAMES;
        const bool  muted  = s_mute != 0;
        for (int i = 0; i < AUDIO_BLOCK_FRAMES; i++) {
            g_w += step_w;
            g_t += step_t;
            if (muted) { g_m -= s_mute_step; if (g_m < 0.0f) g_m = 0.0f; }
            else       { g_m += s_mute_step; if (g_m > 1.0f) g_m = 1.0f; }
            out32[2 * i]     = float_to_i32(out_f[2 * i]     * g_w * g_m);   // L = woofer
            out32[2 * i + 1] = float_to_i32(out_f[2 * i + 1] * g_t * g_m);   // R = tweeter
        }
        g_w = tgt_w;
        g_t = tgt_t;
        s_silent_blocks = (muted && g_m == 0.0f) ? s_silent_blocks + 1 : 0;

        uint32_t dt = esp_cpu_get_cycle_count() - t0;
        if (dt > s_max_cycles) s_max_cycles = dt;
        gpio_set_level(PIN_SCOPE, 0);

        // 4. Output. Blocks until DMA has room: this paces the loop.
        size_t written = 0;
        i2s_channel_write(s_tx, out32, sizeof(out32), &written, portMAX_DELAY);
        if (written != sizeof(out32)) s_short_writes++;
        s_blocks++;
    }
}

void audio_start(uint32_t sample_rate, StreamBufferHandle_t src)
{
    s_src = src;
    // Prime with ~half the stream buffer: absorbs MP3 decode bursts / USB jitter.
    s_prime_bytes = xStreamBufferSpacesAvailable(src) / 2;
    s_prime_bytes -= s_prime_bytes % BLOCK_BYTES_IN;
    s_mute_step = 1000.0f / (AUDIO_MUTE_RAMP_MS * (float)sample_rate);

    gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_SCOPE,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    gpio_set_level(PIN_SCOPE, 0);

    i2s_init(sample_rate);
    ESP_LOGI(TAG, "I2S up: %lu Hz, 32-bit stereo, BCK=%d WS=%d DOUT=%d (muted until ready)",
             (unsigned long)sample_rate, PIN_I2S_BCK, PIN_I2S_WS, PIN_I2S_DOUT);

    xTaskCreatePinnedToCore(audio_task, "audio", 4096, NULL,
                            configMAX_PRIORITIES - 2, NULL, 1);
}

void audio_get_stats(audio_stats_t *out)
{
    out->blocks       = s_blocks;
    out->underruns    = s_underruns;
    out->short_writes = s_short_writes;
    out->dsp_us_max   = s_max_cycles / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    s_max_cycles = 0;
}

void audio_set_out_mode(out_mode_t mode)
{
    if (mode < OUT_MODE_COUNT) s_mode = mode;
}

out_mode_t audio_get_out_mode(void)
{
    return s_mode;
}

void audio_mute(uint32_t reason, bool on)
{
    if (on) __atomic_fetch_or((uint32_t *)&s_mute, reason, __ATOMIC_SEQ_CST);
    else    __atomic_fetch_and((uint32_t *)&s_mute, ~reason, __ATOMIC_SEQ_CST);
}

uint32_t audio_mute_mask(void)
{
    return s_mute;
}

bool audio_wait_silent(uint32_t timeout_ms)
{
    // Fade time + every DMA buffer refilled with zeros, plus margin.
    const uint32_t need = DMA_DESC_NUM + 2;
    for (uint32_t t = 0; t < timeout_ms; t += 2) {
        if (s_silent_blocks >= need) return true;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return false;
}

void audio_set_input_gain(float linear)
{
    if (linear < 0.0f) linear = 0.0f;
    if (linear > 1.0f) linear = 1.0f;
    s_in_gain = linear;
}

bool audio_is_running(void)
{
    return s_blocks > 0 && s_primed;
}

bool audio_is_playing(void)
{
    return s_mute == 0 && s_primed;
}

void audio_wdt_test(void)
{
    ESP_LOGW(TAG, "watchdog test: hanging the audio task; reset in ~%d s",
             CONFIG_ESP_TASK_WDT_TIMEOUT_S);
    s_hang = true;
}
