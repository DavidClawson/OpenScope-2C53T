/* FreeRTOS as the web simulator needs it: types and the calls the UI makes.
 * Implemented in ../sim_rtos.c. There is no scheduler: one coroutine runs the
 * display task, everything else is a plain call. */
#ifndef SIM_FREERTOS_H
#define SIM_FREERTOS_H
#include <stddef.h>
#include <stdint.h>

typedef long          BaseType_t;
typedef unsigned long UBaseType_t;
typedef uint32_t      TickType_t;
typedef uint32_t      StackType_t;
typedef void         *TaskHandle_t;
typedef void         *TimerHandle_t;
typedef struct sim_queue *QueueHandle_t;
typedef QueueHandle_t SemaphoreHandle_t;
typedef void (*TaskFunction_t)(void *);
typedef void (*TimerCallbackFunction_t)(TimerHandle_t);

#define pdTRUE              1
#define pdFALSE             0
#define pdPASS              1
#define pdFAIL              0
#define portMAX_DELAY       0xFFFFFFFFu
#define portTICK_PERIOD_MS  1u
#define configTICK_RATE_HZ  1000u
#define configMINIMAL_STACK_SIZE 128
#define configMAX_PRIORITIES 8
#define pdMS_TO_TICKS(ms)   ((TickType_t)(ms))
#define taskENTER_CRITICAL()            ((void)0)
#define taskEXIT_CRITICAL()             ((void)0)
#define taskENTER_CRITICAL_FROM_ISR()   0
#define taskEXIT_CRITICAL_FROM_ISR(x)   ((void)(x))
#define portYIELD_FROM_ISR(x)           ((void)(x))
#define taskYIELD()                     ((void)0)

void  *pvPortMalloc(size_t n);
void   vPortFree(void *p);
size_t xPortGetFreeHeapSize(void);
size_t xPortGetMinimumEverFreeHeapSize(void);
#endif
