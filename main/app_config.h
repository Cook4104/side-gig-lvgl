#pragma once
#include "esp_adc/adc_continuous.h"

/* ---- Display / LVGL ---- */
#define LCD_H_RES 240
#define LCD_V_RES 320
#define LCD_BUF_LINES 40
#define LCD_SWAP_XY false
#define LCD_MIRROR_X true
#define LCD_MIRROR_Y false
#define LCD_INVERT_COLOR false

#define TOUCH_SWAP_XY false
#define TOUCH_MIRROR_X true
#define TOUCH_MIRROR_Y false

/* ---- Microphone: MAX9814 OUT -> GPIO10 = ADC1_CH9 ---- */
#define MIC_ADC_UNIT ADC_UNIT_1
#define MIC_ADC_CHANNEL ADC_CHANNEL_9
#define REC_SAMPLE_RATE 16000 /* Hz, 16-bit mono */
#define REC_SOFT_GAIN 1.0f

/* ---- Audio ring buffer in PSRAM (must be a power of two) ---- */
#define AUDIO_RING_BYTES (4 * 1024 * 1024) /* ~131 s at 16 kHz */
#define AUDIO_GUARD_BYTES (64 * 1024)
#define AUDIO_HTTP_MAX_CHUNK (32 * 1024) /* max bytes per GET /audio */

/* ---- Wi-Fi ---- */
#define WIFI_USE_STA 1 /* 0 = ESP32 hotspot (AP), 1 = join your LAN */
#define WIFI_AP_SSID "ESP32-Recorder"
#define WIFI_AP_PASS "recorder123" /* min 8 chars */
#define WIFI_AP_CHANNEL 6
#define WIFI_AP_IP_STR "192.168.4.1"
#define WIFI_STA_SSID "HUAWEI-2.4G-h33H"
#define WIFI_STA_PASS "zsMfZ3x3"
#define WIFI_STA_RETRIES 5 /* then falls back to hotspot */

/* ---- Storage (text only) ---- */
#define MOUNT_POINT "/sdcard"
#define TRANSCRIPT_FILE MOUNT_POINT "/transcripts.txt"
