#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialise Dongle-M status indication.
 *
 * Registers handlers for OpenThread role changes and IP acquisition/loss
 * events, and initialises the board RGB LED.
 *
 * Must be called after esp_event_loop_create_default().
 */
esp_err_t donglem_status_init(void);

/**
 * @brief Force or clear the fatal-fault indication.
 *
 * While fault is true the LED is solid red and normal status rendering
 * is suppressed.
 */
void donglem_status_set_fault(bool fault);

#ifdef __cplusplus
}
#endif
