idf_component_register(
    SRCS "main.c" "audio.c" "dsp.c" "source.c" "lcd.c" "button.c" "encoder.c"
         "ui.c" "presets.c" "leds.c" "console.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_driver_i2s esp_driver_spi esp_driver_gpio esp_driver_ledc
                  esp_driver_pcnt esp_lcd esp_partition nvs_flash console usb_device_uac
)
