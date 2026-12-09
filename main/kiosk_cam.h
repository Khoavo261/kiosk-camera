#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* OV5647 qua MIPI-CSI (cong J3) -> ISP -> HW JPEG encoder */
esp_err_t kiosk_cam_init(void);
/* Chup 1 khung hinh va nen JPEG. *jpg tro toi buffer noi bo, hop le toi lan goi tiep theo. */
esp_err_t kiosk_cam_capture_jpeg(const uint8_t **jpg, size_t *len);
