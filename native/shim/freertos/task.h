#pragma once

#include <freertos/FreeRTOS.h>

// Static task storage ("static" allocation variants): the shim ignores the
// caller-provided buffers but stores the task context in them so several
// static tasks can coexist.
struct StaticTaskStorage {
  TaskHandle_t handle = nullptr;
};
typedef StaticTaskStorage StaticTask_t;

struct StaticSemaphoreStorage {
  void* inner = nullptr;
};
typedef StaticSemaphoreStorage StaticSemaphore_t;

BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint32_t stackDepth, void* param, UBaseType_t priority,
                       TaskHandle_t* outHandle);
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, uint32_t stackDepth, void* param,
                                   UBaseType_t priority, TaskHandle_t* outHandle, BaseType_t core);
BaseType_t xTaskCreateStatic(TaskFunction_t fn, const char* name, uint32_t stackDepth, void* param,
                             UBaseType_t priority, void* stackBuffer, StaticTask_t* taskBuffer,
                             TaskHandle_t* outHandle);

void vTaskDelete(TaskHandle_t handle);
void vTaskDelay(TickType_t ticks);
void vTaskDelayUntil(TickType_t* previousWake, TickType_t increment);
void vTaskSuspend(TaskHandle_t handle);
void vTaskResume(TaskHandle_t handle);
void vTaskSuspendAll();
void xTaskResumeAll();
void taskYIELD();

TickType_t xTaskGetTickCount();
TaskHandle_t xTaskGetCurrentTaskHandle();
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t handle);
BaseType_t xTaskGetSchedulerState();
#define taskSCHEDULER_NOT_STARTED 0
#define taskSCHEDULER_RUNNING 1
#define taskSCHEDULER_SUSPENDED 2

// Direct task notifications (counting semaphore semantics per task).
uint32_t ulTaskNotifyTake(BaseType_t clearOnExit, TickType_t waitTicks);
void vTaskNotifyGiveFromISR(TaskHandle_t handle, BaseType_t* higherPriorityWoken);
BaseType_t xTaskNotifyGive(TaskHandle_t handle);
BaseType_t xTaskNotify(TaskHandle_t handle, uint32_t value, int action);
#define eNoAction 0
#define eSetBits 1
#define eIncrement 2
#define eSetValueWithOverwrite 3
#define eSetValueWithoutOverwrite 4

// Higher-level helper used in a few places.
typedef enum { eRunning = 0, eReady, eBlocked, eSuspended, eDeleted, eInvalid } eTaskState;
eTaskState eTaskGetState(TaskHandle_t handle);
