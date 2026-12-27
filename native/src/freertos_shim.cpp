// FreeRTOS -> pthread shim backing native/shim/freertos/*.h.
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <android/log.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct Task {
  pthread_t thread{};
  TaskFunction_t fn = nullptr;
  void* param = nullptr;
  std::string name;
  std::mutex m;
  std::condition_variable cv;
  uint32_t notifyValue = 0;
  bool started = false;
  bool suspended = false;
  bool finished = false;
  std::atomic<bool> exited{false};
};

struct TaskRegistry {
  std::mutex m;
  std::vector<Task*> tasks;
};
TaskRegistry& registry() {
  static TaskRegistry r;
  return r;
}

thread_local Task* tlsCurrentTask = nullptr;

// Debug tracing of blocking primitive calls (enable with /.crosspoint/trace_locks).
std::atomic<bool> g_traceLocks{false};
inline const char* curName() { return tlsCurrentTask ? tlsCurrentTask->name.c_str() : "(main)"; }
void traceLock(const char* fmt, ...) {
  if (!g_traceLocks.load(std::memory_order_relaxed)) return;
  char buf[200];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  __android_log_print(ANDROID_LOG_DEBUG, "CrossPointLock", "%s", buf);
}

void registerCurrent(Task* t) {
  std::lock_guard<std::mutex> lock(registry().m);
  registry().tasks.push_back(t);
}

void unregister(Task* t) {
  std::lock_guard<std::mutex> lock(registry().m);
  auto& v = registry().tasks;
  v.erase(std::remove(v.begin(), v.end(), t), v.end());
}

void* taskTrampoline(void* arg) {
  Task* t = static_cast<Task*>(arg);
  tlsCurrentTask = t;
  {
    std::lock_guard<std::mutex> lock(t->m);
    t->started = true;
  }
  t->cv.notify_all();
  t->fn(t->param);
  {
    std::lock_guard<std::mutex> lock(t->m);
    t->finished = true;
  }
  t->cv.notify_all();
  tlsCurrentTask = nullptr;
  return nullptr;
}

bool spawn(Task* t) {
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  // Firmware stacks are sized in words for FreeRTOS; give Android generous stacks.
  pthread_attr_setstacksize(&attr, 1024 * 1024);
  const int rc = pthread_create(&t->thread, &attr, taskTrampoline, t);
  pthread_attr_destroy(&attr);
  return rc == 0;
}

}  // namespace

void setFreeRtosTrace(bool on) { g_traceLocks = on; }

void portEnterCritical(portMUX_TYPE* mux) {
  traceLock("%s enter critical %p", curName(), static_cast<void*>(mux));
  pthread_mutex_lock(mux);
  traceLock("%s in critical %p", curName(), static_cast<void*>(mux));
}
void portExitCritical(portMUX_TYPE* mux) {
  pthread_mutex_unlock(mux);
  traceLock("%s exit critical %p", curName(), static_cast<void*>(mux));
}

BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint32_t, void* param, UBaseType_t, TaskHandle_t* out) {
  auto* t = new Task();
  t->fn = fn;
  t->param = param;
  t->name = name ? name : "task";
  registerCurrent(t);
  if (!spawn(t)) {
    unregister(t);
    delete t;
    return pdFAIL;
  }
  if (out) *out = t;
  return pdPASS;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, uint32_t stack, void* param, UBaseType_t prio,
                                   TaskHandle_t* out, BaseType_t) {
  return xTaskCreate(fn, name, stack, param, prio, out);
}

BaseType_t xTaskCreateStatic(TaskFunction_t fn, const char* name, uint32_t stack, void* param, UBaseType_t prio,
                             void*, StaticTask_t* taskBuffer, TaskHandle_t* out) {
  BaseType_t r = xTaskCreate(fn, name, stack, param, prio, out);
  if (taskBuffer && out) taskBuffer->handle = *out;
  return r;
}

