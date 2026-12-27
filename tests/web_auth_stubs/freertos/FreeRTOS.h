#pragma once
using BaseType_t = int;
using TickType_t = unsigned;
constexpr BaseType_t pdTRUE = 1;
constexpr BaseType_t pdPASS = 1;
constexpr unsigned tskIDLE_PRIORITY = 0;
constexpr unsigned portMAX_DELAY = ~0U;
#define pdMS_TO_TICKS(value) (value)
