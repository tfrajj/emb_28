#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_rom_crc.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

/* ============================================================================
 * Hardware Pin Assignments (ESP32-S3-DevKitC-1)
 * All inputs use RTC GPIOs (0..21) for Deep Sleep EXT1 wakeup support.
 * ============================================================================ */
#define PIN_REQ_A       GPIO_NUM_4
#define PIN_REQ_B       GPIO_NUM_5
#define PIN_DOOR_A      GPIO_NUM_6
#define PIN_DOOR_B      GPIO_NUM_7
#define PIN_SERVICE     GPIO_NUM_15

#define PIN_LOCK_A      GPIO_NUM_8
#define PIN_LOCK_B      GPIO_NUM_9
#define PIN_CYCLE       GPIO_NUM_10
#define PIN_ALARM       GPIO_NUM_11
#define PIN_HEART       GPIO_NUM_12

/* ============================================================================
 * Timing Constants (ms)
 * ============================================================================ */
#define DEBOUNCE_MS             20U
#define FSM_ACTIVE_TICK_MS      10U
#define UNLOCK_TIMEOUT_MS       10000U
#define DECONTAM_DURATION_MS    5000U
#define OPEN_WARN_TIMEOUT_MS    20000U
#define EMERGENCY_HOLD_MS       2000U
#define SERVICE_RESET_HOLD_MS   3000U
#define SLEEP_INACTIVITY_MS     60000U

#define HEART_ON_MS             100U
#define HEART_OFF_MS            900U
#define CYCLE_HALF_PERIOD_MS    250U   /* 2 Hz */
#define WARN_HALF_PERIOD_MS     500U   /* 1 Hz */
#define BREACH_HALF_PERIOD_MS   100U   /* 5 Hz */

/* ============================================================================
 * Task Configuration (Static Allocation Only)
 * ============================================================================ */
#define HEART_TASK_PRIO         5
#define FSM_TASK_PRIO           4
#define LOG_TASK_PRIO           2

#define HEART_STACK_BYTES       2048U
#define FSM_STACK_BYTES         4096U
#define LOG_STACK_BYTES         4096U

#define LOG_QUEUE_LEN           48U
#define LOG_RING_CAP            32U
#define RTC_STORE_MAGIC         0xB101AB42UL

#define NOTIF_GPIO_EDGE         (1UL << 0)

/* ============================================================================
 * Types & State Definitions
 * ============================================================================ */
typedef enum {
    IN_REQ_A = 0,
    IN_REQ_B,
    IN_DOOR_A,
    IN_DOOR_B,
    IN_SERVICE,
    IN_COUNT
} input_id_t;

typedef enum {
    STATE_IDLE = 0,
    STATE_UNLOCKED_A,
    STATE_UNLOCKED_B,
    STATE_OPEN_A,
    STATE_OPEN_B,
    STATE_DECONTAM,
    STATE_ALARM_BREACH,
    STATE_EMERGENCY
} fsm_state_t;

typedef enum {
    PEND_NONE = 0,
    PEND_A,
    PEND_B
} pending_req_t;

typedef enum {
    EVT_BOOT_COLD = 0,
    EVT_WAKE_REQ_A,
    EVT_WAKE_REQ_B,
    EVT_WAKE_DOOR_A,
    EVT_WAKE_DOOR_B,
    EVT_WAKE_OTHER,
    EVT_REQ_A,
    EVT_REQ_B,
    EVT_UNLOCK_A,
    EVT_UNLOCK_B,
    EVT_AUTO_LOCK_A,
    EVT_AUTO_LOCK_B,
    EVT_OPEN_A,
    EVT_OPEN_B,
    EVT_CLOSE_A,
    EVT_CLOSE_B,
    EVT_LOCK_A,
    EVT_LOCK_B,
    EVT_CYCLE_START,
    EVT_CYCLE_DONE,
    EVT_WARN_OPEN_A,
    EVT_WARN_OPEN_B,
    EVT_ALARM_BREACH_A,
    EVT_ALARM_BREACH_B,
    EVT_EMERGENCY_OPEN,
    EVT_ALARM_RESET,
    EVT_RESET_REJECTED_OPEN,
    EVT_SLEEP_ENTER
} event_type_t;

typedef struct {
    uint32_t timestamp_ms;
    uint8_t event_type;
} log_entry_t;

typedef struct {
    bool is_report;
    log_entry_t entry;
    fsm_state_t state_snapshot;
} log_msg_t;

typedef struct {
    uint32_t magic;
    uint32_t cycles_count;
    uint32_t alarms_count;
    uint32_t sleeps_count;
    uint32_t head;
    uint32_t count;
    uint32_t last_timestamp_ms;
    log_entry_t entries[LOG_RING_CAP];
    uint32_t crc32;
} rtc_store_t;

typedef struct {
    gpio_num_t pin;
    bool raw_active;
    bool stable_active;
    bool debouncing;
    uint64_t last_edge_ms;
} input_debounce_t;

/* ============================================================================
 * Static Buffers & Handles (Zero Dynamic Allocation After Startup)
 * ============================================================================ */
static RTC_NOINIT_ATTR rtc_store_t s_rtc;

