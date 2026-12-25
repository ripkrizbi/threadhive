/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * PWM driver for the active-high RGB LED of the SONOFF Dongle-M, adapted from
 * https://github.com/Scoobler/esp-thread-br-sonoff-donglem (Apache-2.0).
 * Inferred source revisions; parts of this file match each of them:
 *   ab01ac01b60415be3a92ef7f0273f90c04c7866f led_status.c (2026-01-20)
 *   7c79d932aafd22b77b88eafbe6b57dabb64a9103 dongle_m_led.c (2026-09-06, marked CC0-1.0)
 * Changed for ThreadHive: errors returned to the caller; no status colours or task.
 */
#include "donglem_led.h"

#include "driver/ledc.h"
#include "esp_check.h"

#define TAG "donglem_led"

#define LED_GPIO_RED    4
#define LED_GPIO_GREEN  14
#define LED_GPIO_BLUE   2

#define LEDC_MODE       LEDC_LOW_SPEED_MODE
#define LEDC_TIMER      LEDC_TIMER_0
#define LEDC_RES        LEDC_TIMER_8_BIT
#define LEDC_FREQ_HZ    5000

#define LEDC_CH_RED     LEDC_CHANNEL_0
#define LEDC_CH_GREEN   LEDC_CHANNEL_1
#define LEDC_CH_BLUE    LEDC_CHANNEL_2

static inline uint32_t led_value(uint8_t value)
{
    return value;
}

static esp_err_t set_channel(ledc_channel_t channel, uint8_t value)
{
    ESP_RETURN_ON_ERROR(
        ledc_set_duty(LEDC_MODE, channel, led_value(value)),
        TAG,
        "set duty");

    ESP_RETURN_ON_ERROR(
        ledc_update_duty(LEDC_MODE, channel),
        TAG,
        "update duty");

    return ESP_OK;
}

esp_err_t donglem_led_set_rgb(uint8_t red,
                              uint8_t green,
                              uint8_t blue)
{
    ESP_RETURN_ON_ERROR(set_channel(LEDC_CH_RED, red), TAG, "red");
    ESP_RETURN_ON_ERROR(set_channel(LEDC_CH_GREEN, green), TAG, "green");
    ESP_RETURN_ON_ERROR(set_channel(LEDC_CH_BLUE, blue), TAG, "blue");

    return ESP_OK;
}

esp_err_t donglem_led_off(void)
{
    return donglem_led_set_rgb(0, 0, 0);
}

esp_err_t donglem_led_init(void)
{
    ledc_timer_config_t timer = {
        .speed_mode       = LEDC_MODE,
        .duty_resolution  = LEDC_RES,
        .timer_num        = LEDC_TIMER,
        .freq_hz          = LEDC_FREQ_HZ,
        .clk_cfg          = LEDC_AUTO_CLK,
    };

    ESP_RETURN_ON_ERROR(
        ledc_timer_config(&timer),
        TAG,
        "timer");

    ledc_channel_config_t red = {
        .gpio_num   = LED_GPIO_RED,
        .speed_mode = LEDC_MODE,
        .channel    = LEDC_CH_RED,
        .intr_type  = LEDC_INTR_DISABLE,
        .timer_sel  = LEDC_TIMER,
        .duty       = led_value(0),
        .hpoint     = 0,
    };

    ledc_channel_config_t green = red;
    green.gpio_num = LED_GPIO_GREEN;
    green.channel = LEDC_CH_GREEN;

    ledc_channel_config_t blue = red;
    blue.gpio_num = LED_GPIO_BLUE;
    blue.channel = LEDC_CH_BLUE;

    ESP_RETURN_ON_ERROR(
        ledc_channel_config(&red),
        TAG,
        "red channel");

    ESP_RETURN_ON_ERROR(
        ledc_channel_config(&green),
        TAG,
        "green channel");

    ESP_RETURN_ON_ERROR(
        ledc_channel_config(&blue),
        TAG,
        "blue channel");

    return donglem_led_off();
}
