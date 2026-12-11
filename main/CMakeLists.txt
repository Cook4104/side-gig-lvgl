idf_component_register(
    SRCS "main.c" "board.c" "audio.c" "net.c" "ui.c"
    INCLUDE_DIRS "." "config"
    PRIV_REQUIRES driver esp_adc esp_lcd fatfs sdmmc esp_timer
                  esp_wifi esp_netif esp_event esp_http_server nvs_flash
)
