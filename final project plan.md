# ECE 4180 Final Project: Mono Two-Way Active Crossover on ESP32-S3

Real-time audio DSP crossover. Stereo audio in, mono downmix, 3-band parametric EQ, 4th-order Linkwitz–Riley (LR4) split, then separate woofer and tweeter feeds out of a stereo I2S DAC into a two-channel amp. Controlled by one rotary encoder, one pushbutton and an SPI LCD.

## Hardware

| Part | Notes |
|---|---|
| ESP32-S3 dev board | Dual-core 240 MHz with FPU; use float32 DSP. Native USB port = audio in (stage 4). Check whether the board also has a separate USB-UART port; the console moves there once native USB carries audio. |
| PCM5102A DAC module (purple board) | Left channel = woofer feed, right channel = tweeter feed. 3.5 mm jack → RCA cable → amp. |
| MRD1.54IPS LCD, 240×240, ST7789, SPI | Write-only SPI (no MISO). Check for a BLK backlight pin; if present, put it on a GPIO for PWM dimming. |
| AMT103 capacitive encoder | Supply 3.6–5.5 V, so run it at 5 V. CMOS push-pull outputs, no contact bounce. Set the DIP switches to 48 PPR. No built-in switch. |
| 1 pushbutton | The only button. |
| LEDs | Status: running / muted. |
| Fosi Audio V3 amp | Left = woofer, right = tweeter. Its volume knob is set once; the encoder is the everyday volume control. |
| DIY two-way speaker | Drivers wired directly to the amp, with no passive crossover. |

## Pin map (final)

| Signal | GPIO | Notes |
|---|---|---|
| LCD SCK (labeled SCL) | 12 | FSPI native pins |
| LCD MOSI (labeled SDA) | 11 | |
| LCD CS | 10 | |
| LCD DC | 14 | Low = command, high = data |
| LCD RES | 13 | 13 is the default Arduino MISO: always call `SPI.begin(12, -1, 11, 10)` |
| DAC BCK | 4 | |
| DAC LCK (WS) | 5 | |
| DAC DIN | 6 | |
| DAC XMT (soft mute) | 7 | Stage 1: tie to 3V3. Later: GPIO7 + 10 kΩ pull-down, so it is muted at boot. Low = mute. |
| Encoder A | 15 | Via a 4.7 kΩ (series) / 10 kΩ (to GND) divider; internal pull-up OFF |
| Encoder B | 16 | Same divider; internal pull-up OFF |
| Pushbutton | 17 | To GND, internal pull-up ON |
| Status LEDs | 1, 2 | Each with a series resistor |
| Scope timing pin | 8 | Toggle around DSP processing to measure CPU time |

DAC fixed pins: SCK, FMT, FLT and DMP to GND (check the solder bridges on the back; XMT must not be bridged high once GPIO7 controls it). VIN = 5V. The DAC makes its own clock from BCK, so it needs no MCLK.

Do not use: GPIO 0, 3, 45, 46 (strapping); 19, 20 (USB); 43, 44 (UART0 console); 26–32 (flash); 33–37 on octal-PSRAM boards.

## Audio spec

- 48 kHz, I2S Philips format, 32-bit stereo slots out to the DAC (int32, MSB-aligned).
- Internal processing in float32, in blocks of 48 frames (1 ms).
- Chain:
  1. Mono downmix `(L + R) / 2`
  2. Fixed −6 dB headroom
  3. 3 peaking PEQ bands (RBJ Audio EQ Cookbook)
  4. LR4 split: woofer gets 2× Butterworth low-pass biquads (Q = 0.7071) at fc; tweeter gets 2× Butterworth high-pass biquads at the same fc. LR4 outputs are in phase, so no polarity flip is needed.
  5. Per output: gain, integer-sample delay (ring buffer; 1 sample = 20.83 µs) and polarity
  6. Volume
  7. Clip to int32
- Biquads: transposed direct form II, float.
- Coefficients are computed only outside the audio task.

## Safety rules

