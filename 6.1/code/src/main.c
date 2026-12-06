#include <assert.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
// #include "config.h"

static const char *TAG = "BLINKER";

#define APP_CORE ((BaseType_t)1) // Will use one core for all the tasks.

// В ESP-IDF стек задачі - у БАЙТАХ (у «ванільному» FreeRTOS на STM32 - у словах по 4 байти).
#define LED_STACK_BYTES    UINT32_C(2048)  // Just GPIO and xTaskDelayUntil, without printf.
#define REPORT_STACK_BYTES UINT32_C(3072)  // printf requires 1,5-2 kB
#define REPORT_PERIOD_MS   UINT32_C(1000)

#define PRIO_REPORT ((UBaseType_t) (tskIDLE_PRIORITY + 1))
#define PRIO_LED    ((UBaseType_t) (tskIDLE_PRIORITY + 2))
static_assert(PRIO_REPORT < PRIO_LED, "Report must be less important than LED");

typedef struct{
    gpio_num_t  pin;
    uint32_t    toggle_ms;
} blinker_t;

static const blinker_t BLINKERS[] = {
    {GPIO_NUM_4, 200},
    {GPIO_NUM_6, 500},
    {GPIO_NUM_5, 1000},
};

#define LED_COUNT (sizeof(BLINKERS) / sizeof(BLINKERS[0]))

static TickType_t s_start_tick;

static _Atomic uint32_t s_toggles[LED_COUNT];


// Create task wrapper.
static void task_create_or_fail(TaskFunction_t fn, const char *name, const uint32_t bytes, void * const arg, UBaseType_t priority) {
    const BaseType_t result = xTaskCreatePinnedToCore(fn, name, bytes, arg, priority, NULL, APP_CORE);

    if (result != pdPASS) {
        ESP_LOGE(TAG, "Task %s: creation failed with error %d", name ? name : "<null>", (int)result);
        abort();
    }
}

static void blinker_task(void *arg) {
    assert(arg != NULL);
    const blinker_t *led = arg;
    const TickType_t period = pdMS_TO_TICKS(led->toggle_ms);
    assert(period > 0);
    const size_t idx = (size_t)(led - BLINKERS);

    TickType_t last_wake = s_start_tick;
    bool on = false;

    for (;;) {
        xTaskDelayUntil(&last_wake, period);
        on = !on;
        gpio_set_level(led->pin, on ? 1U : 0U);
        atomic_fetch_add_explicit(&s_toggles[idx], 1, memory_order_relaxed);
    }
}

static void report_task(void *arg) {
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(REPORT_PERIOD_MS);
    assert(period > 0);

    TickType_t last_wake = s_start_tick;

    for (;;) {
        xTaskDelayUntil(&last_wake, period);

        const uint32_t elapsed_ms = (uint32_t)((last_wake - s_start_tick) * portTICK_PERIOD_MS);

        char line[128];
        int pos = snprintf(line, sizeof(line), "t=%" PRIu32 "ms:", elapsed_ms);
        for (size_t i = 0; i < LED_COUNT && pos > 0 && (size_t)pos < sizeof(line); ++i) {
            const uint32_t count = atomic_load_explicit(&s_toggles[i], memory_order_relaxed);
            const int written = snprintf(
                line + pos,
                sizeof(line) - (size_t)pos,
                " LED_%zu(GPIO%d)=%" PRIu32,
                i,
                (int)BLINKERS[i].pin,
                count);
            if (written < 0) {
                break;
            }
            pos += written;
        }

        ESP_LOGI(TAG, "%s", line);
    }
}

static void leds_init(void) {
    uint64_t mask = 0;

    for (size_t i = 0; i < LED_COUNT; ++i) {
        mask |= 1ULL << BLINKERS[i].pin;
    }

    const gpio_config_t conf = {
        .pin_bit_mask = mask,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&conf));

    for (size_t i = 0; i < LED_COUNT; ++i) {
        ESP_ERROR_CHECK(gpio_set_level(BLINKERS[i].pin, 0));
    }
}

void app_main(void) {
    leds_init();
    s_start_tick = xTaskGetTickCount();

    for (size_t i = 0; i < LED_COUNT; i++) {
        char name[configMAX_TASK_NAME_LEN];
        snprintf(name, sizeof(name), "LED_%zu", i);

        task_create_or_fail(
            blinker_task,
            name,
            LED_STACK_BYTES,
            (void *)&BLINKERS[i],
            PRIO_LED);
    }

    task_create_or_fail(
        report_task,
        "REPORT",
        REPORT_STACK_BYTES,
        NULL,
        PRIO_REPORT);
}
