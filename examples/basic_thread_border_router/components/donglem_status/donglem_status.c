#include "donglem_status.h"

#include <stdbool.h>
#include <stdint.h>

#include "donglem_led.h"

#include "esp_check.h"
#include "esp_event.h"
#include "esp_eth.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_openthread_types.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"

#include "openthread/thread.h"

#define TAG "donglem_status"

#define BLINK_PERIOD_MS 500

typedef struct {
    bool eth_ip;
    bool wifi_ip;
    bool fault;
    bool blink_on;
    otDeviceRole thread_role;
} donglem_status_state_t;

static donglem_status_state_t s_state = {
    .eth_ip = false,
    .wifi_ip = false,
    .fault = false,
    .blink_on = true,
    .thread_role = OT_DEVICE_ROLE_DISABLED,
};

static SemaphoreHandle_t s_lock;
static TimerHandle_t s_blink_timer;
static bool s_initialized;

static bool thread_is_attached(otDeviceRole role)
{
    return role == OT_DEVICE_ROLE_CHILD ||
           role == OT_DEVICE_ROLE_ROUTER ||
           role == OT_DEVICE_ROLE_LEADER;
}

static const char *role_to_string(otDeviceRole role)
{
    switch (role) {
    case OT_DEVICE_ROLE_DISABLED:
        return "disabled";
    case OT_DEVICE_ROLE_DETACHED:
        return "detached";
    case OT_DEVICE_ROLE_CHILD:
        return "child";
    case OT_DEVICE_ROLE_ROUTER:
        return "router";
    case OT_DEVICE_ROLE_LEADER:
        return "leader";
    default:
        return "unknown";
    }
}

/*
 * LED semantics
 *
 * fault                         red
 * Thread detached/disabled      blinking green
 * Thread attached, no infra     green
 * Thread attached + Ethernet    cyan  (green + blue)
 * Thread attached + Wi-Fi       yellow (red + green)
 *
 * Ethernet wins visually if both Ethernet and Wi-Fi have IP.
 */
static void render_locked(void)
{
    uint8_t red = 0;
    uint8_t green = 0;
    uint8_t blue = 0;

    if (s_state.fault) {
        red = 255;
        (void)donglem_led_set_rgb(red, green, blue);
        return;
    }

    if (!thread_is_attached(s_state.thread_role)) {
        if (s_state.blink_on) {
            green = 255;
        }

        (void)donglem_led_set_rgb(red, green, blue);
        return;
    }

    /*
     * Thread attached.
     * Green always represents the Thread side.
     */
    green = 255;

    if (s_state.eth_ip) {
        /*
         * Ethernet + Thread = cyan.
         */
        blue = 255;
    } else if (s_state.wifi_ip) {
        /*
         * Wi-Fi + Thread = yellow.
         *
         * Red here does not mean fault because green is simultaneously on.
         */
        red = 255;
    }

    (void)donglem_led_set_rgb(red, green, blue);
}

static void update_blink_timer_locked(void)
{
    if (s_blink_timer == NULL) {
        return;
    }

    bool should_blink =
        !s_state.fault &&
        !thread_is_attached(s_state.thread_role);

    if (should_blink) {
        if (xTimerIsTimerActive(s_blink_timer) == pdFALSE) {
            s_state.blink_on = true;
            (void)xTimerStart(s_blink_timer, 0);
        }
    } else {
        if (xTimerIsTimerActive(s_blink_timer) != pdFALSE) {
            (void)xTimerStop(s_blink_timer, 0);
        }

        s_state.blink_on = true;
    }
}

static void render(void)
{
    if (s_lock == NULL) {
        return;
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        update_blink_timer_locked();
        render_locked();
        xSemaphoreGive(s_lock);
    }
}

static void blink_timer_callback(TimerHandle_t timer)
{
    (void)timer;

    if (s_lock == NULL) {
        return;
    }

    if (xSemaphoreTake(s_lock, 0) != pdTRUE) {
        return;
    }

    if (!s_state.fault &&
        !thread_is_attached(s_state.thread_role)) {
        s_state.blink_on = !s_state.blink_on;
        render_locked();
    }

    xSemaphoreGive(s_lock);
}

