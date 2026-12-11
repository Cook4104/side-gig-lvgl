#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "nvs_flash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "audio.h"
#include "board.h"
#include "net.h"
#include "ui.h"

static const char *TAG = "net";

static char s_info[64] = "Starting Wi-Fi...";
static volatile int64_t s_last_client_us;
static uint32_t s_stream_overruns;

#if WIFI_USE_STA
static EventGroupHandle_t s_evt;
static int s_retry;
#define BIT_GOT_IP BIT0
#define BIT_FAIL BIT1
#endif

const char *net_info(void) { return s_info; }

bool net_client_active(void) {
  return (esp_timer_get_time() - s_last_client_us) < 3000000;
}

static void touch_client(void) { s_last_client_us = esp_timer_get_time(); }

/* ------------------------------------------------------------------ Wi-Fi */

#if WIFI_USE_STA
static void wifi_event_cb(void *arg, esp_event_base_t base, int32_t id,
                          void *data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    if (s_retry < WIFI_STA_RETRIES) {
      s_retry++;
      esp_wifi_connect();
    } else {
      xEventGroupSetBits(s_evt, BIT_FAIL);
    }
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
    snprintf(s_info, sizeof(s_info), "STA " IPSTR, IP2STR(&e->ip_info.ip));
    s_retry = 0;
    xEventGroupSetBits(s_evt, BIT_GOT_IP);
  }
}
#endif

static void start_ap(void) {
  wifi_config_t ap = {0};
  strlcpy((char *)ap.ap.ssid, WIFI_AP_SSID, sizeof(ap.ap.ssid));
  ap.ap.ssid_len = strlen(WIFI_AP_SSID);
  strlcpy((char *)ap.ap.password, WIFI_AP_PASS, sizeof(ap.ap.password));
  ap.ap.channel = WIFI_AP_CHANNEL;
  ap.ap.max_connection = 3;
  ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
  ESP_ERROR_CHECK(esp_wifi_start());
  snprintf(s_info, sizeof(s_info), "AP %s  %s", WIFI_AP_SSID, WIFI_AP_IP_STR);
}

static void wifi_start(void) {
  esp_err_t e = nvs_flash_init();
  if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    e = nvs_flash_init();
  }
  ESP_ERROR_CHECK(e);
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  esp_netif_create_default_wifi_ap();
#if WIFI_USE_STA
  esp_netif_create_default_wifi_sta();
#endif
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&cfg));

#if WIFI_USE_STA
  s_evt = xEventGroupCreate();
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             wifi_event_cb, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                             wifi_event_cb, NULL));
  wifi_config_t sta = {0};
  strlcpy((char *)sta.sta.ssid, WIFI_STA_SSID, sizeof(sta.sta.ssid));
  strlcpy((char *)sta.sta.password, WIFI_STA_PASS, sizeof(sta.sta.password));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
  ESP_ERROR_CHECK(esp_wifi_start());
  snprintf(s_info, sizeof(s_info), "Joining %s...", WIFI_STA_SSID);
  EventBits_t bits = xEventGroupWaitBits(s_evt, BIT_GOT_IP | BIT_FAIL, pdFALSE,
                                         pdFALSE, pdMS_TO_TICKS(20000));
  if (!(bits & BIT_GOT_IP)) {
    ESP_LOGW(TAG, "LAN connect failed, falling back to hotspot");
    esp_wifi_stop();
    start_ap();
  }
#else
  start_ap();
#endif
  esp_wifi_set_ps(WIFI_PS_NONE); /* lower latency, steadier throughput */
  ESP_LOGI(TAG, "%s", s_info);
}

/* ------------------------------------------------------------ HTTP server */