static StaticTask_t s_heart_tcb;
static StackType_t s_heart_stack[HEART_STACK_BYTES / sizeof(StackType_t)];
static TaskHandle_t s_heart_handle = NULL;

static StaticTask_t s_fsm_tcb;
static StackType_t s_fsm_stack[FSM_STACK_BYTES / sizeof(StackType_t)];
static TaskHandle_t s_fsm_handle = NULL;

static StaticTask_t s_log_tcb;
static StackType_t s_log_stack[LOG_STACK_BYTES / sizeof(StackType_t)];
static TaskHandle_t s_log_handle = NULL;

static StaticQueue_t s_log_queue_ctrl;
static uint8_t s_log_queue_storage[LOG_QUEUE_LEN * sizeof(log_msg_t)];
static QueueHandle_t s_log_queue = NULL;

static portMUX_TYPE s_rtc_mux = portMUX_INITIALIZER_UNLOCKED;

static char s_stdout_buf[256];

static const gpio_num_t s_input_pins[IN_COUNT] = {
    PIN_REQ_A,
    PIN_REQ_B,
    PIN_DOOR_A,
    PIN_DOOR_B,
    PIN_SERVICE
};

static const gpio_num_t s_output_pins[5] = {
    PIN_LOCK_A,
    PIN_LOCK_B,
    PIN_CYCLE,
    PIN_ALARM,
    PIN_HEART
};

/* ============================================================================
 * Helpers: Names, Monotonic Time, RTC Integrity
 * ============================================================================ */
static const char *state_name(fsm_state_t st)
{
    switch (st) {
    case STATE_IDLE:         return "IDLE";
    case STATE_UNLOCKED_A:   return "UNLOCKED_A";
    case STATE_UNLOCKED_B:   return "UNLOCKED_B";
    case STATE_OPEN_A:       return "OPEN_A";
    case STATE_OPEN_B:       return "OPEN_B";
    case STATE_DECONTAM:     return "DECONTAM";
    case STATE_ALARM_BREACH: return "ALARM_BREACH";
    case STATE_EMERGENCY:    return "EMERGENCY";
    default:                 return "UNKNOWN";
    }
}

static const char *event_name(event_type_t evt)
{
    switch (evt) {
    case EVT_BOOT_COLD:           return "BOOT_COLD";
    case EVT_WAKE_REQ_A:          return "WAKE_BY_REQ_A";
    case EVT_WAKE_REQ_B:          return "WAKE_BY_REQ_B";
    case EVT_WAKE_DOOR_A:         return "WAKE_BY_DOOR_A";
    case EVT_WAKE_DOOR_B:         return "WAKE_BY_DOOR_B";
    case EVT_WAKE_OTHER:          return "WAKE_BY_OTHER";
    case EVT_REQ_A:               return "REQ_A";
    case EVT_REQ_B:               return "REQ_B";
    case EVT_UNLOCK_A:            return "UNLOCK_A";
    case EVT_UNLOCK_B:            return "UNLOCK_B";
    case EVT_AUTO_LOCK_A:         return "AUTO_LOCK_A_TIMEOUT";
    case EVT_AUTO_LOCK_B:         return "AUTO_LOCK_B_TIMEOUT";
    case EVT_OPEN_A:              return "DOOR_A_OPEN";
    case EVT_OPEN_B:              return "DOOR_B_OPEN";
    case EVT_CLOSE_A:             return "DOOR_A_CLOSE";
    case EVT_CLOSE_B:             return "DOOR_B_CLOSE";
    case EVT_LOCK_A:              return "LOCK_A";
    case EVT_LOCK_B:              return "LOCK_B";
    case EVT_CYCLE_START:         return "DECONTAM_START";
    case EVT_CYCLE_DONE:          return "DECONTAM_DONE";
    case EVT_WARN_OPEN_A:         return "WARN_DOOR_A_OPEN_20S";
    case EVT_WARN_OPEN_B:         return "WARN_DOOR_B_OPEN_20S";
    case EVT_ALARM_BREACH_A:      return "ALARM_BREACH_DOOR_A";
    case EVT_ALARM_BREACH_B:      return "ALARM_BREACH_DOOR_B";
    case EVT_EMERGENCY_OPEN:      return "EMERGENCY_OPEN_ALL";
    case EVT_ALARM_RESET:         return "SERVICE_RESET_NORMAL";
    case EVT_RESET_REJECTED_OPEN: return "RESET_REJECTED_DOOR_OPEN";
    case EVT_SLEEP_ENTER:         return "DEEP_SLEEP_ENTER";
    default:                      return "UNKNOWN_EVENT";
    }
}

static uint64_t awake_ms(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000LL);
}

static uint32_t rtc_now_ms_locked(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    uint64_t ms = ((uint64_t)tv.tv_sec * 1000ULL) + ((uint64_t)tv.tv_usec / 1000ULL);
    uint32_t ts = (uint32_t)ms;
    if (ts < s_rtc.last_timestamp_ms) {
        ts = s_rtc.last_timestamp_ms;
    }
    return ts;
}

static uint32_t rtc_compute_crc(const rtc_store_t *store)
{
    return esp_rom_crc32_le(0, (const uint8_t *)store, offsetof(rtc_store_t, crc32));
}

