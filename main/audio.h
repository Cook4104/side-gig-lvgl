#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "app_config.h"

/* Allocates the PSRAM ring and starts the sampling task on core 1. */
esp_err_t audio_init(void);

void     audio_start(void);              /* begin a take (marks start position) */
void     audio_stop(void);
bool     audio_is_recording(void);
float    audio_get_dbfs(void);           /* live level, always updated */
uint32_t audio_elapsed_ms(void);

/* Ring access for the HTTP server. Positions are monotonically increasing
 * byte counters (wrap at 2^32); data lives at (pos & (AUDIO_RING_BYTES-1)). */
uint32_t        audio_write_pos(void);
uint32_t        audio_start_pos(void);
const uint8_t  *audio_ring(void);
uint32_t        audio_adc_overflows(void);
