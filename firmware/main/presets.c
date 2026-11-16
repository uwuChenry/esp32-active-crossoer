// Presets in NVS. Each slot is one blob: { version, size, dsp_params_t }.
//
// Flash writes stall both cores (the cache is turned off while flash is
// written), so every write happens with the output muted and the I2S DMA
// buffers already full of zeros. See audio_wait_silent().

#include "presets.h"

#include <stdio.h>
#include <string.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "audio.h"

static const char *TAG = "presets";

#define NVS_NS        "xover"
#define KEY_LAST      "last"

typedef struct {
    uint32_t     version;
    uint32_t     size;
    dsp_params_t p;
} preset_blob_t;

static int s_current = -1;

static void slot_key(int slot, char *key, size_t n) { snprintf(key, n, "p%d", slot); }

void presets_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition needs erasing (%s)", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

static esp_err_t read_slot(nvs_handle_t h, int slot, dsp_params_t *out)
{
    char key[8];
    slot_key(slot, key, sizeof(key));
    preset_blob_t blob;
    size_t len = sizeof(blob);
    esp_err_t err = nvs_get_blob(h, key, &blob, &len);
    if (err != ESP_OK) return err;
    if (len != sizeof(blob) || blob.version != DSP_PARAMS_VERSION ||
        blob.size != sizeof(dsp_params_t)) {
        return ESP_ERR_INVALID_VERSION;   // saved by a different firmware layout
    }
    *out = blob.p;   // dsp_set_params() clamps every field, so bad values can't do harm
    return ESP_OK;
}

bool preset_load_boot(dsp_params_t *out)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "no presets saved yet: using defaults");
        return false;
    }
    uint8_t last;
    esp_err_t err = nvs_get_u8(h, KEY_LAST, &last);
    if (err == ESP_OK && last < PRESET_SLOTS) err = read_slot(h, last, out);
    nvs_close(h);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "last preset not loadable (%s): using defaults", esp_err_to_name(err));
        return false;
    }
    s_current = last;
    ESP_LOGI(TAG, "loaded preset %d at boot", last);
    return true;
}

esp_err_t preset_save(int slot, const dsp_params_t *p)
{
    if (slot < 0 || slot >= PRESET_SLOTS) return ESP_ERR_INVALID_ARG;

    preset_blob_t blob = { .version = DSP_PARAMS_VERSION, .size = sizeof(dsp_params_t), .p = *p };
    char key[8];
    slot_key(slot, key, sizeof(key));

    audio_mute(MUTE_SYSTEM, true);
    if (!audio_wait_silent(200)) ESP_LOGW(TAG, "output not silent before flash write");

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, key, &blob, sizeof(blob));
        if (err == ESP_OK) err = nvs_set_u8(h, KEY_LAST, (uint8_t)slot);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }

    audio_mute(MUTE_SYSTEM, false);

    if (err == ESP_OK) {
        s_current = slot;
        ESP_LOGI(TAG, "saved preset %d", slot);
    } else {
        ESP_LOGE(TAG, "save preset %d failed: %s", slot, esp_err_to_name(err));
    }
    return err;
}

esp_err_t preset_load(int slot)
{
    if (slot < 0 || slot >= PRESET_SLOTS) return ESP_ERR_INVALID_ARG;

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    dsp_params_t p;
    if (err == ESP_OK) {
        err = read_slot(h, slot, &p);
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "load preset %d failed: %s", slot,
                 err == ESP_ERR_NVS_NOT_FOUND ? "slot is empty" : esp_err_to_name(err));
        return err;
    }

    // Mute across the parameter jump (and the "last" write below).
    audio_mute(MUTE_SYSTEM, true);
    if (!audio_wait_silent(200)) ESP_LOGW(TAG, "output not silent before flash write");
    dsp_set_params(&p);
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, KEY_LAST, (uint8_t)slot);
        nvs_commit(h);
        nvs_close(h);
    }
    audio_mute(MUTE_SYSTEM, false);

    s_current = slot;
    ESP_LOGI(TAG, "loaded preset %d", slot);
    return ESP_OK;
}

int preset_current(void)
{
    return s_current;
}
