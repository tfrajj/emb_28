# Урок 6.5 - Багатоядерність, ISR, спільні ресурси
Source: https://github.com/ValeriiaOmelchenko/emb_28/blob/main/6.mini/Task.md

## Завдання

### Шлюз біолабораторії

Між "брудним" коридором і "чистою" лабораторією стоїть шлюзова камера з двома дверима: A (з коридору) і B (у лабораторію). Головне правило шлюзу: двоє дверей ніколи не бувають відчинені одночасно, а між проходами камера проходить цикл знезараження. Твій пристрій - контролер цього шлюзу. Він висить на стіні роками, живиться від резервного акумулятора і не має права пропустити жодної події.

## Залізо

- ESP32-S3-DevKitC-1.
- 5 цифрових входів:
    - REQ_A, REQ_B - кнопки "відкрити двері" біля кожних дверей;
    - DOOR_A, DOOR_B - датчики "двері відчинені" (кнопка, яку утримуєш);
    - SERVICE - сервісна кнопка.
- 5 світлодіодів (лише увімк. / вимк.):
    - LOCK_A, LOCK_B - замок дверей: світить = замкнено;
    - CYCLE (жовтий) - знезараження;
    - ALARM (червоний) - тривога;
    - HEART (зелений) - "контролер живий".
- Схема входів (підтяжки, захист) і розрахунок резисторів світлодіодів - на твій вибір, з поясненням у README.

## Функціональні вимоги

### 1. Проходження шлюзу
- У спокої обидві двері замкнені.
- Натискання REQ_A (або REQ_B) відмикає ці двері, якщо інші двері зачинені і камера не в циклі знезараження.
- Відімкнені двері, які не відчинили за 10 с, автоматично замикаються.
- Двері замикаються, щойно їх зачинили. Після цього стартує знезараження: 5 с, CYCLE блимає 2 рази на секунду, обидві двері замкнені.
- Запит на інші двері, зроблений поки ці відчинені або йде знезараження, не губиться: він виконується одразу після кінця циклу. Повторні натискання тієї самої кнопки не створюють кількох запитів.

### 2. Безпека
- Двері, відчинені довше за 20 с, - попередження: ALARM блимає повільно (1 раз на секунду).
- Злам: датчик показує "відчинено", а замок цих дверей замкнений, - тривога: ALARM блимає швидко (5 разів на секунду). Тривога тримається, доки її не скинуть утриманням SERVICE 3 с.
- Аварійне відкриття: утримання REQ_A і REQ_B одночасно 2 с відмикає обидві двері (наприклад, пожежа), ALARM світить постійно. Повернення в нормальний режим - утримання SERVICE 3 с.

### 3. Кнопки і датчики
- Одне натискання - рівно одна подія, брязкіт кнопок і датчиків дверей не створює хибних подій.
- Від натискання кнопки до зміни світлодіода - не більше 50 мс за будь-якого навантаження.
- Коротке натискання SERVICE друкує звіт (див. п. 5).

### 4. Індикація
- HEART блимає рівно раз на секунду (100 мс світить), незалежно від того, що зараз робить контролер. За 10 хв роботи блимання не має відставати від годинника.
- Решта - як описано в п. 1-2.

### 5. Журнал і звіт
- Контролер памʼятає 32 останні події: запити, відмикання, відчинення і зачинення дверей, цикли, попередження, тривоги, скидання, засинання і пробудження. Кожна подія - з часом.
- Звіт у консоль (по SERVICE): журнал, лічильники (пройдені цикли, тривоги, засинання), вільна памʼять зараз і мінімальна за весь час, запас стека кожної задачі.
- Рядки в консолі ніколи не перемішуються: звіт, повідомлення про події і будь-які інші виводи йдуть цілими рядками.

### 6. Енергозбереження
- Коли нічого не відбувається, процесор не крутиться даремно.
- Якщо 60 с немає жодної події, обидві двері зачинені і немає тривоги - глибокий сон (HEART гасне, замки - на твій вибір, поясни в README).
- Пробудження - від будь-якої кнопки REQ і від будь-якого датчика дверей (злам під час сну теж має бути помічений).
- Журнал і лічильники переживають глибокий сон. Після пробудження першим записом у журналі йде причина пробудження.

### 7. Ресурси
- Після старту програма не виділяє памʼять динамічно: вільна памʼять за 10 хв роботи не змінюється.
- Розмір стека кожної задачі обґрунтований виміром.

## Що здати

- [x] Код (PlatformIO, ESP-IDF, C).
- [x] README:
    - [x] таблиця підключення пінів і схема входів;
    - [x] схема архітектури: які є задачі, з якими пріоритетами, як вони обмінюються даними і чому саме так;
    - [x] діаграма станів шлюзу;
    - [x] як перевірити кожну вимогу.