- The tweeter feed always passes through the LR4 high-pass. "Bypass" bypasses EQ only, never the crossover.
- Clamp the crossover frequency to a minimum, `XOVER_MIN_HZ`. `XOVER_HZ` and `XOVER_MIN_HZ` are TBD by the user from tweeter specs (2–3 kHz is typical for a two-way).
- Outputs stay muted (XMT low) until the audio task is running. Mute during preset changes and during NVS writes, because flash writes stall both cores.
- Bench testing: low amp volume, series film cap on the tweeter.

## Firmware architecture

- **Core 1:** one high-priority audio task, pinned with `xTaskCreatePinnedToCore`. Each block:
  1. Get input (tone generator, or later the USB ring buffer)
  2. Run the DSP
  3. Call `i2s_channel_write`, which blocks and so paces the loop
  4. Feed the task watchdog

  No logging, malloc, LCD or flash access in this loop.
- **Core 0:** USB stack and UAC callback (writes into a stream buffer), UI task (encoder, button, LCD), coefficient math, UART console, NVS, and Wi-Fi if added.
- **Parameter changes:** the UI computes coefficients into a spare set and atomically swaps a pointer. The audio task reads the pointer once at the start of each block.
- **Framework:** ESP-IDF recommended from the start, because stage 4 (USB audio) needs the ESP-IDF component `espressif/usb_device_uac`. Arduino-ESP32 is fine only for throwaway tests of stages 1–3.

## Build stages (do in order; each needs a passing check before moving on)

1. **Tone → DAC.** Generate a 1 kHz sine with a phase accumulator and send it over I2S. Check: a clean sine on both DAC outputs on the scope.
2. **LCD.** ST7789 init at 240×240; show the crossover frequency and a status line. If the screen stays black, try SPI mode 3. If colors are inverted, toggle display inversion.
3. **Hard-coded LR4.** Feed the tone or a slow sweep through the full chain, with PEQ flat. Check:
   - Each output is about −6 dB at fc.
   - Each output is about −25 dB one octave past fc.
   - The electrical sum is flat.
   - The scope timing pin shows the DSP time well under 1 ms per block.
4. **USB audio in.** Replace the tone with `usb_device_uac` (48 kHz stereo speaker, feedback endpoint on) feeding a stream buffer. The serial console moves to the UART port. Check: music plays from the computer through both outputs with no periodic clicks.
5. **UI.** Encoder (PCNT peripheral or GPIO interrupts) and button (GPIO interrupt):
   - Encoder: volume by default.
   - Short press: enter menu / select.
   - Long press: back.
   - Menu items: crossover fc (clamped), 3 PEQ bands (frequency, Q, gain), woofer/tweeter gain, delay and polarity, EQ bypass, mute, save/load preset.
6. **Persistence and robustness:**
   - NVS presets; load the last one at boot; mute while saving.
   - Task watchdog on the audio task.
   - XMT on GPIO7.
   - LEDC PWM breathing on the status LED while muted.
   - UART console command that prints the current coefficients.
7. **Stretch:** a Wi-Fi web page to set parameters from a phone.

## Rubric features the firmware must demonstrate (10 boxes, 50 pts; cap is 40)

| Box | How it is demonstrated |
|---|---|
| New part | PCM5102A over I2S, AMT103, S3 native USB audio |
| SPI | ST7789 LCD |
| Digital input | Button and encoder |
| Digital output | LEDs and XMT mute line |
| PWM | Status LED breathing (or LCD backlight if a BLK pin exists) |
| Serial | UART console |
| Interrupts | Button and encoder ISRs; USB/I2S DMA events wake the audio task |
| Threaded | Core split above |
| NVS | Presets |
| Watchdog | Audio-task watchdog |

Stretch: Wi-Fi (+10).

## Open items for the user

- Crossover frequency and tweeter minimum (`XOVER_HZ`, `XOVER_MIN_HZ`)
- Whether the S3 board has a second (UART) USB port
- Whether the LCD has a BLK pin
- PCM5102A solder-bridge settings
