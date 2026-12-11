#include "esp_log.h"
#include "board.h"
#include "audio.h"
#include "net.h"
#include "ui.h"

void app_main(void)                       /* runs on core 0 */
{
    lv_display_t *disp = board_init();    /* LCD, touch, LVGL task (core 0), SD */
    ESP_ERROR_CHECK(audio_init());        /* PSRAM ring + sampling task (core 1) */
    ui_create(disp);
    ESP_ERROR_CHECK(net_start());         /* Wi-Fi + HTTP server (core 0) */
}
