#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_err.h"
#include "helper.h"

static const char *TAG = "CONVEYOR";

#if CONFIG_FREERTOS_UNICORE
#error "This firmware requires a dual-core chip (tasks are pinned to core 1)."
#endif

// Core definitions (assuming dual-core ESP32).
#define CPU_PRO 0
#define CPU_APP 1

// Pin definitions.
#define PIN_BTN_COUNT GPIO_NUM_15 // Button 1: Optical sensor imitation.
#define PIN_BTN_STOP  GPIO_NUM_16 // Button 2: Emergency stop button.
#define PIN_LED_ALARM GPIO_NUM_10 // LED: Alarm indicator.

// LDR (photoresistor) as an analog light sensor.
#define LDR_ADC_UNIT ADC_UNIT_1
#define LDR_ADC_CHANNEL ADC_CHANNEL_3

#define DEBOUNCE_MS      UINT32_C(30)   // How long the "released" state should remain stable.
#define DEBOUNCE_POLL_MS UINT32_C(10)   // = 1 tick when CONFIG_FREERTOS_HZ = 100.

// Check MCU parameters.
_Static_assert(
    pdMS_TO_TICKS(DEBOUNCE_POLL_MS) > 0,
    "DEBOUNCE_POLL_MS is shorter than one FreeRTOS tick: vTaskDelay(0) would busy-loop");

typedef struct {
    uint32_t parts;
    uint32_t speed_ppm;
    int      core_speed;
    int      adc_raw;
    int      core_adc;
} report_t;

// Global part counter variable (Updated by count ISR, read by task 2).
static volatile uint32_t g_part_count = 0;

// Spinlock for synchronizing access to g_part_count and for core stop flag.
static portMUX_TYPE g_spinlock = portMUX_INITIALIZER_UNLOCKED;

// Conveyor emergency stop flag (Set by E-stop ISR, read by count ISR and tasks 2, 3).
static volatile bool g_system_halted = false;

// System report shared data (each task updates only its own fields).
static report_t s_report;

// Mutex to protect s_report access.
static SemaphoreHandle_t g_report_mutex = NULL;

// Binary semaphore to wake up task 4 when emergency stop is triggered.
static SemaphoreHandle_t g_emergency_semaphore = NULL;

// ADC descriptor.
static adc_oneshot_unit_handle_t g_adc_handle = NULL;

static TaskHandle_t s_count_rearm_task = NULL;

// ISR for parts counting (Button 1).
static void IRAM_ATTR btn_count_isr_handler(void *arg) {
    BaseType_t woken = pdFALSE;
    gpio_intr_disable(PIN_BTN_COUNT); // Disable further interrupts for this button.

    portENTER_CRITICAL_ISR(&g_spinlock);
    if (!g_system_halted) {
        g_part_count++;
    }
    portEXIT_CRITICAL_ISR(&g_spinlock);

    vTaskNotifyGiveFromISR(s_count_rearm_task, &woken);
    portYIELD_FROM_ISR(woken);
}

// Task 1: re-arm interrupt after debounce of a button.
static void task_count_rearm(void *arg) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint32_t stable_ms = 0;
        while (stable_ms < DEBOUNCE_MS) {
            vTaskDelay(pdMS_TO_TICKS(DEBOUNCE_POLL_MS));
            stable_ms = (gpio_get_level(PIN_BTN_COUNT) == 1) ? stable_ms + DEBOUNCE_POLL_MS : 0;
        }
        gpio_intr_enable(PIN_BTN_COUNT);
    }
}

// ISR for emergency stop (Button 2).
static void IRAM_ATTR btn_stop_isr_handler(void *arg) {
    BaseType_t woken = pdFALSE;

    // Halt immediately in the ISR: no more parts are counted from this moment.
    portENTER_CRITICAL_ISR(&g_spinlock);
    g_system_halted = true;
    portEXIT_CRITICAL_ISR(&g_spinlock);

    // Latch: halt is permanent, ignore contact bounce and repeated presses.
    gpio_intr_disable(PIN_BTN_STOP);

    // Wake up task 4 for the non-critical part (LED, logging, report).
    xSemaphoreGiveFromISR(g_emergency_semaphore, &woken);
    portYIELD_FROM_ISR(woken);
}

// Task 2: Conveyor speed monitoring and reporting.
static void task_conveyor_speed(void *pvParameters) {
    uint32_t prev_count = 0;
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        // Fixed 1 s period without drift (required for a correct speed calculation).
        xTaskDelayUntil(&last_wake, pdMS_TO_TICKS(1000));

        // Check if the system is halted.
        if (g_system_halted) {
            continue;
        }

        // Safely read the part count.
        uint32_t current_count;
        portENTER_CRITICAL(&g_spinlock);
        current_count = g_part_count;
        portEXIT_CRITICAL(&g_spinlock);

        // Parts amount processed in the last second.
        uint32_t delta = current_count - prev_count;
        uint32_t speed_per_minute = delta * 60; // Convert to parts per minute.
        prev_count = current_count;

        if (xSemaphoreTake(g_report_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_report.parts      = current_count;
            s_report.speed_ppm  = speed_per_minute;
            s_report.core_speed = xPortGetCoreID();

            xSemaphoreGive(g_report_mutex);
        }
    }
}