/* GET /status -> JSON. The laptop polls this to see when a take starts. */
static esp_err_t status_get(httpd_req_t *req) {
  touch_client();
  char json[224];
  snprintf(json, sizeof(json),
           "{\"recording\":%s,\"rate\":%d,\"bits\":16,\"channels\":1,"
           "\"start_pos\":%u,\"write_pos\":%u,\"ring_bytes\":%d,"
           "\"stream_overruns\":%u,\"adc_overflows\":%u}",
           audio_is_recording() ? "true" : "false", REC_SAMPLE_RATE,
           (unsigned)audio_start_pos(), (unsigned)audio_write_pos(),
           AUDIO_RING_BYTES, (unsigned)s_stream_overruns,
           (unsigned)audio_adc_overflows());
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

/* GET /audio?pos=N&max=M -> raw PCM s16le mono, up to M bytes starting at byte
 * position N. Headers: X-Next-Pos (use as the next pos), X-Recording (1/0).
 * Cursor based, so the single-threaded HTTP server is never blocked by a long
 * stream. */
static esp_err_t audio_get(httpd_req_t *req) {
  touch_client();

  uint32_t pos = audio_start_pos();
  uint32_t max = AUDIO_HTTP_MAX_CHUNK;
  char q[64], v[16];
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
    if (httpd_query_key_value(q, "pos", v, sizeof(v)) == ESP_OK)
      pos = strtoul(v, NULL, 10);
    if (httpd_query_key_value(q, "max", v, sizeof(v)) == ESP_OK)
      max = strtoul(v, NULL, 10);
  }
  if (max > AUDIO_HTTP_MAX_CHUNK)
    max = AUDIO_HTTP_MAX_CHUNK;
  pos &= ~1u;

  uint32_t w = audio_write_pos();
  int32_t d = (int32_t)(w - pos);
  if (d < 0) { /* stale cursor (e.g. ESP32 rebooted) */
    pos = w;
    d = 0;
  } else if ((uint32_t)d >
             AUDIO_RING_BYTES - AUDIO_GUARD_BYTES) { /* client fell behind */
    s_stream_overruns++;
    pos = w - 65536;
    d = 65536;
  }
  uint32_t n = (uint32_t)d;
  if (n > max)
    n = max;
  n &= ~1u;

  char next[16], over[16];
  snprintf(next, sizeof(next), "%u", (unsigned)(pos + n));
  snprintf(over, sizeof(over), "%u", (unsigned)s_stream_overruns);
  httpd_resp_set_type(req, "application/octet-stream");
  httpd_resp_set_hdr(req, "X-Next-Pos", next);
  httpd_resp_set_hdr(req, "X-Recording", audio_is_recording() ? "1" : "0");
  httpd_resp_set_hdr(req, "X-Overrun", over);

  if (n == 0) {
    return httpd_resp_send(req, NULL, 0);
  }
  const uint8_t *ring = audio_ring();
  uint32_t off = pos & (AUDIO_RING_BYTES - 1);
  uint32_t first = AUDIO_RING_BYTES - off;
  if (first > n)
    first = n;
  httpd_resp_send_chunk(req, (const char *)ring + off, first);
  if (n > first) {
    httpd_resp_send_chunk(req, (const char *)ring, n - first);
  }
  return httpd_resp_send_chunk(req, NULL, 0);
}

/* POST /transcript (text/plain, UTF-8/ASCII) -> shown on screen and appended to
 * SD. */
static esp_err_t transcript_post(httpd_req_t *req) {
  touch_client();
  size_t len = req->content_len;
  if (len == 0 || len > 1023) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "body must be 1..1023 bytes");
  }
  char buf[1024];
  size_t got = 0;
  while (got < len) {
    int r = httpd_req_recv(req, buf + got, len - got);
    if (r == HTTPD_SOCK_ERR_TIMEOUT)
      continue;
    if (r <= 0)
      return ESP_FAIL;
    got += (size_t)r;
  }
  buf[len] = '\0';
  ESP_LOGI(TAG, "transcript: %s", buf);
  board_append_text(buf);
  ui_add_transcript(buf);
  return httpd_resp_sendstr(req, "ok");
}

/* POST /partial (text/plain) -> live text on screen, replaces the previous live
 * line. Not saved. */
static esp_err_t partial_post(httpd_req_t *req) {
  touch_client();
  size_t len = req->content_len;
  if (len > 1023) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "body must be <= 1023 bytes");
  }
  char buf[1024];
  size_t got = 0;
  while (got < len) {
    int r = httpd_req_recv(req, buf + got, len - got);
    if (r == HTTPD_SOCK_ERR_TIMEOUT)
      continue;
    if (r <= 0)
      return ESP_FAIL;
    got += (size_t)r;
  }
  buf[len] = '\0';
  ui_set_partial(buf);
  return httpd_resp_sendstr(req, "ok");
}

static esp_err_t rec_start_post(httpd_req_t *req) {
  touch_client();
  audio_start();
  return httpd_resp_sendstr(req, "ok");
}

static esp_err_t rec_stop_post(httpd_req_t *req) {
  touch_client();
  audio_stop();
  return httpd_resp_sendstr(req, "ok");
}

static void server_start(void) {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.core_id = 0; /* HTTP server on core 0 */
  cfg.stack_size = 8192;
  cfg.max_uri_handlers = 8;
  cfg.lru_purge_enable = true;
  cfg.recv_wait_timeout = 5;
  cfg.send_wait_timeout = 5;

  httpd_handle_t server = NULL;
  ESP_ERROR_CHECK(httpd_start(&server, &cfg));

  const httpd_uri_t uris[] = {
      {.uri = "/status", .method = HTTP_GET, .handler = status_get},
      {.uri = "/audio", .method = HTTP_GET, .handler = audio_get},
      {.uri = "/transcript", .method = HTTP_POST, .handler = transcript_post},
      {.uri = "/partial", .method = HTTP_POST, .handler = partial_post},
      {.uri = "/record/start", .method = HTTP_POST, .handler = rec_start_post},
      {.uri = "/record/stop", .method = HTTP_POST, .handler = rec_stop_post},
  };
  for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &uris[i]));
  }
}

esp_err_t net_start(void) {
  wifi_start();
  server_start();
  return ESP_OK;
}
