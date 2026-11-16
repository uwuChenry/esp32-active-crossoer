#include "source.h"

#include <math.h>
#include <string.h>
#include "freertos/task.h"
#include "esp_partition.h"
#include "esp_log.h"
#include "mp3dec.h"          // Helix MP3 decoder (chmorgan/esp-libhelix-mp3)
#include "usb_device_uac.h"  // patched local copy, see components/usb_device_uac
#include "audio.h"           // audio_set_input_gain() for the computer's volume slider

static const char *TAG = "source";

#ifdef CONFIG_XOVER_SOURCE_USB
#define USE_USB 1
#else
#define USE_USB 0
#endif

// The stream buffer always carries interleaved stereo int32 (SRC_FRAME_BYTES per frame).
#define SONG_SB_BYTES   (32 * 1024)            // ~90 ms at 44.1 kHz
#define USB_SB_BYTES    (8 * 48 * SRC_FRAME_BYTES)  // 8 ms at 48 kHz: keeps USB latency low

#if defined(CONFIG_XOVER_SOURCE_USB) && CONFIG_UAC_BYTES_PER_SAMPLE != 4
#error "USB source expects 4-byte samples: set UAC bit resolution to 24-in-32 (or 32)"
#endif
#define USB_RATE        48000
#define MUSIC_SUBTYPE   ((esp_partition_subtype_t)0x40)
#define MUSIC_MAGIC     0x3153554Du            // "MUS1", little-endian
#define TONE_HZ         1000.0f
#define TONE_RATE       48000
#define MP3_INBUF       (8 * 1024)

// Header written by tools/make_music_bin.py, followed by the raw MP3 bytes.
typedef struct {
    uint32_t magic;
    uint32_t length;         // MP3 bytes after the header
    uint32_t sample_rate;
    uint32_t reserved;
} music_hdr_t;

static StreamBufferHandle_t s_sb;
static const esp_partition_t *s_part;
static music_hdr_t s_hdr;

static volatile source_kind_t s_kind;
static volatile uint32_t s_rate;
static volatile uint32_t s_loops;
static volatile uint32_t s_errors;

// USB host controls
static volatile int   s_host_volume = 100;    // 0..100 (component maps -50..0 dB)
static volatile bool  s_host_mute;

// ---------- MP3 from flash ----------

