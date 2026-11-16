# Local copy of espressif/usb_device_uac 1.3.2 (patched)

Copied from the component registry so the speaker FIFO can be drained at the
device's I2S rate instead of the host's packet rate.

Upstream behaviour: `tud_audio_rx_done_isr()` reads exactly 1 ms of audio for every
packet the host sends. That drains TinyUSB's FIFO at the host's rate, so the
FIFO-count feedback endpoint only ever matches the host to itself. The real clock
mismatch (host USB clock vs. the ESP32-S3's I2S clock) then piles up downstream and
eventually causes a click.

Patch (search for `ECE4180 PATCH` in usb_device_uac.c):
- `tud_audio_rx_done_isr()` no longer reads; it only waits for the initial
  half-full prefill and then notifies the speaker task.
- `usb_spk_task()` drains the FIFO in 1 ms chunks and calls `output_cb`, which may
  block until the application's I2S-paced buffer has room. While it blocks, data
  waits in the FIFO; the FIFO level now tracks host-vs-I2S rate, and TinyUSB's
  feedback (proportional control around half full) locks the host to the S3 clock.
- Added `uac_device_spk_fifo_level()` and `uac_device_spk_active()` for the
  status screen.