static void rtc_store_commit_locked(void)
{
    s_rtc.crc32 = rtc_compute_crc(&s_rtc);
}

static bool rtc_store_init_or_recover(void)
{
    taskENTER_CRITICAL(&s_rtc_mux);
    bool valid = (s_rtc.magic == RTC_STORE_MAGIC) &&
                 (s_rtc.head < LOG_RING_CAP) &&
                 (s_rtc.count <= LOG_RING_CAP) &&
                 (s_rtc.crc32 == rtc_compute_crc(&s_rtc));

    if (!valid) {
        memset(&s_rtc, 0, sizeof(s_rtc));
        s_rtc.magic = RTC_STORE_MAGIC;
        rtc_store_commit_locked();
    }
    taskEXIT_CRITICAL(&s_rtc_mux);
    return valid;
}

static void rtc_record_event_ex(event_type_t evt, fsm_state_t current_state,
                                bool inc_cycle, bool inc_alarm, bool inc_sleep)
{
    log_entry_t entry;

    taskENTER_CRITICAL(&s_rtc_mux);
    uint32_t ts = rtc_now_ms_locked();
    s_rtc.last_timestamp_ms = ts;

    if (inc_cycle) {
        s_rtc.cycles_count++;
    }
    if (inc_alarm) {
        s_rtc.alarms_count++;
    }
    if (inc_sleep) {
        s_rtc.sleeps_count++;
    }

    entry.timestamp_ms = ts;
    entry.event_type = (uint8_t)evt;

    s_rtc.entries[s_rtc.head] = entry;
    s_rtc.head = (s_rtc.head + 1U) % LOG_RING_CAP;
    if (s_rtc.count < LOG_RING_CAP) {
        s_rtc.count++;
    }
    rtc_store_commit_locked();
    taskEXIT_CRITICAL(&s_rtc_mux);

    if (s_log_queue != NULL) {
        log_msg_t msg = {
            .is_report = false,
            .entry = entry,
            .state_snapshot = current_state
        };
        (void)xQueueSend(s_log_queue, &msg, 0);
    }
}

static void record_event(event_type_t evt, fsm_state_t current_state)
{
    rtc_record_event_ex(evt, current_state, false, false, false);
}

/* ============================================================================
 * GPIO ISR & Hardware Output Safety Driver
 * ============================================================================ */
static void IRAM_ATTR gpio_edge_isr(void *arg)
{
    (void)arg;
    BaseType_t higher_woken = pdFALSE;
    if (s_fsm_handle != NULL) {
        xTaskNotifyFromISR(s_fsm_handle, NOTIF_GPIO_EDGE, eSetBits, &higher_woken);
        portYIELD_FROM_ISR(higher_woken);
    }
}

/*
 * Enforces the primary airlock safety invariant:
 * LOCK_A and LOCK_B can never both be unlocked (0) outside STATE_EMERGENCY.
 */
static void apply_outputs(fsm_state_t state, bool lock_a, bool lock_b, bool cycle_led, bool alarm_led)
{
    if (state != STATE_EMERGENCY && !lock_a && !lock_b) {
        lock_a = true;
        lock_b = true;
    }
    gpio_set_level(PIN_LOCK_A, lock_a ? 1 : 0);
    gpio_set_level(PIN_LOCK_B, lock_b ? 1 : 0);
    gpio_set_level(PIN_CYCLE, cycle_led ? 1 : 0);
    gpio_set_level(PIN_ALARM, alarm_led ? 1 : 0);
}

static bool read_pin_active(gpio_num_t pin)
{
    return gpio_get_level(pin) == 0;
}

static void init_gpio_hardware(void)
{
    /* Pre-set fail-safe output levels and configure drivers before releasing sleep hold */
    gpio_set_level(PIN_LOCK_A, 1);
    gpio_set_level(PIN_LOCK_B, 1);
    gpio_set_level(PIN_CYCLE, 0);
    gpio_set_level(PIN_ALARM, 0);
    gpio_set_level(PIN_HEART, 0);

    const gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << PIN_LOCK_A) |
                        (1ULL << PIN_LOCK_B) |
                        (1ULL << PIN_CYCLE) |
                        (1ULL << PIN_ALARM) |
                        (1ULL << PIN_HEART),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    ESP_ERROR_CHECK(gpio_config(&out_cfg));

    gpio_deep_sleep_hold_dis();
    for (size_t i = 0; i < sizeof(s_output_pins) / sizeof(s_output_pins[0]); i++) {
        gpio_hold_dis(s_output_pins[i]);
    }

    /* Return RTC input pads to digital GPIO mode after possible Deep Sleep */
    for (size_t i = 0; i < IN_COUNT; i++) {
        rtc_gpio_deinit(s_input_pins[i]);
    }

    const gpio_config_t in_cfg = {
        .pin_bit_mask = (1ULL << PIN_REQ_A) |
                        (1ULL << PIN_REQ_B) |
                        (1ULL << PIN_DOOR_A) |
                        (1ULL << PIN_DOOR_B) |
                        (1ULL << PIN_SERVICE),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE
    };
    ESP_ERROR_CHECK(gpio_config(&in_cfg));

    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    for (size_t i = 0; i < IN_COUNT; i++) {
        ESP_ERROR_CHECK(gpio_isr_handler_add(s_input_pins[i], gpio_edge_isr, NULL));
    }
}

