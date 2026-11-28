#pragma once

#include "freertos/FreeRTOS.h"

static inline void check_task_created(const BaseType_t result) {
    configASSERT(result == pdPASS);
}
