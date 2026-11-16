// Presets: DSP parameter sets saved in NVS (non-volatile flash storage).
// The last saved/loaded slot is remembered and loaded again at boot.
#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "dsp.h"

#define PRESET_SLOTS 4

// Init NVS. Call once at boot, before anything else touches flash storage.
void presets_init(void);

// Boot: load the last-used preset into *out. Returns false (and leaves *out
// alone) if there is none or it was saved by an incompatible firmware.
bool preset_load_boot(dsp_params_t *out);

// Runtime: mute -> wait for silence -> write flash -> unmute. Safe while playing.
esp_err_t preset_save(int slot, const dsp_params_t *p);

// Runtime: mute, apply the preset to the DSP, remember it as last-used, unmute.
esp_err_t preset_load(int slot);

// Slot loaded/saved most recently, or -1 if running defaults.
int preset_current(void);