- [x] Лог монітора порта, де видно сценарії:
    1. звичайний прохід A -> B;
    2. запит B під час знезараження - виконано після циклу;
    3. двері не відчинили за 10 с - замкнулися;
    4. двері відчинені > 20 с - попередження;
    5. злам і скидання тривоги;
    6. аварійне відкриття і повернення;
    7. засинання, пробудження від кнопки і від датчика дверей, журнал після пробудження;
    8. звіт до і після 10 хв роботи (памʼять, запас стеків).
---

## Виконання

![](../assembly.jpeg)

### Конфігурація плати та збірки

- **PlatformIO (`platformio.ini`)**:
  - Типове середовище збірки — `4d_systems_esp32s3_gen4_r8n16` (модуль ESP32-S3-R8N16, 16 МБ Flash / 8 МБ PSRAM, пін-сумісний з ESP32-S3-DevKitC-1 для вибраних GPIO).
  - Для штатної плати **ESP32-S3-DevKitC-1-N8** (8 МБ Flash, без PSRAM) додано окреме середовище `[env:esp32-s3-devkitc-1]` (`pio run -e esp32-s3-devkitc-1`).
  - Задано `monitor_speed = 115200` для обох середовищ; протестовано з платформою `pioarduino/platform-espressif32 v55.03.312` (`ESP-IDF 5.5.5`, у `platformio.ini` збережено URI `.../stable/...` для використання локального кешу).
- **Параметри ESP-IDF (`sdkconfig.defaults`)**:
  - `CONFIG_BOOTLOADER_SKIP_VALIDATE_IN_DEEP_SLEEP=y` та `CONFIG_BOOTLOADER_LOG_LEVEL_NONE=y` прискорюють вихід із Deep Sleep;
  - `CONFIG_LOG_DEFAULT_LEVEL_WARN=y` вимикає зайвий інформаційний шум системного логу в `stdout`;
  - `CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y` задає 8 МБ образ завантажувача, сумісний як із 8 МБ `ESP32-S3-DevKitC-1-N8`, так і з 16 МБ платами `R8N16`;
  - `CONFIG_FREERTOS_HZ=100` (тік 10 мс) та `CONFIG_FREERTOS_SUPPORT_STATIC_ALLOCATION=y`.
- **Порт монітора для тестів Deep Sleep**:
  - Для спостереження за виходом із Deep Sleep без розриву USB-з'єднання бажано підключатися до порту **`UART`** на платі (зовнішній USB-UART міст CP2102/CH343, `/dev/ttyUSB*`).
  - При підключенні через нативний порт **`USB`** (`USB-Serial/JTAG`, `/dev/ttyACM*`) живлення USB PHY у Deep Sleep вимикається, а після пробудження повторне перерахування порту на хості (або `ModemManager` / перепідключення `pio device monitor`) може сформувати імпульс DTR/RTS і викликати апаратне скидання `rst:0x15 (USB_UART_CHIP_RESET)` (`ESP_RST_USB`). Прошивка зберігає поточний стан автомата (`saved_state`, `saved_pending`, `saved_state_ts_ms`) у `RTC_NOINIT_ATTR` і при `ESP_RST_USB` відтворює в консоль нещодавні події пробудження (без дублювання записів у RTC-журналі), зберігаючи відімкнений стан дверей та активні тривоги.

### Таблиця підключення пінів і схема входів

Усі 10 задіяних сигналів підключені до **RTC GPIO** контролера ESP32-S3 (`GPIO0..GPIO21`), що дозволяє пробудження з режиму Deep Sleep через контролер переривань `EXT1` для входів та апаратне утримання рівнів (`gpio_hold_en()` / `rtc_gpio_hold`) для виходів. Страппінг-піни (`GPIO0, 3, 45, 46`) та лінії USB/UART (`GPIO19, 20, 43, 44`) не використовуються.

| Сигнал | GPIO | RTC GPIO | Напрямок | Активний рівень | Призначення |
| :--- | :---: | :---: | :---: | :---: | :--- |
| `REQ_A` | `GPIO4` | Так | Вхід (`INPUT_PULLUP`) | `LOW` (`0`) | Кнопка запиту відкриття дверей A |
| `REQ_B` | `GPIO5` | Так | Вхід (`INPUT_PULLUP`) | `LOW` (`0`) | Кнопка запиту відкриття дверей B |
| `DOOR_A` | `GPIO6` | Так | Вхід (`INPUT_PULLUP`) | `LOW` (`0`) | Датчик відчинення дверей A (імітація кнопкою) |
| `DOOR_B` | `GPIO7` | Так | Вхід (`INPUT_PULLUP`) | `LOW` (`0`) | Датчик відчинення дверей B (імітація кнопкою) |
| `SERVICE` | `GPIO15` | Так | Вхід (`INPUT_PULLUP`) | `LOW` (`0`) | Сервісна кнопка (коротке: звіт; 3 с: скидання) |
| `LOCK_A` | `GPIO8` | Так | Вихід | `HIGH` (`1`) | Світлодіод замка A (`1` = замкнено, `0` = відімкнено) |
| `LOCK_B` | `GPIO9` | Так | Вихід | `HIGH` (`1`) | Світлодіод замка B (`1` = замкнено, `0` = відімкнено) |
| `CYCLE` | `GPIO10` | Так | Вихід | `HIGH` (`1`) | Жовтий LED: цикл знезараження (2 Гц) |
| `ALARM` | `GPIO11` | Так | Вихід | `HIGH` (`1`) | Червоний LED: 1 Гц попередження, 5 Гц злам, пост. аварія |
| `HEART` | `GPIO12` | Так | Вихід | `HIGH` (`1`) | Зелений LED: індикатор життя (1 Гц, 100 мс ON) |

