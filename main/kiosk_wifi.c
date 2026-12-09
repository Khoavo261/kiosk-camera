#include <string.h>
#include "kiosk_net.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "nvs.h"

static const char *TAG = "kiosk_wifi";
#define NVS_NS "kiosk_wifi"

static esp_netif_t *s_sta_netif;
static char s_ssid[33];
static char s_pass[65];
static int32_t s_rev;
static bool s_started;

static void load_config(void)
{
    nvs_handle_t h;
    strlcpy(s_ssid, CONFIG_KIOSK_WIFI_DEFAULT_SSID, sizeof(s_ssid));
    strlcpy(s_pass, CONFIG_KIOSK_WIFI_DEFAULT_PASSWORD, sizeof(s_pass));
    s_rev = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(s_ssid);
        if (nvs_get_str(h, "ssid", s_ssid, &n) == ESP_OK) {
            n = sizeof(s_pass);
            if (nvs_get_str(h, "pass", s_pass, &n) != ESP_OK) {
                s_pass[0] = '\0';
            }
        }
        nvs_get_i32(h, "rev", &s_rev);
        nvs_close(h);
    }
}

static esp_err_t save_config(void)
{
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NS, NVS_READWRITE, &h), TAG, "nvs_open");
    nvs_set_str(h, "ssid", s_ssid);
    nvs_set_str(h, "pass", s_pass);
    nvs_set_i32(h, "rev", s_rev);
    esp_err_t err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static esp_err_t apply_to_driver(void)
{
    wifi_config_t wifi_cfg = {0};
    strlcpy((char *)wifi_cfg.sta.ssid, s_ssid, sizeof(wifi_cfg.sta.ssid));
    strlcpy((char *)wifi_cfg.sta.password, s_pass, sizeof(wifi_cfg.sta.password));
    wifi_cfg.sta.threshold.authmode = s_pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    return esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_ssid[0]) {
            ESP_LOGI(TAG, "Wi-Fi du phong (ESP32-C6) dang ket noi toi SSID: %s", s_ssid);
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = (const wifi_event_sta_disconnected_t *)data;
        kiosk_net_set_up(KIOSK_NET_WIFI, s_sta_netif, false);
        if (s_ssid[0]) {
            ESP_LOGW(TAG, "Mat ket noi Wi-Fi '%s' (reason=%d, rssi=%d) - tu dong ket noi lai...",
                     s_ssid, d ? d->reason : -1, d ? d->rssi : 0);
            esp_wifi_connect();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = (const ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "Wi-Fi du phong '%s' Got IP: " IPSTR " | GW: " IPSTR,
                 s_ssid, IP2STR(&e->ip_info.ip), IP2STR(&e->ip_info.gw));
        kiosk_net_set_up(KIOSK_NET_WIFI, s_sta_netif, true);
    }
}

esp_err_t kiosk_wifi_init(void)
{
    load_config();
    ESP_LOGI(TAG, "Nap cau hinh Wi-Fi du phong: SSID='%s' (rev=%ld)", s_ssid, (long)s_rev);

    s_sta_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Khoi tao Wi-Fi ESP32-C6 that bai: %s", esp_err_to_name(err));
        return err;
    }
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL),
                        TAG, "register WIFI_EVENT");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL),
                        TAG, "register IP_EVENT");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "esp_wifi_set_mode");

    if (!s_ssid[0]) {
        ESP_LOGW(TAG, "Chua co SSID Wi-Fi du phong. Hay them Wi-Fi tren Web Dashboard (Tab 3).");
    }
    ESP_RETURN_ON_ERROR(apply_to_driver(), TAG, "esp_wifi_set_config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "esp_wifi_start");
    s_started = true;
    return ESP_OK;
}

int32_t kiosk_wifi_rev(void)
{
    return s_rev;
}

/* Goi tu Heartbeat khi Web Dashboard gui cau hinh Wi-Fi moi (wifi_rev tang) */
esp_err_t kiosk_wifi_apply(const char *ssid, const char *pass, int32_t rev)
{
    if (!ssid || rev <= s_rev) {
        return ESP_OK;
    }
    ESP_LOGI(TAG, "Nhan cau hinh Wi-Fi moi tu Web Dashboard: SSID='%s' (rev %ld -> %ld)",
             ssid, (long)s_rev, (long)rev);
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    strlcpy(s_pass, pass ? pass : "", sizeof(s_pass));
    s_rev = rev;
    save_config();

    if (!s_started) {
        return ESP_OK;
    }
    esp_wifi_disconnect();
    ESP_RETURN_ON_ERROR(apply_to_driver(), TAG, "esp_wifi_set_config");
    ESP_LOGI(TAG, "Ap dung Wi-Fi moi tu Web Dashboard: SSID='%s' (rev=%ld)", s_ssid, (long)s_rev);
    return esp_wifi_connect();
}

int kiosk_wifi_rssi(void)
{
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        return ap.rssi;
    }
    return 0;
}
