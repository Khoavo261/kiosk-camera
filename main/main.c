/*
 * Kiosk diem danh khuon mat - JC-ESP32P4-M3-DEV (GD2)
 *
 *  - ESP32-P4 + PSRAM 32MB, flash 16MB
 *  - Camera OV5647 MIPI-CSI (cong J3), I2C0 SCL=8 SDA=7
 *  - Codec ES8311 + ampli NS4150 -> doc ten bang giong noi tieng Viet (TTS tu server)
 *  - Mang: Ethernet LAN (uu tien) + Wi-Fi du phong qua ESP32-C6 (esp-hosted SDIO)
 *  - AI Server: POST anh JPEG -> /api/v1/recognize, Heartbeat -> /api/v1/devices/heartbeat
 */
#include <stdio.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "kiosk_audio.h"
#include "kiosk_board.h"
#include "kiosk_cam.h"
#include "kiosk_http.h"
#include "kiosk_net.h"

static const char *TAG = "kiosk_main";

static bool s_camera_ok;

static float pct(float v)
{
    return (v <= 1.0f) ? v * 100.0f : v;
}

static void heartbeat_task(void *arg)
{
    while (true) {
        if (kiosk_net_is_up()) {
            kiosk_heartbeat_info_t info = {.camera_ok = s_camera_ok};
            kiosk_http_heartbeat(&info);
        }
        vTaskDelay(pdMS_TO_TICKS(CONFIG_KIOSK_HEARTBEAT_INTERVAL_S * 1000));
    }
}

static void print_result(const kiosk_result_t *r)
{
    if (r->matched && r->is_real && !r->cooldown_hit) {
        ESP_LOGI(TAG, "==================================================");
        ESP_LOGI(TAG, "  [DIEM DANH %s] %s | Ma: %s | Lop: %s",
                 r->attendance_status[0] ? r->attendance_status : "OK",
                 r->full_name, r->student_code, r->class_name);
        ESP_LOGI(TAG, "  Do khop: %.1f%% | Real: %.0f%% | Server: %.0f ms",
                 pct(r->similarity), pct(r->liveness_score), r->elapsed_ms);
        ESP_LOGI(TAG, "==================================================");
        return;
    }

    const char *code;
    const char *reason;
    if (!r->is_real && r->liveness_score > 0) {
        code = "SPOOF_DETECTED";
        reason = "CANH BAO GIA MAO";
    } else if (r->cooldown_hit) {
        code = r->full_name[0] ? r->full_name : "COOLDOWN";
        reason = "DA GHI NHAN TRUOC DO";
    } else {
        code = "NO_MATCH";
        reason = "CHUA KHOP";
    }
    /* Khong spam log khi khung hinh khong co khuon mat (server tra ve similarity = 0) */
    if (r->similarity > 0 || r->liveness_score > 0) {
        ESP_LOGI(TAG, "[%s] Ly do: %s | Real: %.0f%% | Max sim: %.1f%% | Server: %.0f ms",
                 code, reason, pct(r->liveness_score), pct(r->similarity), r->elapsed_ms);
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    ESP_LOGI(TAG, "=== KHOI DONG KIOSK DIEM DANH JC-ESP32P4-M3-DEV (GD2) ===");
    ESP_LOGI(TAG, "Device ID : %s", CONFIG_KIOSK_DEVICE_ID);
    ESP_LOGI(TAG, "AI Server : %s", CONFIG_KIOSK_SERVER_URL);
    ESP_LOGI(TAG, "Firmware  : %s", kiosk_firmware_version());

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    kiosk_net_init();
    ESP_ERROR_CHECK(kiosk_board_i2c_init());

    if (kiosk_eth_init() != ESP_OK) {
        ESP_LOGW(TAG, "Khong khoi tao duoc Ethernet - chi dung Wi-Fi du phong.");
    }
    kiosk_wifi_init();
    kiosk_audio_init();

    s_camera_ok = (kiosk_cam_init() == ESP_OK);
    if (!s_camera_ok) {
        ESP_LOGW(TAG, "Chua phat hien camera OV5647 tren cong J3 (MIPI-CSI, I2C0 SCL=%d SDA=%d).",
                 CONFIG_KIOSK_I2C_SCL_GPIO, CONFIG_KIOSK_I2C_SDA_GPIO);
        ESP_LOGW(TAG, "Bo van tiep tuc chay mang & gui Heartbeat len AI Server...");
    }

    xTaskCreate(heartbeat_task, "heartbeat", 6144, NULL, 4, NULL);

    ESP_LOGI(TAG, "Dang cho ket noi mang (uu tien Ethernet LAN, du phong Wi-Fi ESP32-C6)...");
    while (!kiosk_net_wait(10000)) {
        ESP_LOGW(TAG, "Van chua co mang...");
    }

    if (!s_camera_ok) {
        while (true) {
            ESP_LOGW(TAG, "Dang cho gan camera OV5647 vao cong CSI (J3) va reset lai bo...");
            vTaskDelay(pdMS_TO_TICKS(10000));
        }
    }

    kiosk_result_t res;
    while (true) {
        if (!kiosk_net_is_up()) {
            kiosk_net_wait(5000);
            continue;
        }

        const uint8_t *jpg = NULL;
        size_t jpg_len = 0;
        int64_t t0 = esp_timer_get_time();
        if (kiosk_cam_capture_jpeg(&jpg, &jpg_len) != ESP_OK || jpg_len == 0) {
            ESP_LOGW(TAG, "Khong chup duoc khung hinh OV5647");
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        int64_t t1 = esp_timer_get_time();

        int http = 0;
        if (kiosk_http_recognize(jpg, jpg_len, &res, &http) != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        int64_t t2 = esp_timer_get_time();
        ESP_LOGI(TAG, "Thoi gian: chup %lld ms | gui+server %lld ms | JPEG %u KB",
                 (t1 - t0) / 1000, (t2 - t1) / 1000, (unsigned)(jpg_len / 1024));

        print_result(&res);

        if (res.tts_pcm_url[0]) {
            kiosk_audio_play_url(res.tts_pcm_url);
        }

        bool success = res.matched && res.is_real && !res.cooldown_hit;
        vTaskDelay(pdMS_TO_TICKS(success ? CONFIG_KIOSK_AFTER_MATCH_DELAY_MS : CONFIG_KIOSK_RECOGNIZE_INTERVAL_MS));
    }
}