/* ============================================================================
 * Deep Sleep Entry
 * ============================================================================ */
static bool try_enter_deep_sleep(fsm_state_t state)
{
    /* Final check before committing to sleep so no edge is missed */
    if (read_pin_active(PIN_REQ_A) || read_pin_active(PIN_REQ_B) ||
        read_pin_active(PIN_DOOR_A) || read_pin_active(PIN_DOOR_B) ||
        read_pin_active(PIN_SERVICE)) {
        return false;
    }

    rtc_record_event_ex(EVT_SLEEP_ENTER, state, false, false, true);

    if (s_heart_handle != NULL) {
        vTaskSuspend(s_heart_handle);
    }
    gpio_set_level(PIN_HEART, 0);
    gpio_set_level(PIN_CYCLE, 0);
    gpio_set_level(PIN_ALARM, 0);

    /* Allow log_task to flush EVT_SLEEP_ENTER cleanly */
    for (int i = 0; i < 20; i++) {
        if (uxQueueMessagesWaiting(s_log_queue) == 0) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    vTaskDelay(pdMS_TO_TICKS(30));
    fflush(stdout);
    (void)uart_wait_tx_idle_polling(CONFIG_ESP_CONSOLE_UART_NUM);

    /* Detach interrupts before reconfiguring pins for RTC EXT1 wakeup */
    for (size_t i = 0; i < IN_COUNT; i++) {
        gpio_intr_disable(s_input_pins[i]);
    }

    /* Turn off LED outputs during sleep to save battery; fail-secure locks stay closed */
    gpio_set_level(PIN_LOCK_A, 0);
    gpio_set_level(PIN_LOCK_B, 0);
    for (size_t i = 0; i < sizeof(s_output_pins) / sizeof(s_output_pins[0]); i++) {
        gpio_hold_en(s_output_pins[i]);
    }
    gpio_deep_sleep_hold_en();

    static const gpio_num_t wake_pins[4] = {
        PIN_REQ_A, PIN_REQ_B, PIN_DOOR_A, PIN_DOOR_B
    };
    uint64_t ext1_mask = 0;
    for (size_t i = 0; i < 4; i++) {
        rtc_gpio_init(wake_pins[i]);
        rtc_gpio_set_direction(wake_pins[i], RTC_GPIO_MODE_INPUT_ONLY);
        rtc_gpio_pullup_en(wake_pins[i]);
        rtc_gpio_pulldown_dis(wake_pins[i]);
        ext1_mask |= (1ULL << wake_pins[i]);
    }

    ESP_ERROR_CHECK(esp_sleep_enable_ext1_wakeup_io(ext1_mask, ESP_EXT1_WAKEUP_ANY_LOW));
    esp_deep_sleep_start();
    return true;
}

/* ============================================================================
 * Heartbeat Task (Priority 5)
 * Exact 100 ms ON / 900 ms OFF period via vTaskDelayUntil (zero cumulative drift)
 * ============================================================================ */
static void heart_task(void *arg)
{
    (void)arg;
    TickType_t last_wake = xTaskGetTickCount();

    for (;;) {
        gpio_set_level(PIN_HEART, 1);
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(HEART_ON_MS));

        gpio_set_level(PIN_HEART, 0);
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(HEART_OFF_MS));
    }
}

/* ============================================================================
 * Log & Report Task (Priority 2)
 * Sole writer to stdout: guarantees atomic lines and zero interleaving.
 * ============================================================================ */
static void print_service_report(fsm_state_t current_state)
{
    rtc_store_t snap;
    uint32_t now_ts;

    taskENTER_CRITICAL(&s_rtc_mux);
    snap = s_rtc;
    now_ts = rtc_now_ms_locked();
    taskEXIT_CRITICAL(&s_rtc_mux);

    uint32_t valid_count = snap.count;
    if (valid_count > LOG_RING_CAP) {
        valid_count = LOG_RING_CAP;
    }

    printf("\n==================== AIRLOCK SERVICE REPORT ====================\n");
    printf("State: %s | Uptime(RTC): %" PRIu32 " ms\n", state_name(current_state), now_ts);
    printf("Counters: cycles=%" PRIu32 ", alarms=%" PRIu32 ", sleeps=%" PRIu32 "\n",
           snap.cycles_count, snap.alarms_count, snap.sleeps_count);
    printf("Heap: free=%" PRIu32 " B, min_free=%" PRIu32 " B\n",
           (uint32_t)esp_get_free_heap_size(),
           (uint32_t)esp_get_minimum_free_heap_size());

    UBaseType_t hwm_heart = uxTaskGetStackHighWaterMark(s_heart_handle);
    UBaseType_t hwm_fsm = uxTaskGetStackHighWaterMark(s_fsm_handle);
    UBaseType_t hwm_log = uxTaskGetStackHighWaterMark(NULL);
    printf("Stacks free (HWM): heart=%u/%u B, fsm=%u/%u B, log=%u/%u B\n",
           (unsigned)(hwm_heart * sizeof(StackType_t)), (unsigned)HEART_STACK_BYTES,
           (unsigned)(hwm_fsm * sizeof(StackType_t)), (unsigned)FSM_STACK_BYTES,
           (unsigned)(hwm_log * sizeof(StackType_t)), (unsigned)LOG_STACK_BYTES);

    printf("Event log (%" PRIu32 " entries, oldest -> newest):\n", valid_count);
    uint32_t start = (snap.count < LOG_RING_CAP) ? 0U : snap.head;
    for (uint32_t i = 0; i < valid_count; i++) {
        uint32_t idx = (start + i) % LOG_RING_CAP;
        printf("  [%02" PRIu32 "] %8" PRIu32 " ms : %s\n",
               i + 1U,
               snap.entries[idx].timestamp_ms,
               event_name((event_type_t)snap.entries[idx].event_type));
    }
    printf("================================================================\n\n");
    fflush(stdout);
}