void vTaskDelete(TaskHandle_t handle) {
  Task* t = handle ? static_cast<Task*>(handle) : tlsCurrentTask;
  if (!t) return;
  if (t == tlsCurrentTask) {
    pthread_exit(nullptr);
    return;
  }
  std::unique_lock<std::mutex> lock(t->m);
  t->cv.wait(lock, [&] { return t->finished; });
  lock.unlock();
  pthread_join(t->thread, nullptr);
  unregister(t);
  delete t;
}

void vTaskDelay(TickType_t ticks) {
  if (ticks == 0) return;
  const TickType_t ms = ticks == portMAX_DELAY ? 0x7FFFFFFFu : ticks * portTICK_PERIOD_MS;
  struct timespec ts;
  ts.tv_sec = ms / 1000;
  ts.tv_nsec = static_cast<long>(ms % 1000) * 1000000L;
  nanosleep(&ts, nullptr);
}

void vTaskDelayUntil(TickType_t* previousWake, TickType_t increment) {
  const TickType_t now = xTaskGetTickCount();
  const TickType_t target = *previousWake + increment;
  *previousWake = target;
  if (target > now) vTaskDelay(target - now);
}

void vTaskSuspend(TaskHandle_t) {}
void vTaskResume(TaskHandle_t) {}
void vTaskSuspendAll() {}
void xTaskResumeAll() {}
void taskYIELD() { sched_yield(); }

TickType_t xTaskGetTickCount() { return millis(); }
TaskHandle_t xTaskGetCurrentTaskHandle() { return tlsCurrentTask; }
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return 8192; }
BaseType_t xTaskGetSchedulerState() { return taskSCHEDULER_RUNNING; }
eTaskState eTaskGetState(TaskHandle_t) { return eRunning; }

uint32_t ulTaskNotifyTake(BaseType_t clearOnExit, TickType_t waitTicks) {
  Task* t = tlsCurrentTask;
  if (!t) return 0;
  std::unique_lock<std::mutex> lock(t->m);
  auto ready = [&] { return t->notifyValue > 0; };
  if (waitTicks == 0) {
    if (!ready()) return 0;
  } else {
    if (!ready()) traceLock("%s notify wait (%s)", curName(), t->name.c_str());
    if (waitTicks == portMAX_DELAY) {
      t->cv.wait(lock, ready);
    } else if (!t->cv.wait_for(lock, std::chrono::milliseconds(waitTicks * portTICK_PERIOD_MS), ready)) {
      return 0;
    }
  }
  const uint32_t previous = t->notifyValue;
  traceLock("%s notify got %s (%u)", curName(), t->name.c_str(), previous);
  if (clearOnExit)
    t->notifyValue = 0;
  else
    t->notifyValue--;
  return previous;
}

void vTaskNotifyGiveFromISR(TaskHandle_t handle, BaseType_t* woken) {
  if (woken) *woken = pdFALSE;
  xTaskNotifyGive(handle);
}
BaseType_t xTaskNotifyGive(TaskHandle_t handle) {
  Task* t = static_cast<Task*>(handle);
  if (!t) return pdFAIL;
  {
    std::lock_guard<std::mutex> lock(t->m);
    t->notifyValue++;
  }
  t->cv.notify_all();
  return pdPASS;
}
BaseType_t xTaskNotify(TaskHandle_t handle, uint32_t value, int action) {
  Task* t = static_cast<Task*>(handle);
  if (!t) return pdFAIL;
  {
    std::lock_guard<std::mutex> lock(t->m);
    switch (action) {
      case eIncrement: t->notifyValue++; break;
      case eSetBits: t->notifyValue |= value; break;
      case eNoAction: break;
      default: t->notifyValue = value; break;
    }
  }
  t->cv.notify_all();
  return pdPASS;
}