#### Принципова схема одного входу (підтяжка + захист)

```text
          +3.3V
            |
           [R1] 10 kOhm (зовнішній pull-up + внутрішній ~45 kOhm)
            |
            +----[R2] 1 kOhm---------> GPIOx (ESP32-S3)
            |
         Кнопка
      (натиснена = GND)
            |
           GND
```

- **Зовнішня підтяжка `R1 = 10 кОм`** до `3.3 В` разом із внутрішньою підтяжкою (увімкненою в активному режимі та через `rtc_gpio_pullup_en()` у Deep Sleep) забезпечує стійкий логічний рівень `1` і зменшує чутливість до електромагнітних завад на довгих дротах дверей. У Deep Sleep додатково викликається `esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON)`, щоб внутрішні RTC pull-up резистори не вимикалися живленням домену `RTC_PERIPH`.
- **Захисний резистор `R2 = 1 кОм`** обмежує струм у разі електростатичного розряду (ESD) на вхідні захисні діоди чипа та захищає GPIO від короткого замикання при помилковому налаштуванні.
- **Програмний антибрязкіт та затримка реакції**: у `fsm_task` фільтр `DEBOUNCE_MS = 20 мс` усуває брязкіт контактів, зберігаючи затримку реакції в активному режимі `~20..30 мс < 50 мс`. При пробудженні з **Deep Sleep** ESP32-S3 апаратно виконує повний перезапуск завантажувача (`bootloader` -> `app_main()`): параметри в `sdkconfig.defaults` скорочують час запуску, але повне пробудження з Deep Sleep усе одно перевищує `50 мс` (архітектурне обмеження режиму Deep Sleep на ESP32-S3).

#### Розрахунок струмообмежувальних резисторів світлодіодів

Живлення виходу GPIO ESP32-S3: $V_{CC} = 3.3\text{ В}$. Оскільки пристрій автономний (резервний акумулятор), для штатної індикації обираємо струм $I_{LED} \approx 3.5..4\text{ мА}$ (достатня яскравість при низькому енергоспоживанні), а для аварійного індикатора `ALARM` — підвищений струм для кращої помітності:
- Для червоного LED тривоги (`ALARM`, $V_f \approx 2.0\text{ В}$) використано резистор **`220 Ом`** для підвищеної яскравості й помітності сигналу тривоги (безпечно в межах струму порту ESP32-S3):
  $$I_{ALARM} = \frac{3.3\text{ В} - 2.0\text{ В}}{220\ \Omega} \approx 5.9\text{ мА}.$$
- Для жовтого LED (`CYCLE`, $V_f \approx 2.0\text{ В}$):
  $$R = \frac{3.3\text{ В} - 2.0\text{ В}}{0.004\text{ А}} = 325\ \Omega \implies \text{обираємо стандартний } 330\ \Omega \quad (I \approx 3.9\text{ мА}).$$
- Для класичних зелених GaP/GaAsP LED (`HEART`, `LOCK_A`, `LOCK_B`, $V_f \approx 2.1..2.2\text{ В}$):
  $$R = \frac{3.3\text{ В} - 2.1\text{ В}}{0.0036\text{ А}} \approx 333\ \Omega \implies \text{обираємо стандартний } 330\ \Omega \quad (I \approx 3.3..3.6\text{ мА}).$$
  > **Примітка щодо сучасних яскравих зелених InGaN LED**: якщо встановлено світлодіоди з $V_f \approx 2.8..3.1\text{ В}$, резистор `330 Ω` дасть надто малий струм (< 1.5 мА); у такому разі слід зменшити опір до `68..100 Ω` або використати LED із нижчим падінням ($V_f \approx 2.0..2.2\text{ В}$).

#### Поведінка замків і пінів у Deep Sleep

У реальному біолабораторному шлюзі використовуються **fail-secure** електромеханічні замки (у знеструмленому стані ригель замкнений, живлення потрібне лише для відмикання). У режимі Deep Sleep контролер вимикає індикаторні LED (`LOCK_A = 0`, `LOCK_B = 0`, `HEART = 0`, `CYCLE = 0`, `ALARM = 0`, фіксація через `gpio_hold_en()` + `gpio_deep_sleep_hold_en()`), щоб уникнути марного розряду акумулятора (~8 мА лише на двох світлодіодах замків), тоді як механічні замки залишаються заблокованими. При пробудженні першою ж операцією в `init_gpio_hardware()` рівні `PIN_LOCK_A` і `PIN_LOCK_B` виставляються в `1` (замкнено) **до** зняття утримання (`gpio_deep_sleep_hold_dis()` / `gpio_hold_dis()`), що виключає короткочасне хибне відмикання, а для вхідних ліній викликаються `rtc_gpio_hold_dis()` і `rtc_gpio_deinit()` для чистого повернення в режим цифрового GPIO.

