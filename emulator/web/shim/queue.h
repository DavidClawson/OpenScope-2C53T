#ifndef SIM_QUEUE_H
#define SIM_QUEUE_H
#include "FreeRTOS.h"
QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t item);
BaseType_t    xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
BaseType_t    xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
BaseType_t    xQueueReset(QueueHandle_t q);
#endif
