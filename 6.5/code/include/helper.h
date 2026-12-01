#pragma once

#include "esp_log.h"

static inline void assert_task_created(const BaseType_t result) {
    // configASSERT(result == pdPASS); // Depends on FREERTOS_ASSERT_FAIL_ABORT.

    if (result != pdPASS) {
        ESP_LOGE("HELPER", "Task creation failed (out of heap?)");
        abort();
    }
}