---

### Схема архітектури: які є задачі, з якими пріоритетами, як вони обмінюються даними і чому саме так

Прошивка побудована на **3 статично алокованих задачах FreeRTOS** (`xTaskCreateStaticPinnedToCore`) без жодної динамічної алокації пам'яті після старту (`app_main()`):

| Компонент / Задача | Пріоритет | Ядро | Стек (початк.) | Примітиви обміну | Призначення |
| :--- | :---: | :---: | :---: | :--- | :--- |
| `gpio_edge_isr` | ISR | Core 0 | — | `xTaskNotifyFromISR` (`NOTIF_GPIO_EDGE`) | Миттєво будить `fsm_task` по фронту будь-якого з 5 входів |
| `heart_task` | `5` (найвищий) | Core 0 | `2048 B` | `vTaskDelayUntil` | Стабільний імпульс `HEART` (100 мс ON / 900 мс OFF) без накопичення похибки |
| `fsm_task` | `4` (високий) | Core 0 | `4096 B` | `xTaskNotifyWait`, `xQueueSend`, `s_rtc_mux` | Антибрязкіт 20 мс, 2-слотова FIFO черга запитів `pending_queue_t`, утримання (2 с / 3 с), FSM шлюзу, інваріант замків, race-free Deep Sleep (60 с) |
| `log_task` | `2` (низький) | Core 1 | `4096 B` | `xQueueReceive` (`s_log_queue`), `xTaskNotify` (`NOTIF_LOG_FLUSHED`), `s_rtc_mux` | Єдиний власник `stdout` і UART TX flush: друкує події та звіт `SERVICE` цілими рядками без перемішування |

```mermaid
flowchart LR
    ISR["GPIO ISR (ANYEDGE)"] -->|"xTaskNotifyFromISR (NOTIF_GPIO_EDGE)"| FSM["fsm_task (Prio 4, Core 0)"]
    HEART["heart_task (Prio 5, Core 0)"] -->|"vTaskDelayUntil 100/900 ms"| LED_H["GPIO12 HEART"]
    FSM -->|"apply_outputs + invariant"| LEDS["LOCK_A, LOCK_B, CYCLE, ALARM"]
    FSM -->|"taskENTER_CRITICAL s_rtc_mux"| RTC["RTC_NOINIT_ATTR Ring32 (64-bit ts) + CRC32"]
    FSM -->|"xQueueSend s_log_queue (48)"| LOG["log_task (Prio 2, Core 1)"]
    LOG -->|"NOTIF_LOG_FLUSHED after UART idle"| FSM
    RTC -->|"snapshot via s_rtc_mux"| LOG
    LOG -->|"printf + fflush + uart_wait_tx_idle"| UART["Serial Monitor (115200)"]
```

#### Обґрунтування пріоритетів, безпеки та пам'яті
- **Чому `heart_task` має найвищий пріоритет (`5`)**: вивід у консоль (`log_task`) та логіка кінцевого автомата ніколи не можуть затримати перемикання `HEART`. Завдяки `vTaskDelayUntil()` період становить рівно `1000 мс` (`10 + 90` тіків при `CONFIG_FREERTOS_HZ=100`, кварц 40 МГц), тому за 10 хвилин відставання відсутнє. (Похибка внутрішнього RC-генератора `CONFIG_RTC_CLK_SRC_INT_RC` до ±5% стосується лише підрахунку тривалості Deep Sleep у мітках часу RTC, але не впливає на `HEART`).
- **Чому `fsm_task` має пріоритет `4`, а `log_task` — `2` (на Core 1)**: навіть якщо користувач натисне `REQ_A`/`REQ_B` під час друку 32-рядкового звіту `SERVICE`, `fsm_task` обробляє подію за `20..30 мс` (`< 50 мс`). **`log_task` є строго єдиним власником `stdout` та `uart_wait_tx_idle_polling()`**, що виключає рядкове перемішування та гонку запису в UART.
- **Race-free перехід у Deep Sleep**: перед засинанням `fsm_task` очищає застарілі сповіщення, ставить у чергу `DEEP_SLEEP_ENTER` із прапором `wait_tx_flush` та чекає на `NOTIF_LOG_FLUSHED` від `log_task` (до 250 мс), безперервно моніторячи `NOTIF_GPIO_EDGE` і стани пінів. Якщо під час виведення в UART приходить натискання чи відчинення дверей, сон негайно скасовується (лічильник снів відкочується, пишеться `DEEP_SLEEP_ABORTED`). Повторна перевірка прапора `NOTIF_GPIO_EDGE` виконується також одразу після `gpio_intr_disable()`, прямо перед точкою неповернення `esp_deep_sleep_start()`.
- **2-слотова дедуплікована черга запитів (`pending_queue_t`)**: утримує до 2 унікальних запитів (`PEND_A`, `PEND_B`) у порядку FIFO. Повторні натискання тієї самої кнопки ігноруються, а одночасні або послідовні запити з обох боків у `DECONTAM` чи при автозамиканні `UNLOCKED_x` не губляться й виконуються послідовно.
- **Керування станами тривоги, аварії та скидання**:
  - У `STATE_IDLE` одночасне натискання обох `REQ_A + REQ_B` в одному циклі не відмикає жодні двері, а дає спрацювати 2-секундному утриманню для `EMERGENCY`; якщо ж кнопки натискають по черзі, перша кнопка може встигнути відімкнути свої двері, а через 2 с спільного утримання система перейде в `EMERGENCY`.
  - У `STATE_ALARM_BREACH` окремо фіксуються повторні злами та зачинення обох дверей (`ALARM_BREACH_DOOR_A/B`, `DOOR_A/B_CLOSE`), а в `STATE_EMERGENCY` — відчинення й зачинення кожних дверей (`DOOR_x_OPEN`, `DOOR_x_CLOSE`).
