#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "esp_netif.h"

typedef enum {
    KIOSK_NET_ETH = 0,
    KIOSK_NET_WIFI,
} kiosk_net_if_t;

/* Quan ly uu tien mang: Ethernet LAN la chinh, Wi-Fi ESP32-C6 du phong */
void kiosk_net_init(void);
void kiosk_net_set_up(kiosk_net_if_t iface, esp_netif_t *netif, bool up);
bool kiosk_net_wait(uint32_t timeout_ms);
bool kiosk_net_is_up(void);
const char *kiosk_net_active_name(void);
void kiosk_net_active_ip(char *buf, size_t len);

/* Ethernet (kiosk_eth.c) */
esp_err_t kiosk_eth_init(void);

/* Wi-Fi du phong (kiosk_wifi.c) */
esp_err_t kiosk_wifi_init(void);
int32_t kiosk_wifi_rev(void);
esp_err_t kiosk_wifi_apply(const char *ssid, const char *pass, int32_t rev);
int kiosk_wifi_rssi(void);
