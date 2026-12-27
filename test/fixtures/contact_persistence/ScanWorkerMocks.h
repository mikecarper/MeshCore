#pragma once
#include <cassert>
#include <cstdint>

// Deterministic FreeRTOS seam. Hold a submitted task for N foreground ticks,
// then run its actual entry point until it blocks on the next notification.
using BaseType_t = int;
constexpr int pdTRUE = 1, pdPASS = 1, tskIDLE_PRIORITY = 0;
constexpr unsigned portMAX_DELAY = ~0U;
struct Task {
  void (*entry)(void*);
  void* arg;
  bool notified = false;
  bool suspended = false;
};
using TaskHandle_t = Task*;
struct Completion { TaskHandle_t task = nullptr; bool ready = false; };
using SemaphoreHandle_t = Completion*;
static Completion* creating;
static Task* running;
static bool refuse_task;
static unsigned stall_ticks, tasks;

inline int xPortGetCoreID() { return 0; }
inline Completion* xSemaphoreCreateBinary() { return creating = new Completion(); }
inline int xTaskCreatePinnedToCore(void (*entry)(void*), const char*, int bytes,
                                   void* arg, int priority, Task** task, int core) {
  assert(bytes == 5120 && priority < 1 && core == (CONFIG_FREERTOS_UNICORE ? 0 : 1));
  if (refuse_task) return 0;
  ++tasks;
  *task = creating->task = new Task{entry, arg};
  return pdPASS;
}
inline void xTaskNotifyGive(Task* task) {
  assert(!task->notified);
  task->notified = true;
}
struct Blocked {};
inline int ulTaskNotifyTake(int, unsigned) {
  if (!running->notified) throw Blocked{};
  running->notified = false;
  return 1;
}
inline void xSemaphoreGive(Completion* c) {
  assert(!c->ready);
  c->ready = true;
}
inline int xSemaphoreTake(Completion* c, unsigned ticks) {
  assert(c->task && c->task->notified && !running);
  if (ticks == 1 && stall_ticks) {
    --stall_ticks;
    return 0;
  }
  if (ticks == portMAX_DELAY) stall_ticks = 0;
  running = c->task;
  try { running->entry(running->arg); } catch (Blocked&) {}
  running = nullptr;
  assert(c->ready);
  c->ready = false;
  return pdTRUE;
}
constexpr int eSuspended = 3;
inline void vTaskSuspend(Task*) { running->suspended = true; throw Blocked{}; }
inline int eTaskGetState(Task* t) { return t->suspended ? eSuspended : 0; }
inline void vTaskDelay(int) { assert(false); }
inline void vTaskDelete(Task* t) { assert(t && t->suspended); delete t; }
inline void vSemaphoreDelete(Completion* c) { delete c; }

namespace mesh {
struct Radio {
  bool active = false;
  unsigned polls = 0;
  Radio* profiles() { return this; }
  bool hoppingActive() const { return active; }
  void loop() { assert(!running); ++polls; }
};
}