- **Захист спільних даних і монотонність часу**: кільцевий журнал на 32 події (`s_rtc` в `RTC_NOINIT_ATTR`) використовує **64-бітні мітки часу (`uint64_t timestamp_ms`)** та поле `time_offset_ms`, що виключає переповнення на 49,7 доби та «застигання» міток після теплого скидання. Виклик `rtc_raw_clock_ms()` (`gettimeofday()`) завжди виконується **поза** критичною секцією `s_rtc_mux`. В `app_main()` причина перезавантаження перевіряється через `esp_reset_reason()`: на `ESP_RST_POWERON` виконується чиста ініціалізація (`BOOT_COLD`), при теплому скиданні зі збереженою RTC-пам'яттю записується `BOOT_RESET`, а при пробудженні з Deep Sleep першим записом завжди йде `WAKE_BY_*` (та `RTC_STORE_REINIT`, якщо CRC у RTC пошкоджена).
- **Нуль динамічної алокації**: усі задачі (`xTaskCreateStaticPinnedToCore`), черга (`xQueueCreateStatic`) і буфер `stdout` (`setvbuf` із `s_stdout_buf`) розміщені статично. Після завершення `app_main()` програма не викликає динамічну алокацію, тому обсяг вільної купи `free` (і досягнутий на старті `min_free`) за 10+ хвилин роботи не змінюється.
- **Стеки задач**: початкові розміри (`2048 B` для `heart_task`, `4096 B` для `fsm_task`, `4096 B` для `log_task` з урахуванням `printf` у newlib) обрані із запасом і призначені для остаточного підтвердження/уточнення за показаннями `uxTaskGetStackHighWaterMark()` у звіті `SERVICE` (`Stacks free (HWM)`) після тестів на реальній платі.
- **Подієво-кероване очікування (без busy-wait та зайвих 100 Гц опитувань)**: `fsm_task` обчислює точний час до найближчого активного дедлайну (20 мс антибрязкоту, 2 с / 3 с утримання, 10 с автозамикання, 20 с попередження, 60 с сну, напівперіоди блимання лише під час активної індикації), а в `STATE_EMERGENCY` або при утриманні кнопок без таймерів блокується з `portMAX_DELAY` виключно до переривання GPIO.

---

### Діаграма станів шлюзу

```mermaid
stateDiagram-v2
    [*] --> IDLE : Cold/Reset Boot / Wake (doors closed)
    [*] --> ALARM_BREACH : Cold/Reset Boot (DOOR open)

    IDLE --> UNLOCKED_A : REQ_A
    IDLE --> UNLOCKED_B : REQ_B
    IDLE --> DEEP_SLEEP : 60s idle & doors closed

    DEEP_SLEEP --> UNLOCKED_A : Wake EXT1 REQ_A
    DEEP_SLEEP --> UNLOCKED_B : Wake EXT1 REQ_B
    DEEP_SLEEP --> ALARM_BREACH : Wake EXT1 DOOR_A or DOOR_B

    UNLOCKED_A --> OPEN_A : DOOR_A open
    UNLOCKED_A --> IDLE : 10s timeout (no pending)
    UNLOCKED_A --> UNLOCKED_B : 10s auto-lock & pending B
    UNLOCKED_B --> OPEN_B : DOOR_B open
    UNLOCKED_B --> IDLE : 10s timeout (no pending)
    UNLOCKED_B --> UNLOCKED_A : 10s auto-lock & pending A

    OPEN_A --> DECONTAM : DOOR_A closed (lock A & start 5s)
    OPEN_B --> DECONTAM : DOOR_B closed (lock B & start 5s)

    DECONTAM --> UNLOCKED_A : 5s done & pending A (FIFO)
    DECONTAM --> UNLOCKED_B : 5s done & pending B (FIFO)
    DECONTAM --> IDLE : 5s done & no pending

    IDLE --> ALARM_BREACH : DOOR open while locked
    UNLOCKED_A --> ALARM_BREACH : DOOR_B open while locked
    UNLOCKED_B --> ALARM_BREACH : DOOR_A open while locked
    OPEN_A --> ALARM_BREACH : DOOR_B open while locked
    OPEN_B --> ALARM_BREACH : DOOR_A open while locked
    DECONTAM --> ALARM_BREACH : DOOR_A or DOOR_B open

    IDLE --> EMERGENCY : REQ_A + REQ_B held 2s
    UNLOCKED_A --> EMERGENCY : REQ_A + REQ_B held 2s
    UNLOCKED_B --> EMERGENCY : REQ_A + REQ_B held 2s
    OPEN_A --> EMERGENCY : REQ_A + REQ_B held 2s
    OPEN_B --> EMERGENCY : REQ_A + REQ_B held 2s
    DECONTAM --> EMERGENCY : REQ_A + REQ_B held 2s
    ALARM_BREACH --> EMERGENCY : REQ_A + REQ_B held 2s

    ALARM_BREACH --> IDLE : SERVICE held 3s (doors closed)
    ALARM_BREACH --> ALARM_BREACH : SERVICE 3s (door open - rejected)
    EMERGENCY --> IDLE : SERVICE held 3s (doors closed)
    EMERGENCY --> EMERGENCY : SERVICE 3s (door open - rejected)
```