// Task 3: ADC sensor reading and reporting.
static void task_adc_sensor(void *pvParameters) {
    vTaskDelay(pdMS_TO_TICKS(500)); // Initial delay to allow system stabilization.
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        xTaskDelayUntil(&last_wake, pdMS_TO_TICKS(1000));

        if (g_system_halted) {
            continue;
        }

        int adc_raw = 0;

        esp_err_t err = adc_oneshot_read(g_adc_handle, LDR_ADC_CHANNEL, &adc_raw);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "ADC read failed: %s", esp_err_to_name(err));
            continue;
        }

        if (xSemaphoreTake(g_report_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
            continue;
        }

        s_report.adc_raw  = adc_raw;
        s_report.core_adc = xPortGetCoreID();

        const report_t snap = s_report;   // Copy under the mutex, format/log outside of it.

        xSemaphoreGive(g_report_mutex);

        if (!g_system_halted) {
            ESP_LOGI(TAG, "[Core %d] Parts: %lu | Speed: %lu parts/min || [Core %d] ADC Raw: %d",
                 snap.core_speed,
                 (unsigned long) snap.parts,
                 (unsigned long) snap.speed_ppm,
                 snap.core_adc,
                 snap.adc_raw);
        }
    }
}

// Task 4: Emergency stop handling.
static void task_emergency_halt(void *pvParameters) {
    while (1) {
        // Sleep (0% CPU) until the emergency semaphore is given by the ISR.
        if (xSemaphoreTake(g_emergency_semaphore, portMAX_DELAY) == pdTRUE) {
            gpio_set_level(PIN_LED_ALARM, 1); // Turn on the alarm LED.
            ESP_LOGE(TAG, "=== !!! SYSTEM HALTED! (Triggered on Core %d) !!! ===", xPortGetCoreID());
        }
    }
}

static void init_hardware(void) {
    // Initialize LED.
    gpio_config_t led_config = {
        .pin_bit_mask = (1ULL << PIN_LED_ALARM),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    ESP_ERROR_CHECK(gpio_config(&led_config));
    ESP_ERROR_CHECK(gpio_set_level(PIN_LED_ALARM, 0)); // Ensure LED is off initially.

    // Initialize buttons.
    gpio_config_t btn_config = {
        .pin_bit_mask = (1ULL << PIN_BTN_COUNT) | (1ULL << PIN_BTN_STOP),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE
    };
    ESP_ERROR_CHECK(gpio_config(&btn_config));

    // Install ISR service.
    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_BTN_COUNT, btn_count_isr_handler, NULL));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_BTN_STOP, btn_stop_isr_handler, NULL));

    // ADC initialization.
    adc_oneshot_unit_init_cfg_t adc_config = {
        .unit_id = LDR_ADC_UNIT,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&adc_config, &g_adc_handle));

    adc_oneshot_chan_cfg_t chan_config = {
        .bitwidth = ADC_BITWIDTH_DEFAULT, // 12-bit resolution (0 - 4095 range).
        .atten = ADC_ATTEN_DB_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(g_adc_handle, LDR_ADC_CHANNEL, &chan_config));
}


void app_main(void) {
    // Create primitives before interrupts and tasks launch.
    g_report_mutex = xSemaphoreCreateMutex();
    g_emergency_semaphore = xSemaphoreCreateBinary();

    if (g_report_mutex == NULL || g_emergency_semaphore == NULL) {
        ESP_LOGE(TAG, "Failed to create synchronization primitives. Restarting...");
        abort();
    }

    // Task 1: Core 1, Priority 6 - Debounce re-arm.
    assert_task_created(xTaskCreatePinnedToCore(
        task_count_rearm,
        "CountRearm",
        2048,
        NULL,
        6,
        &s_count_rearm_task,
        cpu_app
        ));

    init_hardware();

    // E-stop is edge-triggered: if it is already pressed at boot, no edge will ever come.
    if (gpio_get_level(PIN_BTN_STOP) == 0) {
        portENTER_CRITICAL(&g_spinlock);
        g_system_halted = true;
        portEXIT_CRITICAL(&g_spinlock);
        gpio_intr_disable(PIN_BTN_STOP);
        xSemaphoreGive(g_emergency_semaphore);   // Task 4 will turn on the LED and log.
    }

    // Task 2: Core 0, Priority 5 - Conveyor speed monitoring and reporting.
    assert_task_created(xTaskCreatePinnedToCore(
        task_conveyor_speed,
        "ConveyorTask",
        4096,
        NULL,
        5,
        NULL,
        cpu_pro));

    // Task 3: Core 1, Priority 5 - ADC sensor reading and reporting.
    assert_task_created(xTaskCreatePinnedToCore(
        task_adc_sensor,
        "AdcTask",
        4096,
        NULL,
        5,
        NULL,
        cpu_app));

    // Task 4: Any core, Priority 10 - Emergency stop handling.
    assert_task_created(xTaskCreatePinnedToCore(
        task_emergency_halt,
        "EmergencyTask",
        4096,
        NULL,
        10,
        NULL,
        tskNO_AFFINITY));

    ESP_LOGI(TAG, "Conveyor system started! Press BTN1 to count parts, BTN2 for Emergency Stop.");
}
