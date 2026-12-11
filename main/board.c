#include <stdio.h>
#include <stdbool.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "driver/sdspi_host.h"
#include "sdmmc_cmd.h"
#include "esp_vfs_fat.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_touch_xpt2046.h"
#include "esp_lvgl_port.h"

#include "app_config.h"
#include "board.h"

/* The config headers have no include guards and touch_config.h re-defines
 * TARGETHOST (SPI3_HOST): capture each value right after its headers. */
#include "spi_config.h"      /* PIN_CLK/MOSI/MISO, TARGETHOST = SPI2_HOST */
#include "lcd_config.h"      /* PIN_CS/DC/RST, PCLK                       */
#include "sdcard_config.h"   /* SDCARD_CS, SDCARD_MAXFRQ_KHZ              */
static const spi_host_device_t SHARED_HOST = TARGETHOST;
#undef TARGETHOST

#include "touch_config.h"    /* TOUCH_PIN_*, TARGETHOST = SPI3_HOST       */
static const spi_host_device_t TOUCH_HOST = TARGETHOST;
#undef TARGETHOST

static const char *TAG = "board";
static bool s_sd_ok;

static esp_err_t mount_sd(void)
{
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SHARED_HOST;
    host.max_freq_khz = SDCARD_MAXFRQ_KHZ;   /* text only, so even 400 kHz is fine */

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = SDCARD_CS;
    slot.host_id = SHARED_HOST;

    const esp_vfs_fat_sdmmc_mount_config_t mc = {
        .format_if_mount_failed = false,
        .max_files = 3,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_card_t *card;
    return esp_vfs_fat_sdspi_mount(MOUNT_POINT, &host, &slot, &mc, &card);
}

lv_display_t *board_init(void)
{
    /* ---- shared SPI2 bus (LCD + SD) ---- */
    const spi_bus_config_t bus = {
        .sclk_io_num = PIN_CLK,
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = PIN_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_H_RES * LCD_BUF_LINES * sizeof(uint16_t) + 8,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SHARED_HOST, &bus, SPI_DMA_CH_AUTO));

    /* ---- ILI9341 ---- */
    esp_lcd_panel_io_handle_t io = NULL;
    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num = PIN_DC,
        .cs_gpio_num = PIN_CS,
        .pclk_hz = (PCLK),
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SHARED_HOST, &io_cfg, &io));

    esp_lcd_panel_handle_t panel = NULL;
    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_ili9341(io, &panel_cfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, LCD_INVERT_COLOR));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

    /* ---- XPT2046 on its own bus (SPI3) ---- */
    const spi_bus_config_t tbus = {
        .sclk_io_num = TOUCH_PIN_CLK,
        .mosi_io_num = TOUCH_PIN_MOSI,
        .miso_io_num = TOUCH_PIN_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 32,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(TOUCH_HOST, &tbus, SPI_DMA_DISABLED));

    esp_lcd_panel_io_handle_t tio = NULL;
    esp_lcd_panel_io_spi_config_t tio_cfg = ESP_LCD_TOUCH_IO_SPI_XPT2046_CONFIG(TOUCH_PIN_CS);
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)TOUCH_HOST, &tio_cfg, &tio));

    esp_lcd_touch_handle_t tp = NULL;
    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = LCD_H_RES,
        .y_max = LCD_V_RES,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = GPIO_NUM_NC,   /* no INT pin in touch_config.h -> polled */
        .flags = { .swap_xy = TOUCH_SWAP_XY, .mirror_x = TOUCH_MIRROR_X, .mirror_y = TOUCH_MIRROR_Y },
    };
    ESP_ERROR_CHECK(esp_lcd_touch_new_spi_xpt2046(tio, &tp_cfg, &tp));

    /* ---- LVGL 9: UI task pinned to core 0 ---- */
    lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    lvgl_cfg.task_affinity = 0;
    lvgl_cfg.task_stack = 8192;
    ESP_ERROR_CHECK(lvgl_port_init(&lvgl_cfg));

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = io,
        .panel_handle = panel,
        .buffer_size = LCD_H_RES * LCD_BUF_LINES,
        .double_buffer = true,
        .hres = LCD_H_RES,
        .vres = LCD_V_RES,
        .monochrome = false,
        .rotation = { .swap_xy = LCD_SWAP_XY, .mirror_x = LCD_MIRROR_X, .mirror_y = LCD_MIRROR_Y },
        .flags = { .buff_dma = true, .swap_bytes = true },
    };
    lv_display_t *disp = lvgl_port_add_disp(&disp_cfg);

    const lvgl_port_touch_cfg_t touch_cfg = { .disp = disp, .handle = tp };
    lvgl_port_add_touch(&touch_cfg);

    /* ---- SD card (transcript text only) ---- */
    esp_err_t err = mount_sd();
    s_sd_ok = (err == ESP_OK);
    if (!s_sd_ok) {
        ESP_LOGW(TAG, "SD mount failed (%s) - transcripts will only be shown, not saved", esp_err_to_name(err));
    }
    return disp;
}

bool board_sd_ok(void) { return s_sd_ok; }

void board_append_text(const char *text)
{
    if (!s_sd_ok) {
        return;
    }
    FILE *f = fopen(TRANSCRIPT_FILE, "a");
    if (!f) {
        ESP_LOGW(TAG, "cannot open %s", TRANSCRIPT_FILE);
        return;
    }
    int s = (int)(esp_timer_get_time() / 1000000);
    fprintf(f, "[%02d:%02d:%02d] %s\n", s / 3600, (s / 60) % 60, s % 60, text);
    fclose(f);
}
