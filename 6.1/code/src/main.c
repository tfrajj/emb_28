// Стандартні заголовкові файли мови C (<...> — пошук у системних бібліотеках)
#include <assert.h>    // static_assert для перевірок ще під час компіляції
#include <inttypes.h>  // Макроси форматування чисел на кшталт PRIu32 для printf/ESP_LOGI
#include <stdatomic.h> // Атомарні типи (_Atomic) та безпечні операції для багатозадачності
#include <stdbool.h>   // Тип bool і значення true / false
#include <stdint.h>    // Типи фіксованого розміру: uint32_t, uint64_t тощо
#include <stdio.h>     // Функція безпечного форматування рядків snprintf

// Заголовкові файли ESP-IDF та операційної системи реального часу FreeRTOS
#include "driver/gpio.h"         // Керування ніжками мікроконтролера (GPIO)
#include "esp_log.h"             // Вивід логів у Serial Monitor (ESP_LOGI тощо)
#include "freertos/FreeRTOS.h"   // Базові типи та макроси FreeRTOS (TickType_t, pdMS_TO_TICKS)
#include "freertos/task.h"       // Робота із задачами (xTaskCreatePinnedToCore, xTaskDelayUntil)

// Тег (мітка), який друкується на початку кожного повідомлення в логах
static const char *TAG = "BLINKER";

// ESP32-S3 має два ядра (0 і 1). Прив'язуємо всі наші задачі до ядра 1,
// щоб ядро 0 залишалось для системних задач (Wi-Fi, Bluetooth тощо),
// а наші задачі мали спільний і передбачуваний порядок виконання.
#define APP_CORE ((BaseType_t)1)

// Розміри пам'яті (стека) для кожної задачі.
// Важливо: в ESP-IDF стек задачі задається в БАЙТАХ (у класичному FreeRTOS — у словах).
// Суфікс U означає беззнакове число (unsigned).
#define LED_STACK_BYTES    2048U // Мінімум для роботи з GPIO та таймерами
#define REPORT_STACK_BYTES 3072U // Функції виводу тексту (ESP_LOGI/printf) потребують більше стека
#define REPORT_PERIOD_MS   1000U // Як часто друкувати звіт у консоль (кожну 1000 мс)

// Пріоритети задач: що більше число, то важливіша задача для планувальника FreeRTOS.
// tskIDLE_PRIORITY (0) — найнижчий пріоритет "простою" системи.
#define PRIO_REPORT (tskIDLE_PRIORITY + 1)
#define PRIO_LED    (tskIDLE_PRIORITY + 2)

// static_assert перевіряє умову ще під час компіляції: якщо порушити правило,
// програма просто не збереться і підкаже причину.
// Тут вимагаємо, щоб LED-задачі були пріоритетнішими за звіт: на момент t=1000 мс
// світлодіоди спочатку перемкнуться, і лише потім report_task виведе статистику.
static_assert(PRIO_REPORT < PRIO_LED, "Report priority must be lower than LED priority");

// Структура описує один світлодіод.
// typedef створює зручне ім'я типу led_blinker_t, щоб не писати щоразу "struct ...".
typedef struct {
    gpio_num_t       pin;       // Номер піна ESP32-S3, до якого підключено LED
    uint32_t         toggle_ms; // Інтервал перемикання (півперіод блимання) в мілісекундах
    _Atomic uint32_t toggles;   // Лічильник перемикань. _Atomic захищає змінну при одночасному
                                // записі з blinker_task та читанні з report_task.
} led_blinker_t;

// Таблиця конфігурації всіх світлодіодів.
// Ключове слово static перед змінною на рівні файлу означає, що вона видима
// тільки всередині цього файлу main.c (інкапсуляція).
static led_blinker_t s_leds[] = {
    {GPIO_NUM_4, 200,  0}, // LED_0 на GPIO4: перемикається кожні 200 мс, старт лічильника = 0
    {GPIO_NUM_6, 500,  0}, // LED_1 на GPIO6: перемикається кожні 500 мс
    {GPIO_NUM_5, 1000, 0}, // LED_2 на GPIO5: перемикається кожні 1000 мс
};

