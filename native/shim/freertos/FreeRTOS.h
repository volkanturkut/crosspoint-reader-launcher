// FreeRTOS compatibility layer for Android: tasks are pthreads, semaphores and
// queues are mutex/condition-variable pairs. Enough of the API for the
// CrossPoint firmware (tasks, notifications, mutexes, queues, ticks).
#pragma once

#include <pthread.h>
#include <time.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>

typedef int32_t BaseType_t;
typedef uint32_t UBaseType_t;
typedef uint32_t TickType_t;
typedef void* TaskHandle_t;
typedef void* SemaphoreHandle_t;
typedef void* QueueHandle_t;
typedef void* TimerHandle_t;
typedef void (*TaskFunction_t)(void*);

#define pdFALSE ((BaseType_t)0)
#define pdTRUE ((BaseType_t)1)
#define pdPASS (pdTRUE)
#define pdFAIL (pdFALSE)
#define portMAX_DELAY ((TickType_t)0xFFFFFFFFu)
#define portTICK_PERIOD_MS 1
#define configTICK_RATE_HZ 1000
#define configMINIMAL_STACK_SIZE 2048
#define tskIDLE_PRIORITY 0
#define pdMS_TO_TICKS(ms) static_cast<TickType_t>(ms)

#ifndef IRAM_ATTR
#define IRAM_ATTR
#endif
#ifndef DRAM_ATTR
#define DRAM_ATTR
#endif

// Critical sections: a recursive global mutex would deadlock across threads;
// the firmware uses portENTER_CRITICAL only for tiny flag updates, so a global
// pthread mutex is adequate.
typedef pthread_mutex_t portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER
void portEnterCritical(portMUX_TYPE* mux);
void portExitCritical(portMUX_TYPE* mux);
#define portENTER_CRITICAL(mux) portEnterCritical(mux)
#define portEXIT_CRITICAL(mux) portExitCritical(mux)
// FreeRTOS 11 spelling used by newer firmware code.
#define taskENTER_CRITICAL(mux) portEnterCritical(mux)
#define taskEXIT_CRITICAL(mux) portExitCritical(mux)

inline uint32_t xTaskGetTickCount();

// Arduino-ESP32's FreeRTOS.h pulls in the queue API, and firmware headers rely
// on that; queue.h is include-guarded so this does not recurse.
#include <freertos/queue.h>
