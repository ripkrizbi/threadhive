#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Configure the Dongle-M SoftAP according to persistent infrastructure
 * settings. The ESP-IDF example Wi-Fi layer must already be initialized.
 *
 * This function does not participate in Thread backbone selection.
 */
esp_err_t donglem_wifi_start_ap(void);

bool donglem_wifi_sta_enabled(void);

#ifdef __cplusplus
}
#endif