// ---------------------------------------------------------------- semaphores
namespace {

// FreeRTOS shares one control block for queues and semaphores, and firmware
// code relies on that (RenderLock::peek() calls xQueuePeek on a mutex handle).
// The shim keeps separate C++ types, so every handle starts with a magic tag
// that lets the queue functions recognise semaphore handles.
constexpr uint32_t kMagicSemaphore = 0x53454D41u;
constexpr uint32_t kMagicQueue = 0x51554555u;

struct Semaphore {
  uint32_t magic = kMagicSemaphore;
  enum Kind { Mutex, RecursiveMutex, Binary, Counting } kind = Mutex;
  std::mutex m;
  std::condition_variable cv;
  uint32_t count = 0;
  uint32_t maxCount = 1;
  std::thread::id owner{};
  Task* ownerTask = nullptr;  // FreeRTOS task holding a mutex (for xSemaphoreGetMutexHolder)
  int recursion = 0;
};
}  // namespace

SemaphoreHandle_t xSemaphoreCreateMutex() {
  auto* s = new Semaphore();
  s->kind = Semaphore::Mutex;
  s->count = 1;
  return s;
}
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex() {
  auto* s = new Semaphore();
  s->kind = Semaphore::RecursiveMutex;
  s->count = 1;
  return s;
}
SemaphoreHandle_t xSemaphoreCreateBinary() {
  auto* s = new Semaphore();
  s->kind = Semaphore::Binary;
  s->count = 0;
  s->maxCount = 1;
  return s;
}
SemaphoreHandle_t xSemaphoreCreateCounting(UBaseType_t maxCount, UBaseType_t initialCount) {
  auto* s = new Semaphore();
  s->kind = Semaphore::Counting;
  s->count = initialCount;
  s->maxCount = maxCount;
  return s;
}
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* storage) {
  SemaphoreHandle_t s = xSemaphoreCreateMutex();
  if (storage) storage->inner = s;
  return s;
}
SemaphoreHandle_t xSemaphoreCreateRecursiveMutexStatic(StaticSemaphore_t* storage) {
  SemaphoreHandle_t s = xSemaphoreCreateRecursiveMutex();
  if (storage) storage->inner = s;
  return s;
}
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t* storage) {
  SemaphoreHandle_t s = xSemaphoreCreateBinary();
  if (storage) storage->inner = s;
  return s;
}

// Waits until the semaphore has a token, then consumes it atomically under the
// semaphore's own lock, so two waiters can never both win one token.
static bool semWait(Semaphore* s, TickType_t ticks) {
  std::unique_lock<std::mutex> lock(s->m);
  auto ready = [&] { return s->count > 0; };
  if (ticks == 0) {
    if (!ready()) return false;
  } else if (ticks == portMAX_DELAY) {
    if (!ready()) traceLock("%s sem wait %p (kind=%d)", curName(), static_cast<void*>(s), (int)s->kind);
    s->cv.wait(lock, ready);
    traceLock("%s sem got %p", curName(), static_cast<void*>(s));
  } else {
    if (!s->cv.wait_for(lock, std::chrono::milliseconds(ticks * portTICK_PERIOD_MS), ready)) return false;
  }
  s->count--;
  return true;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t ticks) {
  auto* s = static_cast<Semaphore*>(h);
  if (!s) return pdFALSE;
  if (s->kind == Semaphore::RecursiveMutex) return xSemaphoreTakeRecursive(h, ticks);
  if (s->kind == Semaphore::Mutex)
    traceLock("%s take mutex %p ticks=%u", curName(), static_cast<void*>(s), (unsigned)ticks);
  if (!semWait(s, ticks)) return pdFALSE;
  if (s->kind == Semaphore::Mutex) traceLock("%s took mutex %p", curName(), static_cast<void*>(s));
  if (s->kind == Semaphore::Mutex) {
    // Remember the holder while count == 0: xSemaphoreGetMutexHolder and
    // RenderLock::peek() (xQueuePeek) rely on it.
    std::lock_guard<std::mutex> lock(s->m);
    s->owner = std::this_thread::get_id();
    s->ownerTask = tlsCurrentTask;
  }
  return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t h) {
  auto* s = static_cast<Semaphore*>(h);
  if (!s) return pdFALSE;
  if (s->kind == Semaphore::RecursiveMutex) return xSemaphoreGiveRecursive(h);
  if (s->kind == Semaphore::Mutex) traceLock("%s give mutex %p", curName(), static_cast<void*>(s));
  {
    std::lock_guard<std::mutex> lock(s->m);
    if (s->kind == Semaphore::Mutex) {
      s->count = 1;
      s->owner = std::thread::id();
      s->ownerTask = nullptr;
    } else if (s->kind == Semaphore::Binary) {
      s->count = 1;
    } else {
      if (s->count < s->maxCount) s->count++;
    }
  }
  s->cv.notify_one();
  return pdTRUE;
}

BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t h, TickType_t ticks) {
  auto* s = static_cast<Semaphore*>(h);
  if (!s) return pdFALSE;
  const std::thread::id self = std::this_thread::get_id();
  {
    std::lock_guard<std::mutex> lock(s->m);
    if (s->recursion > 0 && s->owner == self) {
      s->recursion++;
      return pdTRUE;
    }
  }
  if (!semWait(s, ticks)) return pdFALSE;
  std::lock_guard<std::mutex> lock(s->m);
  s->owner = self;
  s->ownerTask = tlsCurrentTask;
  s->recursion = 1;
  return pdTRUE;
}

BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t h) {
  auto* s = static_cast<Semaphore*>(h);
  if (!s) return pdFALSE;
  const std::thread::id self = std::this_thread::get_id();
  if (s->owner != self) return pdFALSE;
  if (--s->recursion > 0) return pdTRUE;
  s->owner = std::thread::id();
  s->ownerTask = nullptr;
  {
    std::lock_guard<std::mutex> lock(s->m);
    s->count = 1;
  }
  s->cv.notify_one();
  return pdTRUE;
}

void vSemaphoreDelete(SemaphoreHandle_t h) {
  // Never free: firmware may delete a semaphore another task is timing on.
  (void)h;
}
UBaseType_t uxSemaphoreGetCount(SemaphoreHandle_t h) {
  auto* s = static_cast<Semaphore*>(h);
  return s ? s->count : 0;
}
TaskHandle_t xSemaphoreGetMutexHolder(SemaphoreHandle_t h) {
  auto* s = static_cast<Semaphore*>(h);
  if (!s || s->owner == std::thread::id()) return nullptr;
  return s->ownerTask;
}

// ---------------------------------------------------------------- queues
namespace {
struct Queue {
  uint32_t magic = kMagicQueue;
  size_t length;
  size_t itemSize;
  std::mutex m;
  std::condition_variable cvNotEmpty;
  std::condition_variable cvNotFull;
  std::deque<std::vector<uint8_t>> items;
};
}  // namespace

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize) {
  auto* q = new Queue();
  q->length = length;
  q->itemSize = itemSize;
  return q;
}
QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t itemSize, uint8_t*, void*) {
  return xQueueCreate(length, itemSize);
}

static BaseType_t queuePush(Queue* q, const void* item, TickType_t ticks, bool toFront) {
  if (!q || !item) return pdFALSE;
  std::unique_lock<std::mutex> lock(q->m);
  auto notFull = [&] { return q->items.size() < q->length; };
  if (ticks == 0) {
    if (!notFull()) return pdFALSE;
  } else if (ticks == portMAX_DELAY) {
    q->cvNotFull.wait(lock, notFull);
  } else if (!q->cvNotFull.wait_for(lock, std::chrono::milliseconds(ticks * portTICK_PERIOD_MS), notFull)) {
    return pdFALSE;
  }
  std::vector<uint8_t> copy(q->itemSize);
  std::memcpy(copy.data(), item, q->itemSize);
  if (toFront)
    q->items.push_front(std::move(copy));
  else
    q->items.push_back(std::move(copy));
  lock.unlock();
  q->cvNotEmpty.notify_one();
  return pdTRUE;
}

