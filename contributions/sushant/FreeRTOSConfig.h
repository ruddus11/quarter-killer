/* Minimal FreeRTOS configuration for the Quarter Killer project.
 * Works with the FreeRTOS POSIX/Linux simulator port (for testing on a PC). */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#define configUSE_PREEMPTION                1
#define configUSE_TIME_SLICING              1
#define configUSE_IDLE_HOOK                 0
#define configUSE_TICK_HOOK                 0
#define configTICK_RATE_HZ                  ((TickType_t)1000)   /* 1 tick = 1 ms */
#define configMAX_PRIORITIES                5
#define configMINIMAL_STACK_SIZE            ((unsigned short)256)
#define configTOTAL_HEAP_SIZE               ((size_t)(128 * 1024))
#define configMAX_TASK_NAME_LEN             16
#define configUSE_16_BIT_TICKS              0
#define configIDLE_SHOULD_YIELD             1
#define configUSE_MUTEXES                   1
#define configQUEUE_REGISTRY_SIZE           0
#define configUSE_COUNTING_SEMAPHORES       0
#define configSUPPORT_DYNAMIC_ALLOCATION    1
#define configSUPPORT_STATIC_ALLOCATION     0
#define configUSE_TIMERS                    0
#define configCHECK_FOR_STACK_OVERFLOW      0
#define configUSE_MALLOC_FAILED_HOOK        0

#define INCLUDE_vTaskDelete                 1
#define INCLUDE_vTaskDelay                  1
#define INCLUDE_vTaskDelayUntil             1
#define INCLUDE_xTaskGetCurrentTaskHandle   1

#include <assert.h>
#define configASSERT(x) assert(x)

#endif