// Автоматичний підрахунок кількості елементів у масиві:
// загальний розмір масиву в байтах ділимо на розмір одного елемента.
#define LED_COUNT (sizeof(s_leds) / sizeof(s_leds[0]))

// Оскільки report_task виводить рівно 3 світлодіоди, страхуємося на етапі компіляції.
static_assert(LED_COUNT == 3, "report_task expects exactly 3 LEDs");

// Спільна початкова мітка часу (у "тіках" FreeRTOS — внутрішніх одиницях таймера ОС).
// Потрібна, щоб усі задачі стартували синхронно від однієї точки відліку.
static TickType_t s_start_tick;

// Функція задачі блимання. Її код один, але FreeRTOS запустить 3 незалежні копії
// цієї задачі — по одній для кожного елемента масиву s_leds.
// FreeRTOS вимагає саме таку сигнатуру: void назва(void *arg), де void * — універсальний
// вказівник на будь-які дані, які ми передали при створенні задачі.
static void blinker_task(void *arg) {
    // configASSERT перевіряє умову під час виконання; якщо хиба — зупиняє систему з помилкою.
    configASSERT(arg != NULL);

    // Перетворюємо універсальний вказівник void * на конкретний вказівник led_blinker_t *
    led_blinker_t *led = arg;

    // Переводимо мілісекунди у "тіки" FreeRTOS (наприклад, при 100 Гц 1 тік = 10 мс).
    const TickType_t period = pdMS_TO_TICKS(led->toggle_ms);
    configASSERT(period > 0); // Захист від 0 тіків, інакше задача не віддаватиме процесор іншим

    TickType_t last_wake = s_start_tick; // Час останнього пробудження задачі
    bool on = false;                     // Поточний логічний стан світлодіода (вимкнено)

    // Нескінченний цикл: задача у FreeRTOS не має "просто завершуватися" через return.
    for (;;) {
        // Засинаємо точно до моменту (last_wake + period) і автоматично оновлюємо last_wake.
        // Поки задача спить, вона НЕ витрачає процесорний час і дає працювати іншим задачам.
        // На відміну від звичайного delay(), тут не накопичується похибка часу виконання коду.
        xTaskDelayUntil(&last_wake, period);

        on = !on; // Інвертуємо стан: було false -> стане true, і навпаки

        // Через оператор "->" звертаємося до полів структури за вказівником led.
        // Подаємо на пін 1 (3.3 В, увімкнути) або 0 (0 В, вимкнути).
        gpio_set_level(led->pin, on ? 1U : 0U);

        // Атомарно збільшуємо лічильник на 1 (інша задача не прочитає "напівзаписане" значення).
        // memory_order_relaxed достатньо, бо ця змінна не синхронізує інші дані поруч.
        atomic_fetch_add_explicit(&led->toggles, 1, memory_order_relaxed);
    }
}

// Задача періодичного виводу статистики в консоль (раз на 1000 мс).
static void report_task(void *arg) {
    (void)arg; // Повідомляємо компілятору, що параметр arg не використовується навмисно

    const TickType_t period = pdMS_TO_TICKS(REPORT_PERIOD_MS);
    configASSERT(period > 0);

    TickType_t last_wake = s_start_tick;

    for (;;) {
        xTaskDelayUntil(&last_wake, period);

        // Рахуємо, скільки мілісекунд минуло від старту задач:
        // різницю в тіках множимо на тривалість одного тіка (portTICK_PERIOD_MS).
        const uint32_t elapsed_ms = (uint32_t)((last_wake - s_start_tick) * portTICK_PERIOD_MS);

        // Друкуємо час та лічильники всіх 3 світлодіодів.
        // PRIu32 — стандартний макрос для друку uint32_t, %d — для звичайного int.
        // atomic_load_explicit безпечно читає значення лічильника, яке змінюють інші задачі.
        ESP_LOGI(TAG,
                 "t=%" PRIu32 "ms: LED_0(GPIO%d)=%" PRIu32 " LED_1(GPIO%d)=%" PRIu32 " LED_2(GPIO%d)=%" PRIu32,
                 elapsed_ms,
                 (int)s_leds[0].pin, atomic_load_explicit(&s_leds[0].toggles, memory_order_relaxed),
                 (int)s_leds[1].pin, atomic_load_explicit(&s_leds[1].toggles, memory_order_relaxed),
                 (int)s_leds[2].pin, atomic_load_explicit(&s_leds[2].toggles, memory_order_relaxed));
    }
}