BaseType_t xQueueSend(QueueHandle_t h, const void* item, TickType_t ticks) {
  return queuePush(static_cast<Queue*>(h), item, ticks, false);
}
BaseType_t xQueueSendFromISR(QueueHandle_t h, const void* item, BaseType_t* woken) {
  if (woken) *woken = pdFALSE;
  return queuePush(static_cast<Queue*>(h), item, 0, false);
}
BaseType_t xQueueSendToBack(QueueHandle_t h, const void* item, TickType_t ticks) {
  return queuePush(static_cast<Queue*>(h), item, ticks, false);
}
BaseType_t xQueueSendToFront(QueueHandle_t h, const void* item, TickType_t ticks) {
  return queuePush(static_cast<Queue*>(h), item, ticks, true);
}

BaseType_t xQueueReceive(QueueHandle_t h, void* item, TickType_t ticks) {
  auto* q = static_cast<Queue*>(h);
  if (!q || !item) return pdFALSE;
  std::unique_lock<std::mutex> lock(q->m);
  auto notEmpty = [&] { return !q->items.empty(); };
  if (ticks == 0) {
    if (!notEmpty()) return pdFALSE;
  } else if (ticks == portMAX_DELAY) {
    q->cvNotEmpty.wait(lock, notEmpty);
  } else if (!q->cvNotEmpty.wait_for(lock, std::chrono::milliseconds(ticks * portTICK_PERIOD_MS), notEmpty)) {
    return pdFALSE;
  }
  std::memcpy(item, q->items.front().data(), q->itemSize);
  q->items.pop_front();
  lock.unlock();
  q->cvNotFull.notify_one();
  return pdTRUE;
}

BaseType_t xQueuePeek(QueueHandle_t h, void* item, TickType_t ticks) {
  if (!h) return pdFALSE;
  // Upstream calls xQueuePeek on a mutex handle to ask "is this mutex free?"
  // (RenderLock::peek). For a FreeRTOS mutex, "an item is available" means the
  // mutex is currently unheld.
  if (*static_cast<uint32_t*>(h) == kMagicSemaphore) {
    auto* sem = static_cast<Semaphore*>(h);
    std::unique_lock<std::mutex> lock(sem->m);
    auto available = [&] { return sem->count > 0; };
    if (ticks == 0) return available() ? pdTRUE : pdFALSE;
    if (ticks == portMAX_DELAY) {
      sem->cv.wait(lock, available);
    } else if (!sem->cv.wait_for(lock, std::chrono::milliseconds(ticks * portTICK_PERIOD_MS), available)) {
      return pdFALSE;
    }
    return pdTRUE;
  }
  auto* q = static_cast<Queue*>(h);
  if (!item) return pdFALSE;
  std::unique_lock<std::mutex> lock(q->m);
  auto notEmpty = [&] { return !q->items.empty(); };
  if (ticks == 0) {
    if (!notEmpty()) return pdFALSE;
  } else if (ticks == portMAX_DELAY) {
    q->cvNotEmpty.wait(lock, notEmpty);
  } else if (!q->cvNotEmpty.wait_for(lock, std::chrono::milliseconds(ticks * portTICK_PERIOD_MS), notEmpty)) {
    return pdFALSE;
  }
  std::memcpy(item, q->items.front().data(), q->itemSize);
  return pdTRUE;
}

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t h) {
  auto* q = static_cast<Queue*>(h);
  if (!q) return 0;
  std::lock_guard<std::mutex> lock(q->m);
  return static_cast<UBaseType_t>(q->items.size());
}
void vQueueDelete(QueueHandle_t) {}
