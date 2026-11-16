// Serial command console (ESP-IDF esp_console REPL). Type "help" for commands.
// Runs on whichever port is the primary console: native USB now, the UART
// port once stage 4 gives native USB to the USB-audio driver.
#pragma once
#include <stdbool.h>

void console_start(void);

// "log 1" turns on the 1 Hz status line (off by default so typing isn't interrupted).
bool console_status_log_enabled(void);
