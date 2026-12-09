#include <stdio.h>
#include "kiosk_net.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_log.h"

static const char *TAG = "kiosk_net";

#define BIT_ETH  BIT0
#define BIT_WIFI BIT1

static EventGroupHandle_t s_evt;
static esp_netif_t *s_netif[2];
static int s_active = -1;

static void select_route(void)
{
    EventBits_t b = xEventGroupGetBits(s_evt);
    int want = (b & BIT_ETH) ? KIOSK_NET_ETH : (b & BIT_WIFI) ? KIOSK_NET_WIFI : -1;
    if (want == s_active) {
        return;
    }
    if (want == KIOSK_NET_ETH) {
        esp_netif_set_default_netif(s_netif[KIOSK_NET_ETH]);
        ESP_LOGI(TAG, ">>> DANG SU DUNG MANG CHINH: ETHERNET LAN <<<");
    } else if (want == KIOSK_NET_WIFI) {
        esp_netif_set_default_netif(s_netif[KIOSK_NET_WIFI]);
        ESP_LOGW(TAG, ">>> MAT LAN -> TU DONG CHUYEN SANG WI-FI DU PHONG (ESP32-C6) <<<");
    } else {
        ESP_LOGW(TAG, "Mat ca Ethernet LAN lan Wi-Fi du phong!");
    }
    s_active = want;
}

void kiosk_net_init(void)
{
    if (!s_evt) {
        s_evt = xEventGroupCreate();
    }
}

void kiosk_net_set_up(kiosk_net_if_t iface, esp_netif_t *netif, bool up)
{
    EventBits_t bit = (iface == KIOSK_NET_ETH) ? BIT_ETH : BIT_WIFI;
    if (netif) {
        s_netif[iface] = netif;
    }
    if (up) {
        xEventGroupSetBits(s_evt, bit);
    } else {
        xEventGroupClearBits(s_evt, bit);
    }
    select_route();
}

bool kiosk_net_wait(uint32_t timeout_ms)
{
    EventBits_t b = xEventGroupWaitBits(s_evt, BIT_ETH | BIT_WIFI, pdFALSE, pdFALSE,
                                        pdMS_TO_TICKS(timeout_ms));
    return (b & (BIT_ETH | BIT_WIFI)) != 0;
}

bool kiosk_net_is_up(void)
{
    return (xEventGroupGetBits(s_evt) & (BIT_ETH | BIT_WIFI)) != 0;
}

const char *kiosk_net_active_name(void)
{
    switch (s_active) {
    case KIOSK_NET_ETH:  return "ethernet";
    case KIOSK_NET_WIFI: return "wifi";
    default:             return "none";
    }
}

void kiosk_net_active_ip(char *buf, size_t len)
{
    esp_netif_ip_info_t ip = {0};
    if (s_active >= 0 && s_netif[s_active] &&
        esp_netif_get_ip_info(s_netif[s_active], &ip) == ESP_OK) {
        snprintf(buf, len, IPSTR, IP2STR(&ip.ip));
    } else {
        snprintf(buf, len, "0.0.0.0");
    }
}
