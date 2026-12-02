# ESP32 Active Crossover

A two-way active speaker crossover running on an ESP32-S3. The board shows up on
a computer as a USB sound card, splits the audio with a Linkwitz-Riley 4th-order
crossover, and drives a woofer and a tweeter on separate channels of a PCM5102A
I2S DAC. Settings are changed on a 240x240 LCD with a rotary encoder.

Built as the final project for ECE 4180 (Embedded Systems Design).

## Features

- **USB audio input**: USB Audio Class speaker, 48 kHz, 24-bit stereo. The
  feedback endpoint locks the host to the ESP32-S3's I2S clock, so the
  buffers don't drift into clicks (see
  [`components/usb_device_uac/ECE4180_PATCH.md`](firmware/components/usb_device_uac/ECE4180_PATCH.md)).
- **DSP chain**: mono downmix → -6 dB headroom → 3-band parametric EQ
  (peak / low shelf / high shelf, -15..+6 dB) → LR4 low-pass / high-pass split →
  per-output trim (cut only, -20..0 dB), delay (up to 255 samples) and polarity →
  master volume (-90..0 dB). PEQ boost is capped at the 6 dB of headroom so a
  single boosted band can't clip at full volume.
- **Output**: left channel = woofer, right channel = tweeter.
- **Tweeter protection**: the high-pass can never be set below 1500 Hz
  (default crossover 1900 Hz).
- **UI**: ST7789 LCD home screen and menu, rotary encoder, push button, RUN LED
  and a breathing MUTE LED.
- **Presets**: 4 preset slots saved to NVS; the boot preset loads on startup.
- **Safety**: outputs start muted, all NVS writes happen muted, and the audio
  task is on a 2 s task watchdog that resets the chip if it stalls.

## Architecture

| Core | Task       | Job                                                        |
|------|------------|------------------------------------------------------------|
| 0    | source     | USB audio (TinyUSB + UAC) → stream buffer                  |
| 1    | audio      | stream buffer → DSP (PEQ + LR4) → mute → I2S → PCM5102A    |
| 0    | UI         | LCD screens, button, encoder                               |
| 0    | LEDs       | RUN LED (digital), MUTE LED (PWM breathing)                |

## Hardware

- ESP32-S3 dev board (8 MB flash)
- PCM5102A I2S DAC module
- ST7789 240x240 SPI LCD
- CUI AMT103 encoder (5 V, through 4.7k/10k dividers), push button, 2 LEDs
  with 330 Ω resistors
- Two-way speaker driven by one stereo amplifier (L = woofer, R = tweeter)

Full schematic: see the circuit diagram submitted with this report.

### Pin map

The single source of truth is [`firmware/main/pins.h`](firmware/main/pins.h).

| Signal         | GPIO | Notes                                   |
|----------------|------|-----------------------------------------|
| LCD SCK (SCL)  | 12   | SPI2                                    |
| LCD MOSI (SDA) | 11   |                                         |
| LCD CS         | 10   |                                         |
| LCD DC         | 14   |                                         |
| LCD RST        | 13   | BLK not connected (backlight on)        |
| I2S BCK        | 4    | No MCLK; the DAC derives it from BCK    |
| I2S WS (LCK)   | 5    |                                         |
| I2S DOUT (DIN) | 6    |                                         |
| DAC XMT        | —    | Tied to 3V3; mute is in software        |
| Encoder A      | 36   | Shared with PSRAM pins; keep PSRAM off. 4.7k/10k divider (5 V → 3.4 V) |
| Encoder B      | 37   |                                         |
| Button         | 17   |                                         |
| RUN LED        | 2    |                                         |
| MUTE LED       | 1    |                                         |

## Building and flashing

Requires [ESP-IDF](https://docs.espressif.com/projects/esp-idf/) v5.5.

```sh
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p COM3 flash monitor
```

Flash and read the logs through the board's **UART** port. The **native USB**
port is the USB sound card; plug it into the computer and pick
**ESP UAC Device** as the audio output.

## Repository layout

```
firmware/
  main/                    application code (audio, dsp, ui, lcd, ...)
  components/usb_device_uac/   patched copy of espressif/usb_device_uac 1.3.2
  partitions.csv           NVS (presets) + 2 MB app
  sdkconfig.defaults       project configuration
```

## Libraries and sources

| Library / source | Used for | Changes |
|------------------|----------|---------|
| [ESP-IDF v5.5](https://github.com/espressif/esp-idf) | FreeRTOS, I2S, SPI + `esp_lcd` (ST7789), PCNT, LEDC, GPIO, NVS, task watchdog | None |
| [espressif/usb_device_uac 1.3.2](https://components.espressif.com/components/espressif/usb_device_uac) | USB Audio Class speaker device | Patched local copy in `firmware/components/usb_device_uac`: the speaker FIFO is drained at the I2S rate instead of the host's packet rate, so the feedback endpoint locks the computer to the ESP32-S3's I2S clock; added `uac_device_spk_active()`. See [`ECE4180_PATCH.md`](firmware/components/usb_device_uac/ECE4180_PATCH.md). |
| [TinyUSB](https://github.com/hathach/tinyusb) (via [espressif/tinyusb](https://components.espressif.com/components/espressif/tinyusb)) | USB device stack, pulled in by `usb_device_uac` | None |
| [Adafruit-GFX-Library `glcdfont.c`](https://github.com/adafruit/Adafruit-GFX-Library/blob/master/glcdfont.c) | 5x7 bitmap font for the LCD (`firmware/main/font5x7.h`) | Copied as a C array; BSD license kept in the file |
| [RBJ Audio EQ Cookbook](https://www.w3.org/TR/audio-eq-cookbook/) | Biquad formulas for the PEQ and LR4 filters (`firmware/main/dsp.c`) | Formulas only, no code copied |

## License

The `usb_device_uac` component keeps its original license
([`license.txt`](firmware/components/usb_device_uac/license.txt)).
