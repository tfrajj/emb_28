/*
 * Урок 1.3 — Бонус: два світлодіоди на одному GPIO
 *
 * Схема (живлення 3,3 В):
 *
 *   3V3 ── 47 Ом ──>|──┬── 150 Ом ──>|── GND
 *                синій │         червоний
 *                      │
 *                     GPIO18
 *
 * Як це працює:
 *  - OUTPUT HIGH (3,3 В) → струм іде з GPIO18 через червоний LED у GND (горить червоний).
 *  - OUTPUT LOW  (0 В)   → струм іде з 3V3 через синій LED у GPIO18 (горить синій).
 *  - INPUT       (Hi-Z)  → обидва гаснуть ЛИШЕ якщо Vf(червоний) + Vf(синій) > 3,3 В.
 */

#include <Arduino.h>

// Єдиний пін керування двома LED
constexpr uint8_t PIN_DUAL = 18;

// Параметри патерну
constexpr uint8_t FLASH_COUNT      = 3;
constexpr unsigned int FLASH_ON_MS = 80;
constexpr unsigned int FLASH_OFF_MS = 60;
constexpr unsigned int PAUSE_MS    = 150;

void ledOff() {
  pinMode(PIN_DUAL, INPUT); // Hi-Z: обидва LED вимкнені
}

void ledRed() {
  pinMode(PIN_DUAL, OUTPUT);
  digitalWrite(PIN_DUAL, HIGH); // Струм: GPIO18 → червоний → GND
}

void ledBlue() {
  pinMode(PIN_DUAL, OUTPUT);
  digitalWrite(PIN_DUAL, LOW); // Струм: 3V3 → синій → GPIO18
}

void flashRed(uint8_t count) {
  for (uint8_t i = 0; i < count; i++) {
    ledRed();
    delay(FLASH_ON_MS);
    ledOff();
    delay(FLASH_OFF_MS);
  }
}

void flashBlue(uint8_t count) {
  for (uint8_t i = 0; i < count; i++) {
    ledBlue();
    delay(FLASH_ON_MS);
    ledOff();
    delay(FLASH_OFF_MS);
  }
}

void setup() {
  ledOff(); // Відомий вимкнений стан на старті
}

void loop() {
  flashRed(FLASH_COUNT);
  flashBlue(FLASH_COUNT);
  delay(PAUSE_MS);
}