static void openthread_event_handler(void *arg,
                                     esp_event_base_t event_base,
                                     int32_t event_id,
                                     void *event_data)
{
    (void)arg;
    (void)event_base;

    if (event_id != OPENTHREAD_EVENT_ROLE_CHANGED ||
        event_data == NULL) {
        return;
    }

    const esp_openthread_role_changed_event_t *event =
        (const esp_openthread_role_changed_event_t *)event_data;

    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        ESP_LOGI(TAG,
                 "Thread role: %s -> %s",
                 role_to_string(event->previous_role),
                 role_to_string(event->current_role));

        s_state.thread_role = event->current_role;

        update_blink_timer_locked();
        render_locked();

        xSemaphoreGive(s_lock);
    }
}

static void eth_event_handler(void *arg,
                              esp_event_base_t event_base,
                              int32_t event_id,
                              void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_data;

    if (event_id != ETHERNET_EVENT_DISCONNECTED) {
        return;
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return;
    }

    ESP_LOGI(TAG, "Ethernet physical link down");
    s_state.eth_ip = false;

    render_locked();
    xSemaphoreGive(s_lock);
}

static void ip_event_handler(void *arg,
                             esp_event_base_t event_base,
                             int32_t event_id,
                             void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_data;

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return;
    }

    switch (event_id) {
    case IP_EVENT_ETH_GOT_IP:
        ESP_LOGI(TAG, "Ethernet acquired IP");
        s_state.eth_ip = true;
        break;

    case IP_EVENT_ETH_LOST_IP:
        ESP_LOGI(TAG, "Ethernet lost IP");
        s_state.eth_ip = false;
        break;

    case IP_EVENT_STA_GOT_IP:
        ESP_LOGI(TAG, "Wi-Fi acquired IP");
        s_state.wifi_ip = true;
        break;

    case IP_EVENT_STA_LOST_IP:
        ESP_LOGI(TAG, "Wi-Fi lost IP");
        s_state.wifi_ip = false;
        break;

    default:
        xSemaphoreGive(s_lock);
        return;
    }

    render_locked();
    xSemaphoreGive(s_lock);
}

esp_err_t donglem_status_init(void)
{
    esp_err_t err;

    if (s_initialized) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(
        donglem_led_init(),
        TAG,
        "Failed to initialise Dongle-M LED");

    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    s_blink_timer = xTimerCreate(
        "donglem_led_blink",
        pdMS_TO_TICKS(BLINK_PERIOD_MS),
        pdTRUE,
        NULL,
        blink_timer_callback);

    if (s_blink_timer == NULL) {
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
        return ESP_ERR_NO_MEM;
    }

    err = esp_event_handler_register(
        OPENTHREAD_EVENT,
        OPENTHREAD_EVENT_ROLE_CHANGED,
        openthread_event_handler,
        NULL);

    if (err != ESP_OK) {
        ESP_LOGE(TAG,
                 "Failed registering OpenThread handler: %s",
                 esp_err_to_name(err));
        return err;
    }

    err = esp_event_handler_register(
        ETH_EVENT,
        ETHERNET_EVENT_DISCONNECTED,
        eth_event_handler,
        NULL);

    if (err != ESP_OK) {
        ESP_LOGE(TAG,
                 "Failed registering Ethernet handler: %s",
                 esp_err_to_name(err));
        return err;
    }

    err = esp_event_handler_register(
        IP_EVENT,
        ESP_EVENT_ANY_ID,
        ip_event_handler,
        NULL);

    if (err != ESP_OK) {
        ESP_LOGE(TAG,
                 "Failed registering IP handler: %s",
                 esp_err_to_name(err));
        return err;
    }

    s_initialized = true;

    /*
     * At this point OpenThread has not attached yet, so start in
     * the normal attaching indication.
     */
    ESP_LOGI(TAG, "Status controller initialised");
    render();

    return ESP_OK;
}

void donglem_status_set_fault(bool fault)
{
    if (!s_initialized || s_lock == NULL) {
        return;
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_state.fault = fault;

        ESP_LOGI(TAG, "Fault indication %s",
                 fault ? "enabled" : "cleared");

        update_blink_timer_locked();
        render_locked();

        xSemaphoreGive(s_lock);
    }
}
