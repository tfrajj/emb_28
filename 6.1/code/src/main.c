#include <assert.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "BLINKER";

#define APP_CORE           ((BaseType_t)1)

#define LED_STACK_BYTES    2048U
#define REPORT_STACK_BYTES 3072U
#define REPORT_PERIOD_MS   1000U

#define PRIO_REPORT (tskIDLE_PRIORITY + 1)
#define PRIO_LED    (tskIDLE_PRIORITY + 2)
static_assert(PRIO_REPORT < PRIO_LED, "Report priority must be lower than LED priority");

typedef struct {
    gpio_num_t       pin;
    uint32_t         toggle_ms;
    _Atomic uint32_t toggles;
} led_blinker_t;

static led_blinker_t s_leds[] = {
    {GPIO_NUM_4, 200,  0},
    {GPIO_NUM_6, 500,  0},
    {GPIO_NUM_5, 1000, 0},
};

#define LED_COUNT (sizeof(s_leds) / sizeof(s_leds[0]))
static_assert(LED_COUNT == 3, "report_task expects exactly 3 LEDs");

static TickType_t s_start_tick;

static void blinker_task(void *arg) {
    configASSERT(arg != NULL);
    led_blinker_t *led = arg;
    const TickType_t period = pdMS_TO_TICKS(led->toggle_ms);
    configASSERT(period > 0);

    TickType_t last_wake = s_start_tick;
    bool on = false;

    for (;;) {
        xTaskDelayUntil(&last_wake, period);
        on = !on;
        gpio_set_level(led->pin, on ? 1U : 0U);
        atomic_fetch_add_explicit(&led->toggles, 1, memory_order_relaxed);
    }
}

static void report_task(void *arg) {
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(REPORT_PERIOD_MS);
    configASSERT(period > 0);

    TickType_t last_wake = s_start_tick;

    for (;;) {
        xTaskDelayUntil(&last_wake, period);
        const uint32_t elapsed_ms = (uint32_t)((last_wake - s_start_tick) * portTICK_PERIOD_MS);

        ESP_LOGI(TAG,
                 "t=%" PRIu32 "ms: LED_0(GPIO%d)=%" PRIu32 " LED_1(GPIO%d)=%" PRIu32 " LED_2(GPIO%d)=%" PRIu32,
                 elapsed_ms,
                 (int)s_leds[0].pin, atomic_load_explicit(&s_leds[0].toggles, memory_order_relaxed),
                 (int)s_leds[1].pin, atomic_load_explicit(&s_leds[1].toggles, memory_order_relaxed),
                 (int)s_leds[2].pin, atomic_load_explicit(&s_leds[2].toggles, memory_order_relaxed));
    }
}

static void leds_init(void) {
    uint64_t mask = 0;

    for (size_t i = 0; i < LED_COUNT; ++i) {
        configASSERT(GPIO_IS_VALID_OUTPUT_GPIO(s_leds[i].pin));
        mask |= 1ULL << s_leds[i].pin;
        ESP_ERROR_CHECK(gpio_set_level(s_leds[i].pin, 0));
    }

    const gpio_config_t conf = {
        .pin_bit_mask = mask,
        .mode         = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&conf));
}

void app_main(void) {
    leds_init();
    s_start_tick = xTaskGetTickCount();

    for (size_t i = 0; i < LED_COUNT; ++i) {
        char name[configMAX_TASK_NAME_LEN];
        snprintf(name, sizeof(name), "LED_%zu", i);
        const BaseType_t res = xTaskCreatePinnedToCore(
            blinker_task, name, LED_STACK_BYTES, &s_leds[i], PRIO_LED, NULL, APP_CORE);
        configASSERT(res == pdPASS);
    }

    const BaseType_t res = xTaskCreatePinnedToCore(
        report_task, "REPORT", REPORT_STACK_BYTES, NULL, PRIO_REPORT, NULL, APP_CORE);
    configASSERT(res == pdPASS);
}
