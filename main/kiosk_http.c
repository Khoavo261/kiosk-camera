#include <stdio.h>
#include <string.h>
#include "kiosk_http.h"
#include "kiosk_net.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "kiosk_http";

#define RESP_MAX_BYTES (16 * 1024)

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    size_t max;
    bool overflow;
} body_t;

static esp_http_client_handle_t s_rec_client;

const char *kiosk_firmware_version(void)
{
    return esp_app_get_description()->version;
}

static void body_reset(body_t *b)
{
    b->len = 0;
    b->overflow = false;
}

static void body_free(body_t *b)
{
    heap_caps_free(b->buf);
    memset(b, 0, sizeof(*b));
}

static void body_append(body_t *b, const void *data, size_t n)
{
    if (b->len + n + 1 > b->max) {
        b->overflow = true;
        return;
    }
    if (b->len + n + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap : 4096;
        while (ncap < b->len + n + 1) {
            ncap *= 2;
        }
        if (ncap > b->max) {
            ncap = b->max;
        }
        uint8_t *p = heap_caps_realloc(b->buf, ncap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) {
            b->overflow = true;
            return;
        }
        b->buf = p;
        b->cap = ncap;
    }
    memcpy(b->buf + b->len, data, n);
    b->len += n;
    b->buf[b->len] = '\0';
}

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->user_data && evt->data_len > 0) {
        body_append((body_t *)evt->user_data, evt->data, evt->data_len);
    }
    return ESP_OK;
}

static void build_url(const char *path, char *out, size_t len)
{
    if (strncmp(path, "http://", 7) == 0 || strncmp(path, "https://", 8) == 0) {
        strlcpy(out, path, len);
    } else {
        snprintf(out, len, "%s%s%s", CONFIG_KIOSK_SERVER_URL, path[0] == '/' ? "" : "/", path);
    }
}

/* ---------- JSON helpers ---------- */

static bool j_bool(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsTrue(v) || (cJSON_IsNumber(v) && v->valuedouble != 0);
}

static float j_num(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? (float)v->valuedouble : 0.0f;
}

static void j_str(const cJSON *o, const char *k, char *out, size_t len)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    out[0] = '\0';
    if (cJSON_IsString(v) && v->valuestring) {
        strlcpy(out, v->valuestring, len);
    }
}

/* ---------- POST /api/v1/recognize ---------- */

