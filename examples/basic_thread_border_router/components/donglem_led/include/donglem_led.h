#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t donglem_led_init(void);

esp_err_t donglem_led_set_rgb(uint8_t red,
                              uint8_t green,
                              uint8_t blue);

esp_err_t donglem_led_off(void);

#ifdef __cplusplus
}
#endif