static void mp3_task(void *arg)
{
    static uint8_t inbuf[MP3_INBUF];
    static int16_t pcm[MAX_NCHAN * MAX_NGRAN * MAX_NSAMP];   // one frame, stereo
    static int32_t out[MAX_NCHAN * MAX_NGRAN * MAX_NSAMP];   // same, as int32 for the buffer

    HMP3Decoder dec = MP3InitDecoder();
    if (!dec) {
        ESP_LOGE(TAG, "MP3InitDecoder failed (out of memory)");
        vTaskDelete(NULL);
    }

    const uint32_t base = sizeof(music_hdr_t);
    uint32_t file_pos = 0;           // next MP3 byte to read from flash
    uint8_t *rp = inbuf;             // decoder read pointer
    int bytes_left = 0;              // unread bytes at rp

    for (;;) {
        // Top up the input buffer.
        if (bytes_left < MP3_INBUF / 2 && file_pos < s_hdr.length) {
            memmove(inbuf, rp, bytes_left);
            rp = inbuf;
            uint32_t n = MP3_INBUF - bytes_left;
            if (n > s_hdr.length - file_pos) n = s_hdr.length - file_pos;
            if (esp_partition_read(s_part, base + file_pos, inbuf + bytes_left, n) != ESP_OK) {
                ESP_LOGE(TAG, "flash read failed at %lu", (unsigned long)file_pos);
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            file_pos += n;
            bytes_left += n;
        }

        // End of song: start over.
        if (file_pos >= s_hdr.length && bytes_left < 4) {
            file_pos = 0;
            bytes_left = 0;
            rp = inbuf;
            s_loops++;
            continue;
        }

        int off = MP3FindSyncWord(rp, bytes_left);
        if (off < 0) {               // no frame start in what we have
            bytes_left = 0;
            continue;
        }
        rp += off;
        bytes_left -= off;

        uint8_t *before = rp;
        int err = MP3Decode(dec, &rp, &bytes_left, pcm, 0);
        if (err != ERR_MP3_NONE) {
            if (err == ERR_MP3_INDATA_UNDERFLOW && file_pos >= s_hdr.length) {
                bytes_left = 0;      // truncated last frame: wrap around
            } else if (err != ERR_MP3_MAINDATA_UNDERFLOW) {
                s_errors++;          // bad frame: skip a byte and resync
                if (rp == before && bytes_left > 0) { rp++; bytes_left--; }
            }
            continue;
        }

        MP3FrameInfo fi;
        MP3GetLastFrameInfo(dec, &fi);
        if ((uint32_t)fi.samprate != s_rate) {
            s_errors++;              // rate changed mid-file: can't play this frame
            continue;
        }

        int frames = fi.outputSamps / fi.nChans;
        for (int i = 0; i < frames; i++) {   // int16 -> MSB-aligned int32 (mono: copy to L and R)
            int32_t l = (int32_t)pcm[fi.nChans == 1 ? i : 2 * i] << 16;
            int32_t r = (int32_t)pcm[fi.nChans == 1 ? i : 2 * i + 1] << 16;
            out[2 * i] = l;
            out[2 * i + 1] = r;
        }
        xStreamBufferSend(s_sb, out, frames * SRC_FRAME_BYTES, portMAX_DELAY);
    }
}

// ---------- fallback tone ----------

static void tone_task(void *arg)
{
    static int32_t buf[256 * 2];
    const float inc = TONE_HZ / TONE_RATE;
    float ph = 0.0f;
    for (;;) {
        for (int i = 0; i < 256; i++) {
            int32_t v = (int32_t)(1073741824.0f * sinf(6.28318530718f * ph));   // -6 dBFS
            buf[2 * i] = buf[2 * i + 1] = v;
            ph += inc; if (ph >= 1.0f) ph -= 1.0f;
        }
        xStreamBufferSend(s_sb, buf, sizeof(buf), portMAX_DELAY);
    }
}

// ---------- USB audio ----------

static void update_host_gain(void)
{
    // Component reports volume as 0..100 = -50..0 dB (linear in dB). Applied
    // in float by the audio task, so turning it down costs no resolution.
    int v = s_host_volume;
    audio_set_input_gain((s_host_mute || v <= 0) ? 0.0f : powf(10.0f, (v / 2.0f - 50.0f) / 20.0f));
}

static void usb_set_volume(uint32_t volume, void *ctx)
{
    s_host_volume = (int)volume;
    update_host_gain();
}

static void usb_set_mute(uint32_t mute, void *ctx)
{
    s_host_mute = mute != 0;
    update_host_gain();
}

// Called from the UAC speaker task with 1 ms of audio: 24-bit samples,
// MSB-aligned in 32-bit slots, i.e. already full-scale int32. Passed through
// untouched. Blocking here is the point: it paces the FIFO drain to the I2S
// clock (see ECE4180_PATCH.md).
static esp_err_t usb_output(uint8_t *buf, size_t len, void *ctx)
{
    xStreamBufferSend(s_sb, buf, len, portMAX_DELAY);
    return ESP_OK;
}

static void usb_start(void)
{
    uac_device_config_t cfg = {
        .skip_tinyusb_init = false,
        .output_cb = usb_output,
        .input_cb = NULL,                    // no microphone
        .set_mute_cb = usb_set_mute,
        .set_volume_cb = usb_set_volume,
        .cb_ctx = NULL,
    };
    ESP_ERROR_CHECK(uac_device_init(&cfg));
}

// ---------- public ----------

static bool song_present(void)
{
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, MUSIC_SUBTYPE, "music");
    if (!s_part) {
        ESP_LOGW(TAG, "no 'music' partition in the partition table");
        return false;
    }
    if (esp_partition_read(s_part, 0, &s_hdr, sizeof(s_hdr)) == ESP_OK &&
        s_hdr.magic == MUSIC_MAGIC && s_hdr.length > 0 &&
        s_hdr.length <= s_part->size - sizeof(s_hdr) &&
        s_hdr.sample_rate >= 8000 && s_hdr.sample_rate <= 96000) {
        return true;
    }
    ESP_LOGW(TAG, "music partition is empty (flash one with tools/flash_music.ps1)");
    return false;
}

StreamBufferHandle_t source_start(uint32_t *sample_rate_out)
{
    if (USE_USB) {
        s_sb = xStreamBufferCreate(USB_SB_BYTES, 1);
        assert(s_sb);
        s_kind = SRC_USB;
        s_rate = USB_RATE;
        ESP_LOGI(TAG, "USB audio: %d Hz stereo 16-bit speaker on the native USB port", USB_RATE);
        usb_start();
    } else {
        s_sb = xStreamBufferCreate(SONG_SB_BYTES, 1);
        assert(s_sb);
        if (song_present()) {
            s_kind = SRC_SONG;
            s_rate = s_hdr.sample_rate;
            ESP_LOGI(TAG, "song: %lu bytes MP3 at %lu Hz, looping",
                     (unsigned long)s_hdr.length, (unsigned long)s_hdr.sample_rate);
            xTaskCreatePinnedToCore(mp3_task, "mp3", 8192, NULL, 10, NULL, 0);
        } else {
            s_kind = SRC_TONE;
            s_rate = TONE_RATE;
            ESP_LOGI(TAG, "no song: playing a %.0f Hz test tone", TONE_HZ);
            xTaskCreatePinnedToCore(tone_task, "tone", 3072, NULL, 10, NULL, 0);
        }
    }
    *sample_rate_out = s_rate;
    return s_sb;
}

void source_get_info(source_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->kind          = s_kind;
    out->sample_rate   = s_rate;
    out->buf_bytes     = s_sb ? xStreamBufferBytesAvailable(s_sb) : 0;
    out->loops         = s_loops;
    out->decode_errors = s_errors;
    if (s_kind == SRC_USB) {
        out->usb_streaming = uac_device_spk_active();
        out->usb_fifo      = uac_device_spk_fifo_level();
        out->host_volume   = s_host_volume;
        out->host_mute     = s_host_mute;
    }
}
