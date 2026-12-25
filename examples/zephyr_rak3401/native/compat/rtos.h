#pragma once
#include <zephyr/kernel.h>
using StaticSemaphore_t = k_mutex;
using SemaphoreHandle_t = k_mutex *;
inline k_mutex *xSemaphoreCreateMutexStatic(k_mutex *m) { k_mutex_init(m); return m; }
#define portMAX_DELAY K_FOREVER
inline int xSemaphoreTake(k_mutex *m, k_timeout_t t) { return k_mutex_lock(m,t)==0; }
inline int xSemaphoreGive(k_mutex *m) { return k_mutex_unlock(m)==0; }
#define rtos_malloc malloc
#define rtos_free free
// Zephyr's empty argument macro conflicts with ContactStoreSource::EMPTY.
#undef EMPTY
