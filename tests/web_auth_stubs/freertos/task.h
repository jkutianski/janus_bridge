#pragma once
#include "FreeRTOS.h"
using TaskFunction_t = void (*)(void *);
using TaskHandle_t = void *;
enum eNotifyAction { eSetValueWithOverwrite };
BaseType_t xTaskCreate(TaskFunction_t function, const char *name, unsigned stack,
                       void *argument, unsigned priority, void *handle);
void vTaskDelete(void *handle);
void vTaskDelay(TickType_t ticks);
BaseType_t xTaskNotify(TaskHandle_t task, unsigned value, eNotifyAction action);
BaseType_t xTaskNotifyWait(unsigned clear_on_entry, unsigned clear_on_exit,
                           unsigned *value, TickType_t timeout);
