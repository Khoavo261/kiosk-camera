#include <string.h>
#include "kiosk_audio.h"
#include "kiosk_board.h"
#include "kiosk_http.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "kiosk_audio";

#define ES8311_ADDR     0x18
#define SAMPLE_RATE     16000
#define TTS_MAX_BYTES   (1024 * 1024) /* ~32 giay PCM 16kHz 16-bit */

static i2s_chan_handle_t s_tx_chan;
static i2c_master_dev_handle_t s_codec;
static SemaphoreHandle_t s_lock;
static bool s_ready;

static esp_err_t es8311_write(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};
    esp_err_t err = i2c_master_transmit(s_codec, buf, sizeof(buf), 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ES8311 I2C ghi reg 0x%02x that bai: %s", reg, esp_err_to_name(err));
    }
    return err;
}

/* Khoi tao ES8311 o che do slave, MCLK = 256*fs tu chan MCLK, chi dung DAC (phat loa) */
static esp_err_t es8311_setup(void)
{
    int vol = CONFIG_KIOSK_VOLUME;
    uint8_t vol_reg = (vol == 0) ? 0 : (uint8_t)((vol * 256 / 100) - 1);

    const uint8_t seq[][2] = {
        {0x01, 0x3F}, /* MCLK tu chan MCLK, bat moi clock */
        {0x02, 0x00}, /* pre_div=1, pre_multi=x1 */
        {0x03, 0x10}, /* single speed, ADC OSR */
        {0x04, 0x10}, /* DAC OSR */
        {0x05, 0x00}, /* ADC/DAC div = 1 */
        {0x06, 0x03},
        {0x07, 0x00},
        {0x08, 0xFF},
        {0x09, 0x0C}, /* SDP in: I2S, 16-bit */
        {0x0A, 0x0C}, /* SDP out: I2S, 16-bit */
        {0x0B, 0x00},
        {0x0C, 0x00},
        {0x10, 0x1F},
        {0x11, 0x7F},
        {0x0D, 0x01}, /* power up analog */
        {0x0E, 0x02},
        {0x12, 0x00}, /* power up DAC */
        {0x13, 0x10}, /* bat output HP drive */
        {0x14, 0x1A},
        {0x1C, 0x6A},
        {0x37, 0x08}, /* bypass DAC EQ */
        {0x32, vol_reg},
        {0x31, 0x00}, /* unmute */
    };

    ESP_RETURN_ON_ERROR(es8311_write(0x00, 0x1F), TAG, "reset");
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_RETURN_ON_ERROR(es8311_write(0x00, 0x00), TAG, "reset");
    ESP_RETURN_ON_ERROR(es8311_write(0x00, 0x80), TAG, "power on");
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        ESP_RETURN_ON_ERROR(es8311_write(seq[i][0], seq[i][1]), TAG, "init");
    }
    return ESP_OK;
}

esp_err_t kiosk_audio_init(void)
{
    i2c_master_bus_handle_t bus = kiosk_board_i2c_bus();
    if (!bus || i2c_master_probe(bus, ES8311_ADDR, 100) != ESP_OK) {
        ESP_LOGW(TAG, "Khong tim thay Codec ES8311 tren I2C0 (0x18) - bo qua phat loa.");
        return ESP_ERR_NOT_FOUND;
    }

    gpio_config_t pa = {
        .pin_bit_mask = 1ULL << CONFIG_KIOSK_PA_GPIO,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&pa);
    gpio_set_level(CONFIG_KIOSK_PA_GPIO, 0);

    /* I2S phai chay truoc de ES8311 co MCLK */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx_chan, NULL), TAG, "i2s_new_channel");

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = CONFIG_KIOSK_I2S_MCLK_GPIO,
            .bclk = CONFIG_KIOSK_I2S_BCLK_GPIO,
            .ws = CONFIG_KIOSK_I2S_WS_GPIO,
            .dout = CONFIG_KIOSK_I2S_DOUT_GPIO,
            .din = I2S_GPIO_UNUSED,
        },
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx_chan, &std_cfg), TAG, "i2s_channel_init_std_mode");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx_chan), TAG, "i2s_channel_enable");

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = ES8311_ADDR,
        .scl_speed_hz = 100000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &dev_cfg, &s_codec), TAG, "add ES8311");
    ESP_RETURN_ON_ERROR(es8311_setup(), TAG, "es8311_setup");

    s_lock = xSemaphoreCreateMutex();
    s_ready = true;
    ESP_LOGI(TAG, "Audio ES8311 + Amply NS4150 (GPIO %d) san sang (16kHz)!", CONFIG_KIOSK_PA_GPIO);
    return ESP_OK;
}

esp_err_t kiosk_audio_play_pcm(const uint8_t *pcm, size_t len)
{
    if (!s_ready || !pcm || len == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Neu server gui file WAV thi bo qua header 44 byte */
    if (len > 44 && memcmp(pcm, "RIFF", 4) == 0 && memcmp(pcm + 8, "WAVE", 4) == 0) {
        pcm += 44;
        len -= 44;
    }
    len &= ~(size_t)1;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    gpio_set_level(CONFIG_KIOSK_PA_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(20));

    size_t written = 0;
    esp_err_t err = i2s_channel_write(s_tx_chan, pcm, len, &written, pdMS_TO_TICKS(60000));

    /* Day them 1 doan im lang de du lieu cuoi duoc phat het truoc khi tat ampli */
    static const uint8_t silence[1024] = {0};
    size_t w2;
    i2s_channel_write(s_tx_chan, silence, sizeof(silence), &w2, pdMS_TO_TICKS(500));
    vTaskDelay(pdMS_TO_TICKS(60));
    gpio_set_level(CONFIG_KIOSK_PA_GPIO, 0);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t kiosk_audio_play_url(const char *url)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t *buf = NULL;
    size_t len = 0;
    int status = 0;
    esp_err_t err = kiosk_http_download(url, TTS_MAX_BYTES, &buf, &len, &status);
    if (err != ESP_OK || status != 200 || len < 2) {
        ESP_LOGW(TAG, "Tai TTS PCM that bai (HTTP %d, len=%d)", status, (int)len);
        heap_caps_free(buf);
        return err != ESP_OK ? err : ESP_FAIL;
    }
    err = kiosk_audio_play_pcm(buf, len);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Da phat giong noi tieng Viet ra loa (%d bytes PCM)", (int)len);
    }
    heap_caps_free(buf);
    return err;
}
