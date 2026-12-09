#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* Ket qua tra ve tu POST /api/v1/recognize */
typedef struct {
    bool matched;
    bool is_real;
    bool cooldown_hit;
    float similarity;
    float liveness_score;
    float elapsed_ms;
    char student_code[32];
    char full_name[96];
    char class_name[48];
    char attendance_status[48];
    char led_color[16];
    char tts_pcm_url[256];
} kiosk_result_t;

typedef struct {
    bool camera_ok;
} kiosk_heartbeat_info_t;

const char *kiosk_firmware_version(void);

/* Gui anh JPEG len AI Server de nhan dien khuon mat + chong gia mao */
esp_err_t kiosk_http_recognize(const uint8_t *jpg, size_t len, kiosk_result_t *res, int *http_status);

/* Bao song cho server; nhan cau hinh Wi-Fi moi tu Web Dashboard neu co */
esp_err_t kiosk_http_heartbeat(const kiosk_heartbeat_info_t *info);

/* Tai noi dung URL (tuong doi theo server hoac tuyet doi) vao buffer PSRAM. Nguoi goi heap_caps_free(*out). */
esp_err_t kiosk_http_download(const char *url, size_t max_len, uint8_t **out, size_t *out_len, int *http_status);
