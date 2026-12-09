#include "kiosk_board.h"
#include "esp_check.h"

static const char *TAG = "kiosk_board";
static i2c_master_bus_handle_t s_i2c_bus;

esp_err_t kiosk_board_i2c_init(void)
{
    if (s_i2c_bus) {
        return ESP_OK;
    }
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = CONFIG_KIOSK_I2C_SDA_GPIO,
        .scl_io_num = CONFIG_KIOSK_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_i2c_bus), TAG, "i2c_new_master_bus");
    return ESP_OK;
}

i2c_master_bus_handle_t kiosk_board_i2c_bus(void)
{
    return s_i2c_bus;
}
