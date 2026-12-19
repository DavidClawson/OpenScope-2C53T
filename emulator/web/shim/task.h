#ifndef SIM_TASK_H
#define SIM_TASK_H
#include "FreeRTOS.h"
TickType_t   xTaskGetTickCount(void);
void         vTaskDelay(TickType_t ticks);
void         vTaskDelayUntil(TickType_t *prev, TickType_t ticks);
BaseType_t   xTaskCreate(TaskFunction_t fn, const char *name, unsigned stack,
                         void *arg, UBaseType_t prio, TaskHandle_t *out);
void         vTaskStartScheduler(void);
void         vTaskSuspend(TaskHandle_t t);
void         vTaskResume(TaskHandle_t t);
void         vTaskSuspendAll(void);
BaseType_t   xTaskResumeAll(void);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
UBaseType_t  uxTaskGetStackHighWaterMark(TaskHandle_t t);
#endif
