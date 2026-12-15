#pragma once
#include <stdint.h>
#include <stdbool.h>
#define pdTRUE 1
#define pdFALSE 0
typedef int BaseType_t;
typedef void *QueueHandle_t;
inline QueueHandle_t xQueueCreate(int, int) { return (QueueHandle_t)1; }
inline BaseType_t xQueueReceive(QueueHandle_t, void *, int) { return pdFALSE; }
inline BaseType_t xQueueSend(QueueHandle_t, const void *, int) { return pdTRUE; }