// Налаштування всіх пінів світлодіодів як виходів (OUTPUT).
static void leds_init(void) {
    // ESP-IDF дозволяє налаштувати багато пінів за один виклик через 64-бітну бітову маску:
    // якщо біт №N дорівнює 1, то пін GPIO_N буде налаштований.
    uint64_t mask = 0;

    for (size_t i = 0; i < LED_COUNT; ++i) {
        // Переконуємося, що вибраний пін фізично може працювати на вивід сигналу
        configASSERT(GPIO_IS_VALID_OUTPUT_GPIO(s_leds[i].pin));

        // 1ULL (unsigned long long) — 64-бітна одиниця; зсуваємо її вліво на номер піна
        // та додаємо до маски операцією побітового АБО (|=).
        mask |= 1ULL << s_leds[i].pin;

        // Завчасно виставляємо на виході 0 В, щоб світлодіод не блимнув при ініціалізації.
        // ESP_ERROR_CHECK автоматично зупинить програму, якщо функція поверне код помилки.
        ESP_ERROR_CHECK(gpio_set_level(s_leds[i].pin, 0));
    }

    // Ініціалізація структури конфігурації GPIO (іменовані поля C99/C11).
    // Невказані поля (підтяжки pull-up/pull-down та переривання) автоматично стануть 0 (вимкнені).
    const gpio_config_t conf = {
        .pin_bit_mask = mask,
        .mode         = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&conf));
}

// Точка входу в програму ESP-IDF (аналог setup(), але працює вже всередині задачі FreeRTOS).
// Після запуску наших задач app_main завершується, а створені задачі продовжують жити далі.
void app_main(void) {
    leds_init();

    // Фіксуємо поточний час у тіках — від нього відштовхуватимуться всі задачі
    s_start_tick = xTaskGetTickCount();

    // У циклі створюємо по одній незалежній задачі для кожного світлодіода
    for (size_t i = 0; i < LED_COUNT; ++i) {
        // Буфер для текстової назви задачі (максимальну довжину визначає FreeRTOS)
        char name[configMAX_TASK_NAME_LEN];
        // snprintf записує назву "LED_0", "LED_1", "LED_2" без ризику вийти за межі масиву name
        // (%zu — специфікатор для беззнакового типу size_t)
        snprintf(name, sizeof(name), "LED_%zu", i);

        // Створюємо задачу на ядрі APP_CORE:
        //   blinker_task    — яка функція виконуватиметься
        //   name            — ім'я задачі для відлагодження
        //   LED_STACK_BYTES — розмір стека в байтах
        //   &s_leds[i]      — адреса конкретного елемента масиву (передається в void *arg)
        //   PRIO_LED        — пріоритет задачі
        //   NULL            — дескриптор (handle) не зберігаємо, бо не плануємо видаляти задачу
        //   APP_CORE        — номер ядра процесора (1)
        const BaseType_t res = xTaskCreatePinnedToCore(
            blinker_task, name, LED_STACK_BYTES, &s_leds[i], PRIO_LED, NULL, APP_CORE);
        configASSERT(res == pdPASS); // pdPASS означає, що задача успішно створена
    }

    // Створюємо задачу для періодичного друку звіту (аргумент не потрібен -> передаємо NULL)
    const BaseType_t res = xTaskCreatePinnedToCore(
        report_task, "REPORT", REPORT_STACK_BYTES, NULL, PRIO_REPORT, NULL, APP_CORE);
    configASSERT(res == pdPASS);
}
