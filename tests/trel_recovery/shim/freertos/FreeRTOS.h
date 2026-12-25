#pragma once
#define configMAX_PRIORITIES 25
#define tskNO_AFFINITY 0x7fffffff
#include <stdint.h>
#include <stddef.h>
#include <assert.h>
typedef uint32_t TickType_t; typedef int BaseType_t; typedef unsigned UBaseType_t; typedef void *QueueHandle_t; typedef void *TaskHandle_t; typedef void *SemaphoreHandle_t; typedef uint8_t StackType_t;
#define portTICK_PERIOD_MS 1
#define portMAX_DELAY 0xffffffffu
#define pdPASS 1
#define pdTRUE 1
#define pdFALSE 0
#define pdMS_TO_TICKS(x) (x)
BaseType_t xSemaphoreGive(QueueHandle_t); BaseType_t xSemaphoreTake(QueueHandle_t, TickType_t); QueueHandle_t xSemaphoreCreateBinary(void); void vQueueDelete(QueueHandle_t); TickType_t xTaskGetTickCount(void);
#define vSemaphoreDelete(x) vQueueDelete(x)
