# ESP32 Active Crossover

A two-way active speaker crossover running on an ESP32-S3. The board shows up on
a computer as a USB sound card, splits the audio with a Linkwitz-Riley 4th-order
crossover, and drives a woofer and a tweeter on separate channels of a PCM5102A
I2S DAC. Settings are changed on a 240x240 LCD with a rotary encoder, or over a
serial console.

Built as the final project for ECE 4180 (Embedded Systems Design).

## Features

- **USB audio input**: USB Audio Class speaker, 48 kHz, 24-bit stereo. The
  feedback endpoint locks the host to the ESP32-S3's I2S clock, so the
  buffers don't drift into clicks (see
  [`components/usb_device_uac/ECE4180_PATCH.md`](firmware/components/usb_device_uac/ECE4180_PATCH.md)).
- **DSP chain**: mono downmix → -6 dB headroom → 3-band parametric EQ
  (peak / low shelf / high shelf) → LR4 low-pass / high-pass split → per-output
  gain, delay (up to 255 samples) and polarity → master volume.
- **Output**: left channel = woofer, right channel = tweeter.
- **Tweeter protection**: the high-pass can never be set below 1500 Hz
  (default crossover 1900 Hz).
- **UI**: ST7789 LCD home screen and menu, rotary encoder, push button, RUN LED
  and a breathing MUTE LED.
- **Presets**: 4 preset slots saved to NVS; the boot preset loads on startup.
- **Serial console** (`xover>` prompt) for scripting and tuning.
- **Demo mode**: plays an MP3 from a flash partition when no computer is
  connected.
- **Safety**: outputs start muted, all NVS writes happen muted, and the audio
  task is on a 2 s task watchdog that resets the chip if it stalls.

## Architecture

| Core | Task       | Job                                                        |
|------|------------|------------------------------------------------------------|
| 0    | source     | USB audio (TinyUSB + UAC) or MP3/tone → stream buffer      |
| 1    | audio      | stream buffer → DSP (PEQ + LR4) → mute → I2S → PCM5102A    |
| 0    | UI         | LCD screens, button, encoder                               |
| 0    | LEDs       | RUN LED (digital), MUTE LED (PWM breathing)                |
| 0    | console    | serial commands on UART0                                   |

## Hardware

- ESP32-S3 dev board (8 MB flash)
- PCM5102A I2S DAC module
- ST7789 240x240 SPI LCD
- Rotary encoder, push button, 2 LEDs
- Two-way speaker with external amplifiers for the woofer and tweeter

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
| DAC XMT        | 7    | Unused; tied to 3V3, mute is in software |
| Encoder A      | 36   | Shared with PSRAM pins; keep PSRAM off  |
| Encoder B      | 37   |                                         |
| Button         | 17   |                                         |
| RUN LED        | 2    |                                         |
| MUTE LED       | 1    |                                         |
| Scope timing   | 8    | High while the audio task computes      |

## Building and flashing

Requires [ESP-IDF](https://docs.espressif.com/projects/esp-idf/) v5.5.

```sh
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p COM3 flash monitor
```

Flash and use the console through the board's **UART** port. The **native USB**
port is the USB sound card; plug it into the computer and pick
**ESP UAC Device** as the audio output.

### Demo mode (MP3 from flash)

1. In `idf.py menuconfig` → *ECE4180 Crossover* → *Audio input source*, choose
   **MP3 song**, then rebuild and flash.
2. Write a song to the `music` partition (only needed once; it survives app
   flashes):

   ```powershell
   .\tools\flash_music.ps1 music\song.mp3 -Port COM3
   ```

If no song is flashed, the board plays a 1 kHz test tone.

## Console commands

Type `help` at the `xover>` prompt for the full list.

| Command | Description |
|---------|-------------|
| `show` | Print all DSP settings and biquad coefficients |
| `xover <hz>` | Crossover frequency (clamped to the tweeter minimum) |
| `vol <dB>` | Master volume, -90..0 |
| `peq <1-3> on\|off` | Enable or disable a PEQ band |
| `peq <1-3> peak\|lowshelf\|highshelf <hz> <q> <gain_dB>` | Set a PEQ band |
| `bypass on\|off` | EQ bypass (crossover always stays on) |
| `out w\|t gain <dB>` / `delay <samples>` / `invert on\|off` | Per-output settings |
| `mute [on\|off]` | Toggle or set the user mute |
| `save [0-3]` / `load <0-3>` | Save / load a preset slot |
| `defaults` | Apply default settings (not saved) |
| `stat` | Print audio and source counters |
| `log on\|off` | 1 Hz status line |

## Repository layout

```
firmware/
  main/                    application code (audio, dsp, ui, lcd, console, ...)
  components/usb_device_uac/   patched copy of espressif/usb_device_uac 1.3.2
  tools/                   MP3 → flash image scripts
  partitions.csv           2 MB app + ~6 MB music partition
  sdkconfig.defaults       project configuration
```

## License

The `usb_device_uac` component keeps its original license
([`license.txt`](firmware/components/usb_device_uac/license.txt)).