---

### Як перевірити кожну вимогу

Після прошивки (`pio run -t upload && pio device monitor -b 115200`, або `pio run -e esp32-s3-devkitc-1 -t upload` для DevKitC-1-N8):

1. **Звичайний прохід `A -> B`**:
   - У спокої `LOCK_A` і `LOCK_B` світяться.
   - Натисніть `REQ_A`: `LOCK_A` гасне (< 50 мс в активному режимі), `LOCK_B` лишається світити.
   - Натисніть і утримуйте `DOOR_A` (відчинення), потім відпустіть (зачинення): `LOCK_A` одразу засвічується, `CYCLE` блимає 2 рази/с протягом 5 с (`DECONTAM`), далі обидва замки світяться.

    ```sh
    [  215870 ms] [IDLE        ] REQ_A
    [  215870 ms] [UNLOCKED_A  ] UNLOCK_A
    [  217744 ms] [OPEN_A      ] DOOR_A_OPEN
    [  219054 ms] [OPEN_A      ] DOOR_A_CLOSE
    [  219054 ms] [DECONTAM    ] LOCK_A
    [  219054 ms] [DECONTAM    ] DECONTAM_START
    [  224054 ms] [DECONTAM    ] DECONTAM_DONE
    ```
2. **Запит `B` під час відчинення `A` або знезараження (та черга на 2 запити)**:
   - Під час утримання `DOOR_A` або впродовж 5 с миготіння `CYCLE` натисніть `REQ_B` двічі.
   - Переконайтеся в логах, що зафіксовано лише один запит `REQ_B`, і одразу по завершенню `DECONTAM_DONE` автоматично виконується `UNLOCK_B` (`LOCK_B` гасне). Якщо під час `DECONTAM` натиснути і `REQ_A`, і `REQ_B`, обидва запити стають у FIFO-чергу й не губляться.

   ```sh
    [  465656 ms] [IDLE        ] REQ_A
    [  465657 ms] [UNLOCKED_A  ] UNLOCK_A
    [  466666 ms] [OPEN_A      ] DOOR_A_OPEN
    [  467606 ms] [OPEN_A      ] REQ_B
    [  468546 ms] [OPEN_A      ] DOOR_A_CLOSE
    [  468547 ms] [DECONTAM    ] LOCK_A
    [  468547 ms] [DECONTAM    ] DECONTAM_START
    [  473546 ms] [DECONTAM    ] DECONTAM_DONE
    [  473547 ms] [UNLOCKED_B  ] UNLOCK_B
   ```
3. **Автозамикання через 10 с**:
   - Натисніть `REQ_A`, не чіпайте `DOOR_A`. Через 10 с `LOCK_A` знову засвітиться, в лог запишеться `AUTO_LOCK_A_TIMEOUT` (а за наявності відкладеного `REQ_B` одразу відбудеться перехід у `UNLOCKED_B`).

    ```sh
    [  640782 ms] [IDLE        ] REQ_A
    [  640782 ms] [UNLOCKED_A  ] UNLOCK_A
    [  650785 ms] [IDLE        ] AUTO_LOCK_A_TIMEOUT
   ```
4. **Попередження про відчинені двері > 20 с**:
   - Натисніть `REQ_A`, затисніть `DOOR_A` довше 20 с. Через 20 с в лозі з'явиться `WARN_DOOR_A_OPEN_20S`, а `ALARM` почне повільно блимати (1 раз/с). Після відпускання `DOOR_A` стартує знезараження, попередження знімається.

   ```sh
    [  687655 ms] [IDLE        ] REQ_A
    [  687655 ms] [UNLOCKED_A  ] UNLOCK_A
    [  688815 ms] [OPEN_A      ] DOOR_A_OPEN
    [  708815 ms] [OPEN_A      ] WARN_DOOR_A_OPEN_20S
    [  711145 ms] [OPEN_A      ] DOOR_A_CLOSE
    [  711145 ms] [DECONTAM    ] LOCK_A
    [  711145 ms] [DECONTAM    ] DECONTAM_START
    [  716145 ms] [DECONTAM    ] DECONTAM_DONE
   ```
