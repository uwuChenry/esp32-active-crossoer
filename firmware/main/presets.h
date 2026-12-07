#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "dsp.h"

#define PRESET_SLOTS 4

void presets_init(void);

// false if no preset or old layout
bool preset_load_boot(dsp_params_t *out);

esp_err_t preset_save(int slot, const dsp_params_t *p);
esp_err_t preset_load(int slot);

// -1 = defaults
int preset_current(void);
