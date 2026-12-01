#include <Arduino.h>
#include <iterator>

#ifndef MONITOR_SPEED
    #define MONITOR_SPEED 115200
#endif

constexpr uint8_t LED_PINS[] =          {1,     41,     38  }; // LED pins.
constexpr uint16_t LED_INTERVALS_MS[] = {200,   500,    1000}; // Toggle intervals.

constexpr size_t LED_COUNT = std::size(LED_PINS); // Number of LEDs.

static_assert(std::size(LED_INTERVALS_MS) == LED_COUNT,
              "LED_INTERVALS_MS must have exactly one entry per LED in LED_PINS");
static constexpr bool allNonZero(const uint16_t* a, const size_t n) {
    for (size_t i = 0; i < n; i++) if (a[i] == 0) return false;
    return true;
}
static_assert(allNonZero(LED_INTERVALS_MS, LED_COUNT), "LED intervals must be non-zero");

constexpr uint32_t REPORT_PERIOD_MS = 10000; // Report period - every 10 seconds.

static bool ledState[LED_COUNT] = {};
static uint32_t ledLastChange[LED_COUNT] = {};
static uint32_t ledBlinkCount[LED_COUNT] = {};

static uint32_t lastReport = 0;

static void blinkerInit(const uint32_t now) {
    for (uint8_t i = 0; i < LED_COUNT; i++) {
        pinMode(LED_PINS[i], OUTPUT);
        digitalWrite(LED_PINS[i], LOW);
        ledState[i] = false;
        ledLastChange[i] = now;
        ledBlinkCount[i] = 0;
    }
}

static void blinkerUpdate(const uint32_t now) {
    for (uint8_t i = 0; i < LED_COUNT; i++) {
        if (now - ledLastChange[i] >= LED_INTERVALS_MS[i]) {
            ledState[i] = !ledState[i];
            digitalWrite(LED_PINS[i], ledState[i] ? HIGH : LOW);
            ledLastChange[i] += LED_INTERVALS_MS[i];
            if (ledState[i]) {
                ledBlinkCount[i]++;
            }
        }
    }
}

static bool reportDue(const uint32_t now) {
    if (now - lastReport >= REPORT_PERIOD_MS) {
        lastReport = now;
        return true;
    }
    return false;
}

static void report(const uint32_t now) {
    if (!reportDue(now)) return;

    Serial.printf("\n=== LED Report (uptime: %lu s) ===\n", static_cast<unsigned long>(now / 1000));
    for (uint8_t i = 0; i < LED_COUNT; i++) {
        Serial.printf(
            "  LED %u: state=%-3s | blinks since last report: %lu\n",
            i + 1,
            ledState[i] ? "ON" : "OFF",
            static_cast<unsigned long>(ledBlinkCount[i])
        );
        ledBlinkCount[i] = 0;
    }
}

void setup() {
    Serial.begin(MONITOR_SPEED);
    const uint32_t now = millis();
    lastReport = now;
    blinkerInit(now);
}

void loop() {
    const uint32_t now = millis();
    blinkerUpdate(now);

    report(now);
}