5. **Злам та скидання тривоги**:
   - У стані `IDLE` або `DECONTAM` затисніть `DOOR_A` або `DOOR_B` (при замкненому замку).
   - `ALARM` миттєво почне швидко блимати (5 разів/с), фіксується `ALARM_BREACH_DOOR_x` (злам других дверей чи їх зачинення також фіксуються в лозі).
   - Відпустіть `DOOR_x` і утримуйте `SERVICE` 3 с -> `SERVICE_RESET_NORMAL`, повернення в `IDLE` (якщо двері ще відчинені, зафіксується `RESET_REJECTED_DOOR_OPEN`).

    ```sh
    [  817592 ms] [ALARM_BREACH] WAKE_BY_DOOR_A
    [  817592 ms] [ALARM_BREACH] ALARM_BREACH_DOOR_A
    [  818016 ms] [ALARM_BREACH] DOOR_A_CLOSE
    [  843606 ms] [ALARM_BREACH] ALARM_BREACH_DOOR_B
    [  843976 ms] [ALARM_BREACH] DOOR_B_CLOSE
    [  845106 ms] [ALARM_BREACH] ALARM_BREACH_DOOR_A
    [  845476 ms] [ALARM_BREACH] DOOR_A_CLOSE
    [  863246 ms] [IDLE        ] SERVICE_RESET_NORMAL
    ```
6. **Аварійне відкриття та повернення**:
   - Одночасно утримуйте `REQ_A` і `REQ_B` 2 с -> обидва світлодіоди `LOCK_A` та `LOCK_B` гаснуть, `ALARM` світиться постійно (`EMERGENCY_OPEN_ALL`); відчинення/зачинення дверей фіксуються в журналі.
   - Утримання `SERVICE` 3 с (при зачинених дверях) повертає систему в `IDLE`.

    ```sh
    [  928758 ms] [IDLE        ] WAKE_BY_REQ_B
    [  928758 ms] [IDLE        ] REQ_B
    [  928758 ms] [UNLOCKED_B  ] UNLOCK_B
    [  930761 ms] [EMERGENCY   ] EMERGENCY_OPEN_ALL
    [  951541 ms] [IDLE        ] SERVICE_RESET_NORMAL
    ```
7. **Глибокий сон (60 с) та пробудження**:
   - Залиште шлюз у `IDLE` з відпущеними кнопками на 60 с. У консоль виведеться `DEEP_SLEEP_ENTER`, `HEART` і решта LED згаснуть.
   - Коротко натисніть `REQ_A` — контролер прокинеться, першим записом у журналі буде `WAKE_BY_REQ_A`, після чого відкриються двері A. (Через порт `UART` (`/dev/ttyUSB*`) лог видно одразу; через нативний порт `USB` (`/dev/ttyACM*`) при перепідключенні хост може викликати `rst:0x15 (USB_UART_CHIP_RESET)`, але прошивка автоматично відтворить `WAKE_BY_REQ_A` / `REQ_A` / `UNLOCK_A` у консоль без дублювання в RTC-журналі та збереже двері A відімкненими.)
   - Повторно дочекайтесь сну і затисніть `DOOR_B` — першим записом буде `WAKE_BY_DOOR_B`, одразу активується тривога `ALARM_BREACH_DOOR_B` (також зберігається після `ESP_RST_USB`).
   - Коротке натискання `SERVICE` показує збережені журнал (до 32 подій) та лічильники.

    ```sh
   [       4 ms] [IDLE        ] BOOT_COLD
    [   60008 ms] [IDLE        ] DEEP_SLEEP_ENTER
    ESP-ROM:esp32s3-20210327
    Build:Mar 27 2021
    rst:0x5 (DSLEEP),boot:0x8 (SPI_FAST_FLASH_BOOT)
    pro cpu reset by JTAG
    SPIWP:0xee
    mode:DIO, clock div:1
    load:0x3fce2820,len:0x468
    load:0x403c8700,len:0xa84
    load:0x403cb700,len:0x2780
    entry 0x403c8874
    [   63390 ms] [IDLE        ] WAKE_BY_REQ_A
    [   63390 ms] [IDLE        ] REQ_A
    [   63390 ms] [UNLOCKED_A  ] UNLOCK_A
    [   73393 ms] [IDLE        ] AUTO_LOCK_A_TIMEOUT
    [  133393 ms] [IDLE        ] DEEP_SLEEP_ENTER
    ESP-ROM:esp32s3-20210327
    Build:Mar 27 2021
    rst:0x5 (DSLEEP),boot:0x8 (SPI_FAST_FLASH_BOOT)
    pro cpu reset by JTAG
    SPIWP:0xee
    mode:DIO, clock div:1
    load:0x3fce2820,len:0x468
    load:0x403c8700,len:0xa84
    load:0x403cb700,len:0x2780
    entry 0x403c8874
    [  137356 ms] [ALARM_BREACH] WAKE_BY_DOOR_B
    [  137356 ms] [ALARM_BREACH] ALARM_BREACH_DOOR_B
    [  137549 ms] [ALARM_BREACH] DOOR_B_CLOSE
    [  143379 ms] [IDLE        ] SERVICE_RESET_NORMAL
    
    ==================== AIRLOCK SERVICE REPORT ====================
    State: IDLE | RTC time: 157939 ms (awake: 20587 ms)
    Counters: cycles=0, alarms=1, sleeps=2
    Heap: free=374728 B, min_free=370132 B
    Stacks free (HWM): heart=1340/2048 B, fsm=2884/4096 B, log=1532/4096 B
    Event log (11 entries, oldest -> newest):
    [01]        4 ms : BOOT_COLD
    [02]    60008 ms : DEEP_SLEEP_ENTER
    [03]    63390 ms : WAKE_BY_REQ_A
    [04]    63390 ms : REQ_A
    [05]    63390 ms : UNLOCK_A
    [06]    73393 ms : AUTO_LOCK_A_TIMEOUT
    [07]   133393 ms : DEEP_SLEEP_ENTER
    [08]   137356 ms : WAKE_BY_DOOR_B
    [09]   137356 ms : ALARM_BREACH_DOOR_B
    [10]   137549 ms : DOOR_B_CLOSE
    [11]   143379 ms : SERVICE_RESET_NORMAL
    ================================================================
    ```