esp_err_t kiosk_http_recognize(const uint8_t *jpg, size_t len, kiosk_result_t *res, int *http_status)
{
    static body_t body = {.max = RESP_MAX_BYTES};
    char url[256];
    snprintf(url, sizeof(url), "%s/api/v1/recognize?device_id=%s&firmware_version=%s",
             CONFIG_KIOSK_SERVER_URL, CONFIG_KIOSK_DEVICE_ID, kiosk_firmware_version());

    if (!s_rec_client) {
        esp_http_client_config_t cfg = {
            .url = url,
            .method = HTTP_METHOD_POST,
            .timeout_ms = 15000,
            .keep_alive_enable = true,
            .event_handler = http_event_handler,
            .buffer_size = 4096,
            .buffer_size_tx = 2048,
        };
        s_rec_client = esp_http_client_init(&cfg);
        if (!s_rec_client) {
            return ESP_ERR_NO_MEM;
        }
    } else {
        esp_http_client_set_url(s_rec_client, url);
        esp_http_client_set_method(s_rec_client, HTTP_METHOD_POST);
    }

    body_reset(&body);
    esp_http_client_set_user_data(s_rec_client, &body);
    esp_http_client_set_header(s_rec_client, "Content-Type", "image/jpeg");
    esp_http_client_set_header(s_rec_client, "Connection", "keep-alive");
    esp_http_client_set_post_field(s_rec_client, (const char *)jpg, (int)len);

    esp_err_t err = esp_http_client_perform(s_rec_client);
    int status = esp_http_client_get_status_code(s_rec_client);
    if (http_status) {
        *http_status = status;
    }
    if (err != ESP_OK || status != 200) {
        ESP_LOGW(TAG, "POST /recognize that bai (err=%s, http=%d) - reset socket", esp_err_to_name(err), status);
        esp_http_client_cleanup(s_rec_client);
        s_rec_client = NULL;
        return err != ESP_OK ? err : ESP_FAIL;
    }
    if (body.overflow || body.len == 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    cJSON *root = cJSON_ParseWithLength((const char *)body.buf, body.len);
    if (!root) {
        ESP_LOGW(TAG, "Phan hoi /recognize khong phai JSON: %.120s", (const char *)body.buf);
        return ESP_ERR_INVALID_RESPONSE;
    }
    memset(res, 0, sizeof(*res));
    res->matched = j_bool(root, "matched");
    res->is_real = j_bool(root, "is_real");
    res->cooldown_hit = j_bool(root, "cooldown_hit");
    res->similarity = j_num(root, "similarity");
    res->liveness_score = j_num(root, "liveness_score");
    res->elapsed_ms = j_num(root, "elapsed_ms");
    j_str(root, "student_code", res->student_code, sizeof(res->student_code));
    j_str(root, "full_name", res->full_name, sizeof(res->full_name));
    j_str(root, "class_name", res->class_name, sizeof(res->class_name));
    j_str(root, "attendance_status", res->attendance_status, sizeof(res->attendance_status));
    j_str(root, "led_color", res->led_color, sizeof(res->led_color));
    j_str(root, "tts_pcm_url", res->tts_pcm_url, sizeof(res->tts_pcm_url));
    cJSON_Delete(root);
    return ESP_OK;
}

/* ---------- Heartbeat ---------- */

esp_err_t kiosk_http_heartbeat(const kiosk_heartbeat_info_t *info)
{
    body_t body = {.max = RESP_MAX_BYTES};
    char url[256];
    snprintf(url, sizeof(url), "%s/api/v1/devices/heartbeat?device_id=%s&firmware_version=%s",
             CONFIG_KIOSK_SERVER_URL, CONFIG_KIOSK_DEVICE_ID, kiosk_firmware_version());

    esp_http_client_config_t cfg = {
        .url = url,
#if CONFIG_KIOSK_HEARTBEAT_USE_GET
        .method = HTTP_METHOD_GET,
#else
        .method = HTTP_METHOD_POST,
#endif
        .timeout_ms = 8000,
        .event_handler = http_event_handler,
        .user_data = &body,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return ESP_ERR_NO_MEM;
    }

#if !CONFIG_KIOSK_HEARTBEAT_USE_GET
    char ip[16];
    kiosk_net_active_ip(ip, sizeof(ip));
    char payload[320];
    snprintf(payload, sizeof(payload),
             "{\"device_id\":\"%s\",\"firmware_version\":\"%s\",\"ip\":\"%s\",\"network\":\"%s\","
             "\"wifi_rssi\":%d,\"wifi_rev\":%ld,\"camera_ok\":%s,\"uptime_s\":%lld,\"free_psram\":%u}",
             CONFIG_KIOSK_DEVICE_ID, kiosk_firmware_version(), ip, kiosk_net_active_name(),
             kiosk_wifi_rssi(), (long)kiosk_wifi_rev(), info && info->camera_ok ? "true" : "false",
             esp_timer_get_time() / 1000000LL,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    esp_http_client_set_header(c, "Content-Type", "application/json");
    esp_http_client_set_post_field(c, payload, (int)strlen(payload));
#endif

    esp_err_t err = esp_http_client_perform(c);
    int status = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);

    if (err != ESP_OK || status < 200 || status >= 300) {
        ESP_LOGW(TAG, "Heartbeat failed: %s (HTTP %d)", esp_err_to_name(err), status);
        body_free(&body);
        return err != ESP_OK ? err : ESP_FAIL;
    }
    ESP_LOGI(TAG, "Heartbeat OK (HTTP %d)", status);

    /* Server co the gui kem cau hinh Wi-Fi du phong moi (Web Dashboard - Tab 3) */
    if (body.len > 0) {
        cJSON *root = cJSON_ParseWithLength((const char *)body.buf, body.len);
        if (root) {
            const cJSON *rev = cJSON_GetObjectItemCaseSensitive(root, "wifi_rev");
            const cJSON *ssid = cJSON_GetObjectItemCaseSensitive(root, "wifi_ssid");
            const cJSON *pass = cJSON_GetObjectItemCaseSensitive(root, "wifi_password");
            if (cJSON_IsNumber(rev) && cJSON_IsString(ssid) && ssid->valuestring[0]) {
                kiosk_wifi_apply(ssid->valuestring,
                                 cJSON_IsString(pass) ? pass->valuestring : "",
                                 (int32_t)rev->valuedouble);
            }
            cJSON_Delete(root);
        }
    }
    body_free(&body);
    return ESP_OK;
}

/* ---------- Download (TTS PCM) ---------- */

esp_err_t kiosk_http_download(const char *path, size_t max_len, uint8_t **out, size_t *out_len, int *http_status)
{
    body_t body = {.max = max_len + 1};
    char url[384];
    build_url(path, url, sizeof(url));
    *out = NULL;
    *out_len = 0;

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 15000,
        .event_handler = http_event_handler,
        .user_data = &body,
        .buffer_size = 4096,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = esp_http_client_perform(c);
    if (http_status) {
        *http_status = esp_http_client_get_status_code(c);
    }
    esp_http_client_cleanup(c);

    if (err != ESP_OK || body.overflow) {
        body_free(&body);
        return err != ESP_OK ? err : ESP_ERR_INVALID_SIZE;
    }
    *out = body.buf;
    *out_len = body.len;
    return ESP_OK;
}
