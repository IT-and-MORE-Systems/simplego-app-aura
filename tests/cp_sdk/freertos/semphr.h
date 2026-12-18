#pragma once
// Deterministic RPC pump. Catch nested locks in the unmodified registry.
typedef bool *SemaphoreHandle_t;
static bool mutex;
extern bool cp_test_registry_denial;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex; }
static inline int xSemaphoreTake(SemaphoreHandle_t p,unsigned wait)
{
    assert(p && !*p && wait==portMAX_DELAY);
    if (cp_test_registry_denial) { cp_test_registry_denial=false;return 0; }
    *p=true;return pdTRUE;
}
extern void cp_test_after_unlock(void);
static inline void xSemaphoreGive(SemaphoreHandle_t p) { assert(*p);*p=false;cp_test_after_unlock(); }
static inline void vSemaphoreDelete(SemaphoreHandle_t p) { assert(!*p); }