8. **Перевірка `HEART`, пам'яті та стеків за 10 хв**:
   - Коротко натисніть `SERVICE` одразу після старту (`free`, `min_free`, `Stacks free (HWM)`).
   - Утримуйте активність без засинання або виміряйте період `HEART` секундоміром/логічним аналізатором протягом 10 хвилин.
   - Повторно натисніть `SERVICE`: значення `free` (і `min_free`) повинні залишатися незмінними, а в усіх задачах має бути достатній запас стеку (`HWM > 0`).

    ```sh
   [       4 ms] [IDLE        ] BOOT_COLD

    ==================== AIRLOCK SERVICE REPORT ====================
    State: IDLE | RTC time: 4778 ms (awake: 4777 ms)
    Counters: cycles=0, alarms=0, sleeps=0
    Heap: free=374728 B, min_free=370132 B
    Stacks free (HWM): heart=1340/2048 B, fsm=3124/4096 B, log=1532/4096 B
    Event log (1 entries, oldest -> newest):
    [01]        4 ms : BOOT_COLD
    ================================================================
    
    [   51638 ms] [IDLE        ] REQ_A
    ...
    ~ 10m of activity
    ...
    [  620718 ms] [DECONTAM    ] DECONTAM_DONE
    
    ==================== AIRLOCK SERVICE REPORT ====================
    State: IDLE | RTC time: 624348 ms (awake: 624347 ms)
    Counters: cycles=20, alarms=0, sleeps=0
    Heap: free=374728 B, min_free=370132 B
    Stacks free (HWM): heart=1340/2048 B, fsm=2884/4096 B, log=1532/4096 B
    Event log (32 entries, oldest -> newest):
    [01]   564988 ms : DOOR_B_CLOSE
    [02]   564988 ms : LOCK_B
    [03]   564988 ms : DECONTAM_START
    [04]   569988 ms : DECONTAM_DONE
    [05]   578378 ms : REQ_B
    [06]   578378 ms : UNLOCK_B
    [07]   580158 ms : DOOR_B_OPEN
    [08]   580358 ms : DOOR_B_CLOSE
    [09]   580358 ms : LOCK_B
    [10]   580358 ms : DECONTAM_START
    [11]   585358 ms : DECONTAM_DONE
    [12]   594158 ms : REQ_B
    [13]   594158 ms : UNLOCK_B
    [14]   595028 ms : DOOR_B_OPEN
    [15]   595178 ms : DOOR_B_CLOSE
    [16]   595178 ms : LOCK_B
    [17]   595178 ms : DECONTAM_START
    [18]   600178 ms : DECONTAM_DONE
    [19]   607248 ms : REQ_A
    [20]   607248 ms : UNLOCK_A
    [21]   607768 ms : DOOR_A_OPEN
    [22]   607888 ms : DOOR_A_CLOSE
    [23]   607888 ms : LOCK_A
    [24]   607888 ms : DECONTAM_START
    [25]   612888 ms : DECONTAM_DONE
    [26]   614848 ms : REQ_B
    [27]   614848 ms : UNLOCK_B
    [28]   615648 ms : DOOR_B_OPEN
    [29]   615718 ms : DOOR_B_CLOSE
    [30]   615718 ms : LOCK_B
    [31]   615718 ms : DECONTAM_START
    [32]   620718 ms : DECONTAM_DONE
    ================================================================
    ```
