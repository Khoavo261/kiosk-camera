#pragma once
#include "esp_err.h"
#include "driver/i2c_master.h"

/* Bus I2C0 dung chung cho camera OV5647 (SCCB) va codec ES8311 */
esp_err_t kiosk_board_i2c_init(void);
i2c_master_bus_handle_t kiosk_board_i2c_bus(void);
