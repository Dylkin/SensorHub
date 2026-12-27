#pragma once

#include <stdint.h>

#include "lvgl.h"
#include "esp_lvgl_port.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Create the BLE scanner screen and its periodic UI update task. */
void gui_init(void);

/** User-selected data transmission period in minutes (default: 1). */
uint32_t gui_get_data_send_interval_min(void);

#ifdef __cplusplus
}
#endif