static void log_task(void *arg)
{
    (void)arg;
    log_msg_t msg;

    for (;;) {
        if (xQueueReceive(s_log_queue, &msg, portMAX_DELAY) == pdTRUE) {
            if (msg.is_report) {
                print_service_report(msg.state_snapshot);
            } else {
                printf("[%8" PRIu32 " ms] [%-10s] %s\n",
                       msg.entry.timestamp_ms,
                       state_name(msg.state_snapshot),
                       event_name((event_type_t)msg.entry.event_type));
                fflush(stdout);
            }
        }
    }
}

/* ============================================================================
 * FSM & Input Debounce Task (Priority 4)
 * ============================================================================ */
typedef struct {
    fsm_state_t initial_state;
} boot_context_t;

static boot_context_t s_boot_ctx;

static void fsm_task(void *arg)
{
    const boot_context_t *boot = (const boot_context_t *)arg;

    fsm_state_t state = boot->initial_state;
    pending_req_t pending_req = PEND_NONE;
    uint64_t now_ms = awake_ms();
    uint64_t state_enter_ms = now_ms;
    uint64_t last_activity_ms = now_ms;
    bool open_warned = false;

    input_debounce_t inputs[IN_COUNT];
    for (size_t i = 0; i < IN_COUNT; i++) {
        bool lvl = read_pin_active(s_input_pins[i]);
        inputs[i].pin = s_input_pins[i];
        inputs[i].raw_active = lvl;
        inputs[i].stable_active = lvl;
        inputs[i].debouncing = false;
        inputs[i].last_edge_ms = now_ms;
    }

    bool both_req_holding = inputs[IN_REQ_A].stable_active && inputs[IN_REQ_B].stable_active;
    uint64_t both_req_since_ms = now_ms;
    bool emergency_hold_handled = false;

    bool service_holding = inputs[IN_SERVICE].stable_active;
    uint64_t service_since_ms = now_ms;
    bool service_long_handled = false;

    for (;;) {
        now_ms = awake_ms();

        /* 1. Sample raw pins & advance 20 ms debouncer */
        bool rose[IN_COUNT] = {false};
        bool fell[IN_COUNT] = {false};
        bool any_debouncing = false;

        for (size_t i = 0; i < IN_COUNT; i++) {
            bool raw = read_pin_active(inputs[i].pin);
            if (raw != inputs[i].raw_active) {
                inputs[i].raw_active = raw;
                inputs[i].last_edge_ms = now_ms;
                inputs[i].debouncing = (raw != inputs[i].stable_active);
            } else if (inputs[i].debouncing) {
                if ((now_ms - inputs[i].last_edge_ms) >= DEBOUNCE_MS) {
                    inputs[i].debouncing = false;
                    if (inputs[i].raw_active != inputs[i].stable_active) {
                        inputs[i].stable_active = inputs[i].raw_active;
                        if (inputs[i].stable_active) {
                            rose[i] = true;
                        } else {
                            fell[i] = true;
                        }
                        last_activity_ms = now_ms;
                    }
                }
            }
            if (inputs[i].debouncing) {
                any_debouncing = true;
            }
        }

        const bool door_a_open = inputs[IN_DOOR_A].stable_active;
        const bool door_b_open = inputs[IN_DOOR_B].stable_active;
        const bool req_a_held = inputs[IN_REQ_A].stable_active;
        const bool req_b_held = inputs[IN_REQ_B].stable_active;
        const bool service_held = inputs[IN_SERVICE].stable_active;

        /* 2. Detect SERVICE short press vs 3 s reset hold */
        if (rose[IN_SERVICE]) {
            service_holding = true;
            service_since_ms = now_ms;
            service_long_handled = false;
        }
        if (service_holding && service_held && !service_long_handled) {
            if ((now_ms - service_since_ms) >= SERVICE_RESET_HOLD_MS) {
                service_long_handled = true;
                last_activity_ms = now_ms;
                if (state == STATE_ALARM_BREACH || state == STATE_EMERGENCY) {
                    if (door_a_open || door_b_open) {
                        record_event(EVT_RESET_REJECTED_OPEN, state);
                    } else {
                        state = STATE_IDLE;
                        state_enter_ms = now_ms;
                        pending_req = PEND_NONE;
                        open_warned = false;
                        record_event(EVT_ALARM_RESET, state);
                    }
                }
            }
        }
        if (fell[IN_SERVICE]) {
            if (service_holding && !service_long_handled && s_log_queue != NULL) {
                log_msg_t rpt = {
                    .is_report = true,
                    .state_snapshot = state
                };
                (void)xQueueSend(s_log_queue, &rpt, 0);
            }
            service_holding = false;
            service_long_handled = false;
        }

        /* 3. Detect simultaneous REQ_A + REQ_B 2 s hold (Emergency Open) */
        if (req_a_held && req_b_held) {
            if (!both_req_holding) {
                both_req_holding = true;
                both_req_since_ms = now_ms;
                emergency_hold_handled = false;
            } else if (!emergency_hold_handled &&
                       (now_ms - both_req_since_ms) >= EMERGENCY_HOLD_MS) {
                emergency_hold_handled = true;
                last_activity_ms = now_ms;
                if (state != STATE_EMERGENCY) {
                    state = STATE_EMERGENCY;
                    state_enter_ms = now_ms;
                    pending_req = PEND_NONE;
                    open_warned = false;
                    record_event(EVT_EMERGENCY_OPEN, state);
                }
            }
        } else {
            both_req_holding = false;
            emergency_hold_handled = false;
        }

        /* 4. Immediate Breach Detection (highest priority security check) */
        if (state != STATE_EMERGENCY && state != STATE_ALARM_BREACH) {
            bool lock_a_now = (state != STATE_UNLOCKED_A && state != STATE_OPEN_A);
            bool lock_b_now = (state != STATE_UNLOCKED_B && state != STATE_OPEN_B);

            if (door_a_open && lock_a_now) {
                state = STATE_ALARM_BREACH;
                state_enter_ms = now_ms;
                pending_req = PEND_NONE;
                open_warned = false;
                rtc_record_event_ex(EVT_ALARM_BREACH_A, state, false, true, false);
                last_activity_ms = now_ms;
            } else if (door_b_open && lock_b_now) {
                state = STATE_ALARM_BREACH;
                state_enter_ms = now_ms;
                pending_req = PEND_NONE;
                open_warned = false;
                rtc_record_event_ex(EVT_ALARM_BREACH_B, state, false, true, false);
                last_activity_ms = now_ms;
            }
        }

        /* 5. Main Airlock FSM Transitions */
        switch (state) {
        case STATE_IDLE:
            if (pending_req == PEND_A) {
                pending_req = PEND_NONE;
                state = STATE_UNLOCKED_A;
                state_enter_ms = now_ms;
                record_event(EVT_UNLOCK_A, state);
                last_activity_ms = now_ms;
            } else if (pending_req == PEND_B) {
                pending_req = PEND_NONE;
                state = STATE_UNLOCKED_B;
                state_enter_ms = now_ms;
                record_event(EVT_UNLOCK_B, state);
                last_activity_ms = now_ms;
            } else if (rose[IN_REQ_A]) {
                record_event(EVT_REQ_A, state);
                state = STATE_UNLOCKED_A;
                state_enter_ms = now_ms;
                record_event(EVT_UNLOCK_A, state);
                last_activity_ms = now_ms;
            } else if (rose[IN_REQ_B]) {
                record_event(EVT_REQ_B, state);
                state = STATE_UNLOCKED_B;
                state_enter_ms = now_ms;
                record_event(EVT_UNLOCK_B, state);
                last_activity_ms = now_ms;
            }
            break;

        case STATE_UNLOCKED_A:
            if (rose[IN_REQ_B] && pending_req == PEND_NONE) {
                pending_req = PEND_B;
                record_event(EVT_REQ_B, state);
            }
            if (door_a_open) {
                state = STATE_OPEN_A;
                state_enter_ms = now_ms;
                open_warned = false;
                record_event(EVT_OPEN_A, state);
                last_activity_ms = now_ms;
            } else if ((now_ms - state_enter_ms) >= UNLOCK_TIMEOUT_MS) {
                state = STATE_IDLE;
                state_enter_ms = now_ms;
                record_event(EVT_AUTO_LOCK_A, state);
                last_activity_ms = now_ms;
            }
            break;

        case STATE_UNLOCKED_B:
            if (rose[IN_REQ_A] && pending_req == PEND_NONE) {
                pending_req = PEND_A;
                record_event(EVT_REQ_A, state);
            }
            if (door_b_open) {
                state = STATE_OPEN_B;
                state_enter_ms = now_ms;
                open_warned = false;
                record_event(EVT_OPEN_B, state);
                last_activity_ms = now_ms;
            } else if ((now_ms - state_enter_ms) >= UNLOCK_TIMEOUT_MS) {
                state = STATE_IDLE;
                state_enter_ms = now_ms;
                record_event(EVT_AUTO_LOCK_B, state);
                last_activity_ms = now_ms;
            }
            break;

        case STATE_OPEN_A:
            if (rose[IN_REQ_B] && pending_req == PEND_NONE) {
                pending_req = PEND_B;
                record_event(EVT_REQ_B, state);
            }
            if (!door_a_open) {
                record_event(EVT_CLOSE_A, state);
                state = STATE_DECONTAM;
                state_enter_ms = now_ms;
                open_warned = false;
                record_event(EVT_LOCK_A, state);
                record_event(EVT_CYCLE_START, state);
                last_activity_ms = now_ms;
            } else if (!open_warned && (now_ms - state_enter_ms) >= OPEN_WARN_TIMEOUT_MS) {
                open_warned = true;
                record_event(EVT_WARN_OPEN_A, state);
                last_activity_ms = now_ms;
            }
            break;

        case STATE_OPEN_B:
            if (rose[IN_REQ_A] && pending_req == PEND_NONE) {
                pending_req = PEND_A;
                record_event(EVT_REQ_A, state);
            }
            if (!door_b_open) {
                record_event(EVT_CLOSE_B, state);
                state = STATE_DECONTAM;
                state_enter_ms = now_ms;
                open_warned = false;
                record_event(EVT_LOCK_B, state);
                record_event(EVT_CYCLE_START, state);
                last_activity_ms = now_ms;
            } else if (!open_warned && (now_ms - state_enter_ms) >= OPEN_WARN_TIMEOUT_MS) {
                open_warned = true;
                record_event(EVT_WARN_OPEN_B, state);
                last_activity_ms = now_ms;
            }
            break;

        case STATE_DECONTAM:
            if (rose[IN_REQ_A] && pending_req == PEND_NONE) {
                pending_req = PEND_A;
                record_event(EVT_REQ_A, state);
            } else if (rose[IN_REQ_B] && pending_req == PEND_NONE) {
                pending_req = PEND_B;
                record_event(EVT_REQ_B, state);
            }

            if ((now_ms - state_enter_ms) >= DECONTAM_DURATION_MS) {
                rtc_record_event_ex(EVT_CYCLE_DONE, STATE_IDLE, true, false, false);
                last_activity_ms = now_ms;

                if (pending_req == PEND_A) {
                    pending_req = PEND_NONE;
                    state = STATE_UNLOCKED_A;
                    state_enter_ms = now_ms;
                    record_event(EVT_UNLOCK_A, state);
                } else if (pending_req == PEND_B) {
                    pending_req = PEND_NONE;
                    state = STATE_UNLOCKED_B;
                    state_enter_ms = now_ms;
                    record_event(EVT_UNLOCK_B, state);
                } else {
                    state = STATE_IDLE;
                    state_enter_ms = now_ms;
                }
            }
            break;

        case STATE_ALARM_BREACH:
        case STATE_EMERGENCY:
            /* Exit handled in SERVICE 3s hold block above */
            break;
        }

        /* 6. Drive Outputs According to Current State & Blink Timers */
        bool out_lock_a = true;
        bool out_lock_b = true;
        bool out_cycle = false;
        bool out_alarm = false;

        switch (state) {
        case STATE_IDLE:
            break;
        case STATE_UNLOCKED_A:
        case STATE_OPEN_A:
            out_lock_a = false;
            if (state == STATE_OPEN_A && open_warned) {
                uint64_t elapsed = now_ms - state_enter_ms - OPEN_WARN_TIMEOUT_MS;
                out_alarm = ((elapsed / WARN_HALF_PERIOD_MS) % 2ULL) == 0ULL;
            }
            break;
        case STATE_UNLOCKED_B:
        case STATE_OPEN_B:
            out_lock_b = false;
            if (state == STATE_OPEN_B && open_warned) {
                uint64_t elapsed = now_ms - state_enter_ms - OPEN_WARN_TIMEOUT_MS;
                out_alarm = ((elapsed / WARN_HALF_PERIOD_MS) % 2ULL) == 0ULL;
            }
            break;
        case STATE_DECONTAM: {
            uint64_t elapsed = now_ms - state_enter_ms;
            out_cycle = ((elapsed / CYCLE_HALF_PERIOD_MS) % 2ULL) == 0ULL;
            break;
        }
        case STATE_ALARM_BREACH: {
            uint64_t elapsed = now_ms - state_enter_ms;
            out_alarm = ((elapsed / BREACH_HALF_PERIOD_MS) % 2ULL) == 0ULL;
            break;
        }
        case STATE_EMERGENCY:
            out_lock_a = false;
            out_lock_b = false;
            out_alarm = true;
            break;
        }

        apply_outputs(state, out_lock_a, out_lock_b, out_cycle, out_alarm);

        /* 7. Deep Sleep Check (60 s idle, doors closed, no alarm, no held buttons) */
        bool ready_for_sleep = (state == STATE_IDLE) &&
                               (pending_req == PEND_NONE) &&
                               !any_debouncing &&
                               !door_a_open && !door_b_open &&
                               !req_a_held && !req_b_held && !service_held;

        if (ready_for_sleep && (now_ms - last_activity_ms) >= SLEEP_INACTIVITY_MS) {
            if (!try_enter_deep_sleep(state)) {
                last_activity_ms = awake_ms();
            }
        }

        /* 8. Sleep Until Next GPIO Edge or Next Active Timer Tick (No Busy-Wait) */
        TickType_t wait_ticks;
        if (ready_for_sleep) {
            uint64_t elapsed_idle = now_ms - last_activity_ms;
            uint64_t remain_ms = (elapsed_idle < SLEEP_INACTIVITY_MS)
                                     ? (SLEEP_INACTIVITY_MS - elapsed_idle)
                                     : FSM_ACTIVE_TICK_MS;
            if (remain_ms < FSM_ACTIVE_TICK_MS) {
                remain_ms = FSM_ACTIVE_TICK_MS;
            }
            wait_ticks = pdMS_TO_TICKS(remain_ms);
            if (wait_ticks == 0) {
                wait_ticks = 1;
            }
        } else {
            wait_ticks = pdMS_TO_TICKS(FSM_ACTIVE_TICK_MS);
        }

        uint32_t notif = 0;
        (void)xTaskNotifyWait(0, UINT32_MAX, &notif, wait_ticks);
    }
}

