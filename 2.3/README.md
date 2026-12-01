# Модуль 2.3. Superloop: Як змусити MCU робити кілька справ одночасно

Source: https://github.com/ValeriiaOmelchenko/emb_28/blob/main/2.3/Task.md

## Завдання

# Урок 2.3 - Superloop та незалежні задачі

Формат здачі:

- Код і результат виконання на GitHub.
- Посилання на репозиторій в LMS.

## Завдання

Керувати кількома незалежними процесами в одному `loop()` без блокування.

Є 3 світлодіоди:

- LED1 блимає кожні 200 мс;
- LED2 блимає кожні 500 мс;
- LED3 блимає кожні 1000 мс.

## Вимоги

- ❌ Заборонено використовувати `delay()`.
- ❌ Заборонено використовувати `while()` для очікування часу у `loop()`.
- ✅ Дозволено використовувати `millis()`.

---

## Виконання

![](0238e575-e58e-4bad-81fc-db8043abe6fb.jpeg)


### Вивід serial monitor.

```
=== LED Report (uptime: 10 s) ===
  LED 1: state=OFF | blinks since last report: 25
  LED 2: state=OFF | blinks since last report: 10
  LED 3: state=OFF | blinks since last report: 5

=== LED Report (uptime: 20 s) ===
  LED 1: state=OFF | blinks since last report: 25
  LED 2: state=OFF | blinks since last report: 10
  LED 3: state=OFF | blinks since last report: 5

=== LED Report (uptime: 30 s) ===
  LED 1: state=OFF | blinks since last report: 25
  LED 2: state=OFF | blinks since last report: 10
  LED 3: state=OFF | blinks since last report: 5

=== LED Report (uptime: 40 s) ===
  LED 1: state=OFF | blinks since last report: 25
  LED 2: state=OFF | blinks since last report: 10
  LED 3: state=OFF | blinks since last report: 5
```