#pragma once
#include <stdint.h>
#include <stddef.h>
// Deterministic state model. Match the 96-byte TCB size measured on C6.
typedef uint8_t StackType_t;
typedef enum { eRunning=1,eSuspended,eDeleted } eTaskState;
typedef struct { eTaskState state; uint8_t pad[92]; } StaticTask_t;
typedef StaticTask_t *TaskHandle_t;
#define tskIDLE_PRIORITY 0
TaskHandle_t xTaskCreateStatic(void (*)(void *),const char *,size_t,void *,int,StackType_t *,StaticTask_t *);
void vTaskDelete(TaskHandle_t);
void cp_test_pinned(void);
void cp_test_park(TaskHandle_t);
static inline eTaskState eTaskGetState(TaskHandle_t t) { assert(t);return t->state; }
static inline void xTaskNotifyGive(TaskHandle_t t) { assert(t && t->state!=eDeleted); }
static inline void vTaskSuspend(TaskHandle_t t) { (void)t;assert(0); }
static inline void ulTaskNotifyTake(int wait,unsigned ticks) { (void)wait;(void)ticks;assert(0); }
