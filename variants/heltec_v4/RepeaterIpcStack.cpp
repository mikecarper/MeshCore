#ifdef HELTEC_V4_IPC_STACK_BYTES
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>

// Arduino links ESP-IDF's IPC implementation precompiled. Changing sdkconfig
// in application code cannot change the stack sizes passed by that library.
extern "C" {
decltype(xTaskCreatePinnedToCore) __real_xTaskCreatePinnedToCore;
decltype(xTaskCreatePinnedToCore) __wrap_xTaskCreatePinnedToCore;

BaseType_t __wrap_xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name,
    uint32_t depth, void* arg, UBaseType_t priority, TaskHandle_t* handle, BaseType_t core) {
  // ESP-IDF measures task stacks in bytes. Preserve larger SDK defaults.
  if (depth < HELTEC_V4_IPC_STACK_BYTES && name &&
      (!strcmp(name, "ipc0") || !strcmp(name, "ipc1"))) {
    depth = HELTEC_V4_IPC_STACK_BYTES;
  }
  return __real_xTaskCreatePinnedToCore(fn, name, depth, arg, priority, handle, core);
}
}
#endif
