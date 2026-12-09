#include "kiosk_net.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_eth.h"
#include "esp_log.h"

static const char *TAG = "kiosk_eth";

static esp_eth_handle_t s_eth_handle;
static esp_netif_t *s_eth_netif;

static void eth_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    uint8_t mac[6] = {0};
    switch (id) {
    case ETHERNET_EVENT_CONNECTED:
        esp_eth_ioctl(s_eth_handle, ETH_CMD_G_MAC_ADDR, mac);
        ESP_LOGI(TAG, "Ethernet Link Up (MAC %02x:%02x:%02x:%02x:%02x:%02x)",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        break;
    case ETHERNET_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "Ethernet Link Down");
        kiosk_net_set_up(KIOSK_NET_ETH, s_eth_netif, false);
        break;
    case ETHERNET_EVENT_START:
        ESP_LOGI(TAG, "Ethernet Started");
        break;
    case ETHERNET_EVENT_STOP:
        ESP_LOGI(TAG, "Ethernet Stopped");
        break;
    default:
        break;
    }
}

static void got_ip_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const ip_event_got_ip_t *e = (const ip_event_got_ip_t *)data;
    ESP_LOGI(TAG, "Ethernet Got IP: " IPSTR " | Mask: " IPSTR " | GW: " IPSTR,
             IP2STR(&e->ip_info.ip), IP2STR(&e->ip_info.netmask), IP2STR(&e->ip_info.gw));
    kiosk_net_set_up(KIOSK_NET_ETH, s_eth_netif, true);
}

esp_err_t kiosk_eth_init(void)
{
    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = CONFIG_KIOSK_ETH_PHY_ADDR;
    phy_config.reset_gpio_num = CONFIG_KIOSK_ETH_PHY_RST_GPIO;

    eth_esp32_emac_config_t emac_config = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac_config.smi_gpio.mdc_num = CONFIG_KIOSK_ETH_MDC_GPIO;
    emac_config.smi_gpio.mdio_num = CONFIG_KIOSK_ETH_MDIO_GPIO;

    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_config, &mac_config);
    /* PHY IP101 tuong thich chuan IEEE 802.3 -> dung driver generic (co ca o IDF 5.4+ va 6.x) */
    esp_eth_phy_t *phy = esp_eth_phy_new_generic(&phy_config);
    ESP_RETURN_ON_FALSE(mac && phy, ESP_FAIL, TAG, "tao MAC/PHY that bai");

    esp_eth_config_t eth_cfg = ETH_DEFAULT_CONFIG(mac, phy);
    ESP_RETURN_ON_ERROR(esp_eth_driver_install(&eth_cfg, &s_eth_handle), TAG, "esp_eth_driver_install");

    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    s_eth_netif = esp_netif_new(&netif_cfg);
    ESP_RETURN_ON_ERROR(esp_netif_attach(s_eth_netif, esp_eth_new_netif_glue(s_eth_handle)),
                        TAG, "esp_netif_attach");

    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, &eth_event_handler, NULL),
                        TAG, "register ETH_EVENT");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &got_ip_event_handler, NULL),
                        TAG, "register IP_EVENT");

    ESP_RETURN_ON_ERROR(esp_eth_start(s_eth_handle), TAG, "esp_eth_start");
    return ESP_OK;
}
