#include "source.h"

#include <math.h>
#include <string.h>
#include "freertos/task.h"
#include "esp_partition.h"
#include "esp_log.h"
#include "mp3dec.h"          // Helix MP3 decoder (chmorgan/esp-libhelix-mp3)

static const char *TAG = "source";

#define SB_BYTES        (32 * 1024)            // ~180 ms of 44.1k stereo int16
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

static volatile bool     s_is_song;
static volatile uint32_t s_rate;
static volatile uint32_t s_loops;
static volatile uint32_t s_errors;

// ---------- MP3 from flash ----------

static void mp3_task(void *arg)
{
    static uint8_t inbuf[MP3_INBUF];
    static int16_t pcm[MAX_NCHAN * MAX_NGRAN * MAX_NSAMP];   // one frame, stereo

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
        if (fi.nChans == 1) {        // mono file: duplicate to L and R (back to front, in place)
            for (int i = frames - 1; i >= 0; i--) {
                pcm[2 * i + 1] = pcm[i];
                pcm[2 * i]     = pcm[i];
            }
        }
        xStreamBufferSend(s_sb, pcm, frames * 2 * sizeof(int16_t), portMAX_DELAY);
    }
}

// ---------- fallback tone ----------

static void tone_task(void *arg)
{
    static int16_t buf[256 * 2];
    const float inc = TONE_HZ / TONE_RATE;
    float ph = 0.0f;
    for (;;) {
        for (int i = 0; i < 256; i++) {
            int16_t v = (int16_t)(16384.0f * sinf(6.28318530718f * ph));   // -6 dBFS
            buf[2 * i] = buf[2 * i + 1] = v;
            ph += inc; if (ph >= 1.0f) ph -= 1.0f;
        }
        xStreamBufferSend(s_sb, buf, sizeof(buf), portMAX_DELAY);
    }
}

// ---------- public ----------

StreamBufferHandle_t source_start(uint32_t *sample_rate_out)
{
    s_sb = xStreamBufferCreate(SB_BYTES, 1);
    assert(s_sb);

    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, MUSIC_SUBTYPE, "music");
    bool song = false;
    if (!s_part) {
        ESP_LOGW(TAG, "no 'music' partition in the partition table");
    } else if (esp_partition_read(s_part, 0, &s_hdr, sizeof(s_hdr)) == ESP_OK &&
               s_hdr.magic == MUSIC_MAGIC && s_hdr.length > 0 &&
               s_hdr.length <= s_part->size - sizeof(s_hdr) &&
               s_hdr.sample_rate >= 8000 && s_hdr.sample_rate <= 96000) {
        song = true;
    } else {
        ESP_LOGW(TAG, "music partition is empty (flash one with tools/flash_music.ps1)");
    }

    s_is_song = song;
    s_rate = song ? s_hdr.sample_rate : TONE_RATE;
    *sample_rate_out = s_rate;

    if (song) {
        ESP_LOGI(TAG, "song: %lu bytes MP3 at %lu Hz, looping",
                 (unsigned long)s_hdr.length, (unsigned long)s_hdr.sample_rate);
        xTaskCreatePinnedToCore(mp3_task, "mp3", 8192, NULL, 10, NULL, 0);
    } else {
        ESP_LOGI(TAG, "no song: playing a %.0f Hz test tone", TONE_HZ);
        xTaskCreatePinnedToCore(tone_task, "tone", 3072, NULL, 10, NULL, 0);
    }
    return s_sb;
}

void source_get_info(source_info_t *out)
{
    out->is_song       = s_is_song;
    out->sample_rate   = s_rate;
    out->loops         = s_loops;
    out->decode_errors = s_errors;
}
