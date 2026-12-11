#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/soc_caps.h"
#include "esp_adc/adc_continuous.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "audio.h"

#define ADC_FRAME_BYTES    1024
#define ADC_FRAME_SAMPLES  (ADC_FRAME_BYTES / SOC_ADC_DIGI_RESULT_BYTES)
#define RING_MASK          (AUDIO_RING_BYTES - 1)
#define DC_ALPHA           0.001f

static const char *TAG = "audio";

static uint8_t *s_ring;                       /* PSRAM */
static volatile uint32_t s_write_pos;         /* only the audio task writes this */
static volatile uint32_t s_start_pos;
static volatile uint32_t s_stop_pos;
static volatile bool     s_recording;
static volatile float    s_dbfs = -90.0f;
static volatile uint32_t s_adc_ovf;

static bool IRAM_ATTR on_pool_ovf(adc_continuous_handle_t h,
                                  const adc_continuous_evt_data_t *e, void *u)
{
    s_adc_ovf++;
    return false;
}

/* Runs on core 1. ADC setup happens here so the DMA interrupt is also on core 1. */
static void audio_task(void *arg)
{
    ESP_LOGI(TAG, "audio task on core %d", xPortGetCoreID());

    adc_continuous_handle_t adc = NULL;
    const adc_continuous_handle_cfg_t hcfg = {
        .max_store_buf_size = 16384,          /* ~256 ms of ADC data */
        .conv_frame_size = ADC_FRAME_BYTES,
    };
    ESP_ERROR_CHECK(adc_continuous_new_handle(&hcfg, &adc));

    adc_digi_pattern_config_t pat = {
        .atten = ADC_ATTEN_DB_12,
        .channel = MIC_ADC_CHANNEL,
        .unit = MIC_ADC_UNIT,
        .bit_width = ADC_BITWIDTH_12,
    };
    const adc_continuous_config_t cfg = {
        .pattern_num = 1,
        .adc_pattern = &pat,
        .sample_freq_hz = REC_SAMPLE_RATE,
        .conv_mode = ADC_CONV_SINGLE_UNIT_1,
        .format = ADC_DIGI_OUTPUT_FORMAT_TYPE2,
    };
    ESP_ERROR_CHECK(adc_continuous_config(adc, &cfg));
    const adc_continuous_evt_cbs_t cbs = { .on_pool_ovf = on_pool_ovf };
    ESP_ERROR_CHECK(adc_continuous_register_event_callbacks(adc, &cbs, NULL));
    ESP_ERROR_CHECK(adc_continuous_start(adc));

    uint8_t raw[ADC_FRAME_BYTES];
    int16_t pcm[ADC_FRAME_SAMPLES];
    float dc = 0;
    bool dc_init = false;

    for (;;) {
        uint32_t n = 0;
        if (adc_continuous_read(adc, raw, sizeof(raw), &n, 100) != ESP_OK) {
            continue;
        }
        int cnt = 0, peak = 0;
        for (uint32_t i = 0; i + SOC_ADC_DIGI_RESULT_BYTES <= n; i += SOC_ADC_DIGI_RESULT_BYTES) {
            adc_digi_output_data_t *p = (adc_digi_output_data_t *)&raw[i];
            if (p->type2.channel != MIC_ADC_CHANNEL) {
                continue;
            }
            float x = (float)p->type2.data;
            if (!dc_init) { dc = x; dc_init = true; }
            dc += (x - dc) * DC_ALPHA;                 /* remove MAX9814 DC bias */
            float v = (x - dc) * 16.0f * REC_SOFT_GAIN; /* 12 -> 16 bit */
            if (v > 32767.0f)  v = 32767.0f;
            if (v < -32768.0f) v = -32768.0f;
            int16_t s = (int16_t)v;
            pcm[cnt++] = s;
            int a = s < 0 ? -s : s;
            if (a > peak) peak = a;
        }
        if (cnt == 0) {
            continue;
        }
        s_dbfs = 20.0f * log10f(((float)peak + 1.0f) / 32768.0f);

        if (s_recording) {
            uint32_t w = s_write_pos;
            size_t bytes = (size_t)cnt * sizeof(int16_t);
            size_t off = w & RING_MASK;
            size_t first = AUDIO_RING_BYTES - off;
            if (first > bytes) first = bytes;
            memcpy(s_ring + off, pcm, first);
            if (bytes > first) {
                memcpy(s_ring, (uint8_t *)pcm + first, bytes - first);
            }
            __atomic_store_n(&s_write_pos, w + (uint32_t)bytes, __ATOMIC_RELEASE);
        }
    }
}

esp_err_t audio_init(void)
{
    s_ring = heap_caps_malloc(AUDIO_RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_ring) {
        ESP_LOGE(TAG, "cannot allocate %d byte ring in PSRAM - is CONFIG_SPIRAM enabled?", AUDIO_RING_BYTES);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "PSRAM ring: %d bytes (%d s at %d Hz)", AUDIO_RING_BYTES,
             AUDIO_RING_BYTES / (REC_SAMPLE_RATE * 2), REC_SAMPLE_RATE);

    BaseType_t ok = xTaskCreatePinnedToCore(audio_task, "audio", 5120, NULL, 10, NULL, 1);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void audio_start(void)
{
    if (!s_recording) {
        s_start_pos = s_write_pos;
        s_stop_pos = s_start_pos;
        s_recording = true;
    }
}

void audio_stop(void)
{
    if (s_recording) {
        s_stop_pos = s_write_pos;
        s_recording = false;
    }
}

bool     audio_is_recording(void)  { return s_recording; }
float    audio_get_dbfs(void)      { return s_dbfs; }
uint32_t audio_write_pos(void)     { return __atomic_load_n(&s_write_pos, __ATOMIC_ACQUIRE); }
uint32_t audio_start_pos(void)     { return s_start_pos; }
const uint8_t *audio_ring(void)    { return s_ring; }
uint32_t audio_adc_overflows(void) { return s_adc_ovf; }

uint32_t audio_elapsed_ms(void)
{
    uint32_t end = s_recording ? audio_write_pos() : s_stop_pos;
    return (uint32_t)(((uint64_t)(end - s_start_pos) * 1000) / (REC_SAMPLE_RATE * 2));
}