/* ============================================================================
 * Application Entry Point
 * ============================================================================ */
void app_main(void)
{
    /* Static line buffer prevents newlib stdio from calling malloc later */
    (void)setvbuf(stdout, s_stdout_buf, _IOLBF, sizeof(s_stdout_buf));

    bool rtc_ok = rtc_store_init_or_recover();
    esp_sleep_wakeup_cause_t wake_cause = esp_sleep_get_wakeup_cause();
    uint64_t wake_mask = (wake_cause == ESP_SLEEP_WAKEUP_EXT1)
                             ? esp_sleep_get_ext1_wakeup_status()
                             : 0ULL;

    init_gpio_hardware();

    s_log_queue = xQueueCreateStatic(LOG_QUEUE_LEN,
                                     sizeof(log_msg_t),
                                     s_log_queue_storage,
                                     &s_log_queue_ctrl);

    /* Determine initial FSM state and log wakeup reason as the first entry */
    memset(&s_boot_ctx, 0, sizeof(s_boot_ctx));
    s_boot_ctx.initial_state = STATE_IDLE;

    if (wake_cause == ESP_SLEEP_WAKEUP_EXT1) {
        if ((wake_mask & (1ULL << PIN_DOOR_A)) || read_pin_active(PIN_DOOR_A)) {
            record_event(EVT_WAKE_DOOR_A, STATE_ALARM_BREACH);
            s_boot_ctx.initial_state = STATE_ALARM_BREACH;
            rtc_record_event_ex(EVT_ALARM_BREACH_A, STATE_ALARM_BREACH, false, true, false);
        } else if ((wake_mask & (1ULL << PIN_DOOR_B)) || read_pin_active(PIN_DOOR_B)) {
            record_event(EVT_WAKE_DOOR_B, STATE_ALARM_BREACH);
            s_boot_ctx.initial_state = STATE_ALARM_BREACH;
            rtc_record_event_ex(EVT_ALARM_BREACH_B, STATE_ALARM_BREACH, false, true, false);
        } else if (wake_mask & (1ULL << PIN_REQ_A)) {
            record_event(EVT_WAKE_REQ_A, STATE_IDLE);
            s_boot_ctx.initial_state = STATE_UNLOCKED_A;
            record_event(EVT_REQ_A, STATE_IDLE);
            record_event(EVT_UNLOCK_A, STATE_UNLOCKED_A);
        } else if (wake_mask & (1ULL << PIN_REQ_B)) {
            record_event(EVT_WAKE_REQ_B, STATE_IDLE);
            s_boot_ctx.initial_state = STATE_UNLOCKED_B;
            record_event(EVT_REQ_B, STATE_IDLE);
            record_event(EVT_UNLOCK_B, STATE_UNLOCKED_B);
        } else {
            record_event(EVT_WAKE_OTHER, STATE_IDLE);
        }
    } else {
        (void)rtc_ok;
        record_event(EVT_BOOT_COLD, STATE_IDLE);
        /* Check immediate tamper if door is already open at cold power-on */
        if (read_pin_active(PIN_DOOR_A)) {
            s_boot_ctx.initial_state = STATE_ALARM_BREACH;
            rtc_record_event_ex(EVT_ALARM_BREACH_A, STATE_ALARM_BREACH, false, true, false);
        } else if (read_pin_active(PIN_DOOR_B)) {
            s_boot_ctx.initial_state = STATE_ALARM_BREACH;
            rtc_record_event_ex(EVT_ALARM_BREACH_B, STATE_ALARM_BREACH, false, true, false);
        }
    }

    /* Apply initial outputs immediately on boot */
    apply_outputs(s_boot_ctx.initial_state,
                  s_boot_ctx.initial_state != STATE_UNLOCKED_A,
                  s_boot_ctx.initial_state != STATE_UNLOCKED_B,
                  false,
                  s_boot_ctx.initial_state == STATE_ALARM_BREACH);

    s_log_handle = xTaskCreateStaticPinnedToCore(
        log_task,
        "log_task",
        LOG_STACK_BYTES / sizeof(StackType_t),
        NULL,
        LOG_TASK_PRIO,
        s_log_stack,
        &s_log_tcb,
        1);

    s_fsm_handle = xTaskCreateStaticPinnedToCore(
        fsm_task,
        "fsm_task",
        FSM_STACK_BYTES / sizeof(StackType_t),
        &s_boot_ctx,
        FSM_TASK_PRIO,
        s_fsm_stack,
        &s_fsm_tcb,
        0);

    s_heart_handle = xTaskCreateStaticPinnedToCore(
        heart_task,
        "heart_task",
        HEART_STACK_BYTES / sizeof(StackType_t),
        NULL,
        HEART_TASK_PRIO,
        s_heart_stack,
        &s_heart_tcb,
        0);
}
