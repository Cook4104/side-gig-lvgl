#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "lvgl.h"

/* SPI buses, ILI9341, XPT2046, LVGL (UI task pinned to core 0), SD card. */
lv_display_t *board_init(void);
bool board_sd_ok(void);
/* Appends "[hh:mm:ss uptime] text" to the transcript file on the SD card. */
void board_append_text(const char *text);
