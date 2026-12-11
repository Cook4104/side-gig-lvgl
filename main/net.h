#pragma once
#include <stdbool.h>
#include "esp_err.h"

/* Wi-Fi (hotspot or LAN) + HTTP server. Everything here runs on core 0. */
esp_err_t   net_start(void);
const char *net_info(void);        /* "AP ESP32-Recorder  192.168.4.1" / "STA 192.168.1.50" */
bool        net_client_active(void); /* laptop talked to us in the last 3 s */
