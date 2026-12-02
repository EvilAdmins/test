#pragma once
// =====================================================================
// Конфигурация автоматики «тест» — ESP32-S3-DevKitC-1 N16R8
// Режимы: Ректификация, НБК
// =====================================================================

// ---------- Распиновка ----------
#define PIN_RM2M_RAZGON   1   // клемма «Разгон» РМ2м (оптореле платы расширения)
#define PIN_RM2M_PAUSE    2   // клемма «Пауза» РМ2м (оптореле платы расширения)
#define PIN_ONE_WIRE      4   // шина DS18B20 (6 датчиков)
#define PIN_WATER_FLOW    5   // YF-S201, импульсы расхода воды
#define PIN_PRESSURE      6   // аналоговый датчик давления в кубе (ADC)
#define PIN_BUZZER        7   // зуммер
#define PIN_BTN           15  // кнопка Старт/Стоп (на GND)
#define OLED_SDA          8   // дисплей SSD1306
#define OLED_SCL          9
#define PIN_WATER_VALVE   16  // опциональное реле клапана воды
#define PZEM_RX           17  // UART1: TX PZEM -> ESP32
#define PZEM_TX           18  // UART1: RX PZEM <- ESP32

// ---------- Датчики DS18B20: индексы ----------
#define IDX_CUBE          0   // куб
#define IDX_TSARGA        1   // царга
#define IDX_TCA           2   // ТСА (дефлегматор)
#define IDX_WATER_OUT1    3   // вода на выходе, холодильник
#define IDX_WATER_OUT2    4   // вода на выходе, дефлегматор
#define IDX_SPARE         5   // резерв / пар

// ---------- Калибровка расхода воды YF-S201 ----------
#define FLOW_PULSES_PER_L 450.0f   // импульсов на литр (~7.5 имп/с на 1 л/мин)

// ---------- Калибровка датчика давления ----------
#define PRESSURE_ZERO_V   0.33f    // напряжение при нулевом давлении, В
#define PRESSURE_KPA_PER_V 100.0f  // кПа на вольт (подобрать по паспорту датчика)

// ---------- Wi-Fi и веб-интерфейс ----------
#define WIFI_SSID        "MyWiFi"     // имя сети
#define WIFI_PASS        "password"   // пароль сети
#define WEB_PORT         80           // порт веб-сервера

// ---------- Уставки и пороги ----------
#define CUBE_TEMP_MAX         100.0f  // аварийная Т куба, °C
#define PRESSURE_ALARM_KPA    25.0f   // аварийное давление в кубе, кПа
#define WATER_OUT_TEMP_MAX    55.0f   // аварийная Т воды на выходе, °C
#define WATER_MIN_FLOW_LMIN   0.8f    // минимальный расход воды, л/мин
#define WATER_LOST_TIMEOUT_MS 15000UL // нет воды дольше -> тревога
#define TCA_TEMP_MAX          60.0f   // аварийная Т ТСА

// ---------- Ректификация ----------
#define RECT_STAB_MIN_S       900UL   // минимальная стабилизация «на себя», с
#define RECT_HEADS_TEMP       78.5f   // контрольная Т при отборе голов (ориентир)
#define RECT_BODY_TSARGA_BAND 0.3f    // допустимый дрейф Т царги на теле, °C

// ---------- НБК ----------
#define NBK_STEAM_SETPOINT    88.0f   // уставка Т пара для НБК, °C
#define NBK_STEAM_TOL         1.5f    // допуск по Т пара, °C
