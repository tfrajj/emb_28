/*
 * Урок 1.3 — Поліцейська мигалка (варіант з окремими пінами)
 *
 * Базове завдання + додатково:
 *  - потрійні спалахи (ускладнений патерн);
 *  - третій (зелений) світлодіод;
 *  - зміна швидкості миготіння між циклами.
 *
 * Схема (живлення логіки 3,3 В):
 *   GPIO4 ── 150 Ом ──>|── GND   червоний  (Vf ≈ 2,0 В, I ≈ 8,7 мА)
 *   GPIO5 ──  47 Ом ──>|── GND   синій     (Vf ≈ 2,9 В, I ≈ 8,5 мА)
 *   GPIO6 ── 110 Ом ──>|── GND   зелений   (Vf ≈ 2,2 В, I ≈ 10,0 мА;
  *
 * Використано безпечні піни: 4, 5, 6
 */

#include <Arduino.h>

// Піни світлодіодів
constexpr uint8_t PIN_RED   = 4;
constexpr uint8_t PIN_BLUE  = 5;
constexpr uint8_t PIN_GREEN = 6;

// Параметри патерну
constexpr uint8_t FLASH_COUNT = 3;

// Таймінги (мс): звичайна і швидка фази
constexpr unsigned int SLOW_ON_MS   = 90;
constexpr unsigned int SLOW_OFF_MS  = 70;
constexpr unsigned int FAST_ON_MS   = 45;
constexpr unsigned int FAST_OFF_MS  = 40;
constexpr unsigned int GREEN_ON_MS  = 180;
constexpr unsigned int GREEN_OFF_MS = 100;
constexpr unsigned int PHASE_GAP_MS = 120;

void allOff() {
  digitalWrite(PIN_RED, LOW);
  digitalWrite(PIN_BLUE, LOW);
  digitalWrite(PIN_GREEN, LOW);
}

void flash(uint8_t pin, uint8_t count, unsigned int onMs, unsigned int offMs) {
  for (uint8_t i = 0; i < count; i++) {
    digitalWrite(pin, HIGH);
    delay(onMs);
    digitalWrite(pin, LOW);
    delay(offMs);
  }
}

void setup() {
  pinMode(PIN_RED, OUTPUT);
  pinMode(PIN_BLUE, OUTPUT);
  pinMode(PIN_GREEN, OUTPUT);
  allOff(); // Відомий безпечний стан на старті
}

void loop() {
  // Фаза 1: звичайна швидкість (потрійні спалахи червоного й синього)
  flash(PIN_RED, FLASH_COUNT, SLOW_ON_MS, SLOW_OFF_MS);
  flash(PIN_BLUE, FLASH_COUNT, SLOW_ON_MS, SLOW_OFF_MS);
  delay(PHASE_GAP_MS);

  // Фаза 2: швидкий режим
  flash(PIN_RED, FLASH_COUNT, FAST_ON_MS, FAST_OFF_MS);
  flash(PIN_BLUE, FLASH_COUNT, FAST_ON_MS, FAST_OFF_MS);
  delay(PHASE_GAP_MS);

  // Фаза 3: третій (зелений) світлодіод як індикатор зміни циклу
  flash(PIN_GREEN, 2, GREEN_ON_MS, GREEN_OFF_MS);
  delay(PHASE_GAP_MS);
}
