// =====================================================================
// Автоматика для ректификационной колонны (проект «тест»)
// Платформа: ESP32-S3-DevKitC-1 N16R8 (Arduino, PlatformIO)
// Образец: проект «Самовар» (LKosoj)
// Синхронизировано с веб-интерфейсом avtomatika-ui (см. CHANGELOG.md).
// =====================================================================
#include <Arduino.h>
#include <Wire.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Adafruit_MAX31865.h>          // PT1000 (царга верх/низ) через MAX31865
#include <PZEM004Tv30.h>
#include <Adafruit_ST7789.h>            // TFT ST7789 2.0" 240×320 (SPI) — с Сессии 35 вместо OLED SSD1306
#include <RTClib.h>                    // DS3231 — часы реального времени (I2C)
#include <SPI.h>
#include <SD.h>                        // MicroSD — журнал на карте (SPI)
#include <WiFi.h>
#include <ESPmDNS.h>                   // http://avtomatika.local в домашней сети
#include <HTTPClient.h>
#include <WiFiClientSecure.h>          // скачивание морды с GitHub (HTTPS)
#include <PubSubClient.h>              // облако: MQTT (удалённое управление)
#include <ESPAsyncWebServer.h>
#include <Preferences.h>
#include "web.h"

#include "config.h"
#include "certs.h"                         // корневые CA (ISRG Root X1/X2) — TLS без setInsecure

// ---------- Оборудование ----------
OneWire oneWire(PIN_ONE_WIRE);
DallasTemperature ds(&oneWire);
// PT1000 через MAX31865 на SPI-шине SD-карты (свой CS у каждого модуля)
Adafruit_MAX31865 rtdTs1(PIN_RTD_TS1_CS);
Adafruit_MAX31865 rtdTs2(PIN_RTD_TS2_CS);
bool rtdOk = false;                    // ответили ли оба MAX31865 при старте
uint8_t rtdFault = 0;                  // последняя ошибка RTD (обрыв/КЗ)
PZEM004Tv30 pzem(Serial1, PZEM_RX, PZEM_TX);
Adafruit_ST7789 tft(&SPI, PIN_TFT_CS, PIN_TFT_DC, PIN_TFT_RST);  // общий SPI с SD/MAX31865
RTC_DS3231 rtc;                        // DS3231 на той же шине I2C (адрес 0x68)
bool rtcOk = false;                    // ответила ли RTC при старте
bool sdOk = false;                     // смонтирована ли карта MicroSD
String wifiSsid = "", wifiPass = "";   // учётные данные домашней сети (NVS+SD, веб-морда)
bool staConnected = false;             // подключена ли домашняя сеть
String apSsid = WIFI_AP_SSID, apPass = WIFI_AP_PASS; // собственная сеть автоматики (NVS+SD, веб-морда)
volatile bool uiUpdReq = false;        // запрос на обновление морды с GitHub
// Облако (MQTT): удалённое управление из интернета. Настройки брокера — NVS+SD,
// вкладка «Сеть». Из облака принимаются: аварийный стоп, клапан воды и источник
// управления (ctl_cloud/ctl_local — решение заказчика 2026-12-30). Остальное — игнор.
String mqttHost = MQTT_DEFAULT_HOST, mqttUser = MQTT_DEFAULT_USER;
String mqttPass = MQTT_DEFAULT_PASS, mqttDevId = MQTT_DEFAULT_DEVID;
uint16_t mqttPort = MQTT_DEFAULT_PORT;
bool mqttOk = false;                   // подключён ли брокер
uint32_t lastMqttTry = 0, lastTelemetry = 0;
// Источник управления (решение заказчика 2026-12-30): false = «Локально» (по умолчанию,
// аварий по потере связи НЕТ), true = «Облако» (при потере связи с брокером дольше
// MQTT_LOST_EMG_MS и запущенном процессе — аварийное отключение). Выбор присылают
// морды: команда ctl_cloud / ctl_local (POST /api/cmd или топик cmd/... из облака).
// Хранится в NVS — переживает перезагрузку.
bool ctlCloud = false;
uint32_t lastMqttOk = 0;               // время последнего успешного контакта с брокером, мс
Preferences nvs;   // хранение настроек веб-морды (как localStorage в браузере)

// ---------- Состояние ----------
// Режим один — Ректификация.

float tCube = NAN, tTsarga = NAN, tSteam = NAN, tTca = NAN, tWater1 = NAN, tWater2 = NAN;
float dsOffset[DS_COUNT] = {};             // смещения DS18B20 (калибровка, веб-морда)
float rtdOffset[2] = {0, 0};               // смещения PT1000: [0] царга верх, [1] царга низ

// ---------- T-007: привязка датчиков к ролям (морда «Калибровка» → «Привязка датчиков») ----------
// DS18B20: «роль → 64-битный серийник» (NVS «dsBind», 4×8 байт). 8 нулевых байтов =
// роль НЕ привязана — тогда её температура берётся по порядку шины (IDX_*, прежнее
// поведение до калибровки). Один адрес — одна роль (морда снимает дубли автоматически).
// PT1000: «роль → канал MAX31865» (NVS «rtdBind», 2 байта: 0 = GPIO12, 1 = GPIO13).
// По умолчанию верх = GPIO12, низ = GPIO13 (прежнее поведение); привязка всегда задана.
uint8_t dsBind[DS_COUNT][8] = {};          // адрес роли DS18B20 (нули = не привязана)
bool    dsBindHas[DS_COUNT] = {};          // роль привязана? (после settingsLoad)
uint8_t dsScanAddr[8][8] = {};             // скан шины: адреса найденных датчиков
float   dsScanTemp[8] = {};                // скан шины: показания тех же датчиков
uint8_t dsScanCnt = 0;                     // сколько нашлось (максимум 8)
uint8_t dsFailCnt[DS_COUNT] = {};          // подряд неудачных чтений ПРИВЯЗАННОЙ роли
uint8_t dsRoleSt[DS_COUNT] = {};           // статус роли для морд: 0 не привязана / 1 ок / 2 потерян
uint8_t rtdBind[2] = {0, 1};               // [0] «Царга 1 (верх)» → канал, [1] «Царга 2 (низ)» → канал
float   rtdRaw[2] = {NAN, NAN};            // сырые показания каналов: [0] GPIO12, [1] GPIO13
uint8_t rtdFailCnt[2] = {};                // подряд ошибок канала MAX31865 (0=GPIO12, 1=GPIO13)
uint8_t rtdSt[2] = {1, 1};                 // статус роли PT1000: 1 ок / 2 потерян
static const char* DS_ROLE_NAME[DS_COUNT]  = {"ТСА", "Куб", "Вода вых.1", "Вода вых.2"};
static const char* RTD_ROLE_NAME[2]        = {"Царга 1 (верх)", "Царга 2 (низ)"};
float pressureKpa = 0;
float flowLmin = 0;
float powerW = 0, energyKwh = 0;
bool pzemOk = false;                       // последний опрос PZEM-004T успешен?
float selectionRate = 0;   // расчётная скорость отбора текущей фазы, мл/ч

volatile uint32_t flowPulses = 0;
void IRAM_ATTR flowIsr() { flowPulses++; }

// ---------- Датчик протечки: лента KonNaD, зона 1 (периметр основания) ----------
// Пассивный 2-проводный шлейф на GPIO14 (внешняя подтяжка 100 кОм к 3,3 В):
// сухо — цепь разомкнута, пин HIGH; вода замыкает электроды на GND — пин LOW.
bool leak1 = false;                       // вода на ленте (подтверждено антидребезгом)

void webLogAdd(const String& s);          // (определение ниже)
void emergencyStop(const String& why, bool leak = false, bool closeW2 = false); // (определение ниже)
void rectProcessReset();                  // сброс фаз ректификации (определение ниже)

void readLeak() {
  static uint32_t wetSince = 0;
  if (digitalRead(PIN_LEAK_1) == LEAK_WET_STATE) {
    if (wetSince == 0) wetSince = millis();
    else if (!leak1 && millis() - wetSince >= LEAK_DEBOUNCE_MS) {
      leak1 = true;                       // аварийный флаг — в /api/status и телеметрии
      emergencyStop("ПРОТЕЧКА: периметр основания (KonNaD)", true);
    }
  } else {
    wetSince = 0;
    if (leak1) { leak1 = false; webLogAdd("Лента протечки сухая — тревогу снять кнопкой Стоп"); }
  }
}

uint32_t waterLostSince = 0;
bool emgAlarm = false;
String alarmMsg = "";

uint32_t lastLcd = 0, lastDs = 0, lastPzem = 0;
// П-3 (Сессия 57): неблокирующие DS18B20 — конверт запускается без ожидания,
// чтение готовых показаний через DS_CONV_MS (config.h). Пока конверт идёт
// (~375 мс при 11 бит), loop свободен: клапаны, дозирование, MQTT, веб-сервер
// не простаивают.
bool     dsConvWait = false;   // конверт DS18B20 запущен и ещё не прочитан
uint32_t dsReqMs = 0;          // millis() момента запуска конверта

String rtcNowStr() {                   // «2026-12-08 15:40» из DS3231; при отсутствии RTC — пусто
  if (!rtcOk) return "";
  DateTime t = rtc.now();
  char buf[20];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d",
           t.year(), t.month(), t.day(), t.hour(), t.minute());
  return String(buf);
}

// ---------- MicroSD: журнал событий на карте (/journal.csv) ----------
// Формат строки: «дата-время; событие». Без RTC — метка от millis(). Пишем
// только ключевые события: итоги процесса, тревоги, старт/стоп (переживают сброс питания).
void sdLog(const String& event) {
  if (!sdOk) return;
  File f = SD.open("/journal.csv", FILE_APPEND);
  if (!f) return;
  String ts = rtcOk ? rtcNowStr() : String(millis() / 1000) + "s";
  f.println(ts + ";" + event);
  f.close();
}

// ---------- Веб-интерфейс ----------
AsyncWebServer server(WEB_PORT);
bool razgonOn = false, pauseOn = false;
bool running = false;                       // процесс запущен (Старт)
String webLog[40]; int webLogIdx = 0;       // кольцевой журнал для страницы

void webLogAdd(const String& s) {
  uint32_t sec = millis() / 1000;
  webLog[webLogIdx] = String(sec / 60) + "м " + String(sec % 60) + "с  " + s;
  webLogIdx = (webLogIdx + 1) % 40;
}

// ---------- Клапаны отбора (нормально закрытые) ----------
// НЗ-клапан: обесточен = закрыт (безопасно при аварии/перезагрузке).
// Отбор регулируется времязадающим дозированием: внутри периода клапан
// открыт долю времени = скорость / пропускная способность клапана.
// Узел №1 — головы (в ректификации — «основные», в теле — «пастеризация»
// при включённом режиме пастеризации), узел №2 — тело.
enum SelPhase { SEL_OFF, SEL_HEADS, SEL_BODY };
SelPhase selPhase = SEL_OFF;

// --- настройки дозирования (меняются из веб-морды, хранятся в NVS) ---
float selPeriod = SEL_PERIOD_S;         // период дозирования, с
float headsRate  = HEADS_RATE_DEFAULT;  // мл/ч, основные головы
float pastRate   = PAST_RATE_DEFAULT;   // мл/ч, головы в пастеризации
float bodyRate   = BODY_RATE_DEFAULT;   // мл/ч, тело
bool  pastOn     = false;               // «Отбор голов в пастеризации» ВКЛ/ВЫКЛ
float headsTarget = HEADS_TARGET_DEFAULT; // целевой объём голов, мл (0 = нет)
float bodyTarget  = BODY_TARGET_DEFAULT;  // целевой объём тела, мл (0 = нет)

// --- калибровки клапанов (поток при 100% открытия, мл/ч; NVS) ---
float waterValveMax = WATER_VALVE_MAX_DEFAULT;
float headsValveMax = HEADS_VALVE_MAX_DEFAULT;
float bodyValveMax  = BODY_VALVE_MAX_DEFAULT;
float flowPulsesPerL = FLOW_PULSES_PER_L;  // импульсов на литр YF-S201

bool valveHeadsOpen = false, valveBodyOpen = false;
float selVolumeHeadMl = 0;   // основные головы (фаза HEADS)
float selVolumePastMl = 0;   // головы в пастеризации (параллельно с телом)
float selVolumeBodyMl = 0;   // тело
float waterLitres = 0;       // счётчик воды за процесс, л (плитка «Расход воды, л»)

void processFinish();   // (определение ниже) завершение процесса с итогом в журнал

void valveWrite(int pin, bool open) { digitalWrite(pin, open ? VALVE_OPEN_STATE : !VALVE_OPEN_STATE); }

void valvesAllClosed() {
  valveWrite(PIN_VALVE_HEADS, false);
  valveWrite(PIN_VALVE_BODY, false);
  valveHeadsOpen = false;
  valveBodyOpen = false;
}

// ---------- Клапан подачи воды (НО) и термостат ----------
// Семантика веб-морды: состояние «питание» — ВКЛ = клапан ЗАКРЫТ,
// ВЫКЛ = клапан ОТКРЫТ; «АВТО» = термостат по максимуму из вых.1/вых.2.
enum WMode { W_AUTO, W_MAN_OFF, W_MAN_ON };
WMode wMode = W_AUTO;
// T-017 (Сессия 61): ручные режимы клапанов (АВТО/ВЫКЛ/ВКЛ) — приоритет над
// автоматикой. Хранятся только в памяти: после перезагрузки куба все клапаны
// возвращаются под автоматику (АВТО) — безопасный дефолт (как у Воды №1).
// Авария (пролив/«Аварийный стоп») выше ручного режима.
WMode selMan1 = W_AUTO;   // узел №1 — головы (+пастеризация): ВКЛ = открыт постоянно
WMode selMan2 = W_AUTO;   // узел №2 — тело: ВКЛ = открыт постоянно
WMode w2Mode  = W_AUTO;   // Вода №2 (НО): ВКЛ = питание → ЗАКРЫТ; ВЫКЛ = без питания → ОТКРЫТ
bool wPower = false;          // питание на катушке НО-клапана (true = клапан ЗАКРЫТ)
float wTMax = WATER_T_MAX_DEFAULT;   // пороги термостата (NVS)
float wTMin = WATER_T_MIN_DEFAULT;

void waterValveApply(bool power) {
  wPower = power;
  digitalWrite(PIN_WATER_VALVE, power ? WATER_VALVE_POWER_STATE : !WATER_VALVE_POWER_STATE);
}

void waterProcess() {
  bool power;
  if (wMode == W_AUTO) {
    // Термостат: контролируем максимум из Т воды вых.1/вых.2 (как в веб-морде).
    float tW = NAN;
    if (!isnan(tWater1) && !isnan(tWater2)) tW = tWater1 > tWater2 ? tWater1 : tWater2;
    else if (!isnan(tWater1)) tW = tWater1;
    else if (!isnan(tWater2)) tW = tWater2;
    if (!isnan(tW)) {
      if (tW >= wTMax) wPower = false;        // перегрев → питание ВЫКЛ → клапан ОТКРЫТ
      else if (tW <= wTMin) wPower = true;    // остыло до Мин → питание ВКЛ → клапан ЗАКРЫТ
      // между порогами клапан держит прежнее состояние (гистерезис)
    }
    power = wPower;
  } else power = (wMode == W_MAN_ON);         // ручное: ВКЛ = закрыт, ВЫКЛ = открыт
  waterValveApply(power);
}

// ---------- Клапан подачи воды №2 (НО, GPIO47): перекрытие воды при проливе/«Аварийном стопе» ----------
// Второй НО-клапан: без питания — ОТКРЫТ (вода идёт); питание подано (HIGH) = ЗАКРЫТ.
// Управляется ТОЛЬКО аварийной логикой: пролив (KonNaD, GPIO14) или «Аварийный стоп»
// подают питание (вода перекрыта); перекрытие держится до команды «Снять аварию»
// (emg_clear). Ручного/автоматического управления у клапана №2 нет: в нормальной
// работе клапан обесточен — вода идёт (безопасно при перезагрузке).
bool w2Power = false;      // питание на катушке клапана №2 (true = клапан ЗАКРЫТ, вода перекрыта)
bool w2Latched = false;    // вода перекрыта аварийно — держится до «Снять аварию»
SelPhase preEmgPhase = SEL_OFF;  // фаза отбора до аварии — для возврата после «Снять аварию»
bool emgRestore = false;   // текущая стабилизация — пост-аварийная (после «Снять аварию»)

void waterValve2Apply(bool power) {
  w2Power = power;
  digitalWrite(PIN_WATER_VALVE_2, power ? WATER_VALVE_POWER_STATE : !WATER_VALVE_POWER_STATE);
}

// T-017 (Сессия 61): применение ручного режима Воды №2 — вызывается на каждом
// проходе loop(). Приоритет аварии: пока w2Latched (пролив/«Аварийный стоп»),
// питание подаётся (вода ЗАКРЫТА) независимо от выбора оператора. П-2 fail-safe
// не затронут: потеря связи закрывает клапаны отбора, воду №2 НЕ перекрывает
// (emergencyStop с closeW2=false latch не ставит). АВТО/ВЫКЛ — клапан обесточен
// (НО: ОТКРЫТ), ВКЛ — питание подано (НО: ЗАКРЫТ).
void waterValve2Manual() {
  waterValve2Apply(w2Latched || w2Mode == W_MAN_ON);
}

// ---------- Дозирование отбора ----------
void selectionDose() {
  // АВАРИЯ (П-1, Сессия 50): дозирование остановлено, ВСЕ клапаны отбора закрыты.
  // Раньше клапаны закрывались только один раз в emergencyStop(), а этот вызов
  // на каждом проходе loop() снова открывал их на свою долю периода — во время
  // тревоги отбор продолжался. Теперь при emgAlarm клапаны принудительно держатся
  // закрытыми на КАЖДОМ проходе loop(), объёмы не начисляются, selectionRate = 0.
  static uint32_t lastTick = 0;
  if (emgAlarm) {
    if (selPhase != SEL_OFF || valveHeadsOpen || valveBodyOpen) valvesAllClosed();
    lastTick = 0;                    // после снятия аварии dt не копит время простоя
    selectionRate = 0;               // честный «0 мл/ч» в морде/телеметрии
    return;
  }
  // пропорциональную заданной скорости. Доля считается от пропускной
  // способности СВОЕГО клапана (калибровки «Счетчик отбора» веб-морды):
  // узел №1 — головыValveMax (основные головы и пастеризация), узел №2 — bodyValveMax.
  static uint32_t periodStart = 0;
  uint32_t now = millis();
  if (periodStart == 0 || now - periodStart >= (uint32_t)(selPeriod * 1000))
    periodStart = now;
  uint32_t inPeriod = now - periodStart;

  bool headsOpen = false, bodyOpen = false;
  // T-017 (Сессия 61): ручной режим узла имеет приоритет над ШИМ дозирования.
  // ВКЛ — клапан открыт постоянно; ВЫКЛ — закрыт принудительно; АВТО — ШИМ как раньше.
  if (selMan1 != W_AUTO) {
    headsOpen = selMan1 == W_MAN_ON;
  } else if (selPhase == SEL_HEADS && headsRate > 0) {
    float duty = fminf(1.0f, headsRate / headsValveMax);        // доля периода, 0..1
    headsOpen = inPeriod < (uint32_t)(duty * selPeriod * 1000);
  }
  if (selMan2 != W_AUTO) {
    bodyOpen = selMan2 == W_MAN_ON;
  } else if (selPhase == SEL_BODY && bodyRate > 0) {
    float duty = fminf(1.0f, bodyRate / bodyValveMax);
    bodyOpen = inPeriod < (uint32_t)(duty * selPeriod * 1000);
  }
  // Пастеризация: в фазе тела при ВКЛ отборе узел №1 дозирует pastRate
  // параллельно с телом (независимая доля, тот же период), без цели по объёму.
  // При ручном ВКЛ узла №1 клапан уже открыт — паста течёт, учёт по пропускной
  // способности узла; при ВЫКЛ узла паста не течёт.
  bool pastOpen = false;
  if (selPhase == SEL_BODY && pastOn && pastRate > 0) {
    if (selMan1 == W_MAN_ON) pastOpen = true;
    else if (selMan1 == W_AUTO) {
      float duty = fminf(1.0f, pastRate / headsValveMax);
      pastOpen = inPeriod < (uint32_t)(duty * selPeriod * 1000);
    }
  }
  valveWrite(PIN_VALVE_HEADS, headsOpen || pastOpen);   // узел №1: головы ИЛИ пастеризация
  valveWrite(PIN_VALVE_BODY, bodyOpen);
  valveHeadsOpen = headsOpen || pastOpen;
  valveBodyOpen = bodyOpen;

  // Учёт отобранного объёма (расчётный: заданная скорость × время открытого состояния).
  // lastTick объявлен в начале функции (общий с аварийным выходом П-1).
  // T-017 (Сессия 61): учёт с ручными режимами. АВТО — как раньше (заданная
  // скорость × время открытого состояния). Ручной ВКЛ — клапан открыт ПОЛНОСТЬЮ,
  // учёт по пропускной способности узла («Поток клапана 100%» на «Калибровке»).
  // Ручной ВЫКЛ — клапан закрыт, учёт не идёт (headsOpen=false). Цели считаются.
  float dt = lastTick ? (now - lastTick) / 1000.0f : 0;
  lastTick = now;
  if (headsOpen) selVolumeHeadMl += (selMan1 == W_MAN_ON ? headsValveMax : headsRate) / 3600.0f * dt;
  if (pastOpen)  selVolumePastMl  += (selMan1 == W_MAN_ON ? headsValveMax : pastRate) / 3600.0f * dt;
  if (bodyOpen)  selVolumeBodyMl  += (selMan2 == W_MAN_ON ? bodyValveMax : bodyRate) / 3600.0f * dt;

  // Автопереход/автофиниш по целевым объёмам (веб-морда: «Объём голов/тела, мл»)
  if (running && !emgAlarm) {
    if (selPhase == SEL_HEADS && headsTarget > 0 && selVolumeHeadMl >= headsTarget) {
      webLogAdd("Цель голов достигнута: " + String((int)selVolumeHeadMl) + " мл → тело");
      selPhase = SEL_BODY;
      webLogAdd("Отбор: Тело (узел №2)");
    }
    if (selPhase == SEL_BODY && bodyTarget > 0 && selVolumeBodyMl >= bodyTarget) {
      webLogAdd("Цель тела достигнута: " + String((int)selVolumeBodyMl) + " мл — процесс завершён");
      processFinish();
    }
  }
  selectionRate = selPhase == SEL_HEADS ? headsRate : selPhase == SEL_BODY ? bodyRate : 0;
}

void selectionStop() {
  if (selPhase != SEL_OFF) webLogAdd("Отбор остановлен");
  selPhase = SEL_OFF;
  valvesAllClosed();
}

void selectionStart(SelPhase ph) {
  const char* name = ph == SEL_HEADS ? "Головы основные (узел №1)"
                                     : "Тело (узел №2)";
  selPhase = ph;
  webLogAdd(String("Отбор: ") + name);
}

// ---------- РМ-2м (регулятор-стабилизатор мощности ТЭНа, АКИП-Дон) ----------
// Дискретное управление клеммами управления: «Р» (Разгон = полная мощность)
// и «В» (Выключение/Пауза = напряжение на нагрузку перекрыто). Общий контакт — «+».
// Рабочую мощность РМ-2м держит сам (уставка в ячейке предустановок, стабилизация ±1 В).
void rm2mRazgon(bool on) { digitalWrite(PIN_RM2M_RAZGON, on ? HIGH : LOW); razgonOn = on;
  webLogAdd(on ? "Разгон ВКЛ" : "Разгон ВЫКЛ"); }
void rm2mPause(bool on)  { digitalWrite(PIN_RM2M_PAUSE, on ? HIGH : LOW); pauseOn = on;
  webLogAdd(on ? "Пауза отбора ВКЛ" : "Пауза отбора ВЫКЛ"); }

void setPowerMode(bool razgon) {
  // РМ-2м: разгон = клемма «Р» замкнута = полная мощность (выход колонны на режим);
  // пауза снята = рабочий отбор, мощность держит сам РМ-2м.
  rm2mRazgon(razgon);
  if (razgon) rm2mPause(false);
}

// ---------- Итоги процесса (веб-морда: журнал при остановке) ----------
uint32_t processStartMs = 0;
float energyAtStart = 0;

void processFinish() {
  // Итог: время работы, израсходованные кВт·ч, литры воды — в журнал.
  uint32_t sec = processStartMs ? (millis() - processStartMs) / 1000 : 0;
  float kwh = energyKwh - energyAtStart;
  if (kwh < 0) kwh = 0;
  webLogAdd((rtcOk ? "[" + rtcNowStr() + "] " : "") + "Итог: " + String(sec / 3600) + "ч " +
            String((sec % 3600) / 60) + "м, " +
            String(kwh, 2) + " кВт·ч, вода " + String(waterLitres, 1) + " л");
  sdLog("Итог: " + String(sec / 3600) + "ч " + String((sec % 3600) / 60) + "м, " +
        String(kwh, 2) + " кВт·ч, вода " + String(waterLitres, 1) + " л");
  running = false;
  selectionStop();
  rectProcessReset();                   // фазы ректификации — в исходное (разгон) для нового Старта
}

void emergencyStop(const String& why, bool leak, bool closeW2) {
  emgAlarm = true;
  alarmMsg = why;
  preEmgPhase = selPhase;               // запомнить фазу отбора до аварии (для «Снять аварию»)
  emgRestore = false;
  valvesAllClosed();                    // НЗ-клапаны отбора закрыть
  if (!leak) waterValveApply(false);    // НО-клапан воды №1: питание ВЫКЛ = ОТКРЫТ (вода охлаждает).
                                        // При ПРОЛИВЕ клапан №1 НЕ трогается — термостат продолжает
                                        // регулировать температуру воды на выходе (wMode не меняется)
  if (leak || closeW2) {                // пролив или «Аварийный стоп»: перекрыть воду клапаном №2;
                                        // перекрытие держится до «Снять аварию» (emg_clear)
    w2Latched = true;
    waterValve2Apply(true);
  }
  rm2mPause(true);                      // клемма «В» — снятие мощности РМ-2м
  rm2mRazgon(false);
  digitalWrite(PIN_BUZZER, HIGH);
  Serial.println("ALARM: " + why);
  sdLog("ТРЕВОГА: " + why);
}

// ---------- Датчики ----------
// T-007: хелперы привязки ролей. Скан шины (адреса + показания) выполняется в
// readDs() после общего requestTemperatures(); чтение ролей — по серийнику.
int dsScanFindAddr(const uint8_t* a) {
  for (uint8_t i = 0; i < dsScanCnt; i++)
    if (memcmp(dsScanAddr[i], a, 8) == 0) return i;
  return -1;
}

String dsAddrHex(const uint8_t* a) {
  char buf[17];
  for (int i = 0; i < 8; i++) sprintf(buf + i * 2, "%02X", a[i]);
  buf[16] = 0;
  return String(buf);
}

// Температура роли DS18B20: по привязанному серийнику или (не привязана) по
// порядку шины. Обновляет dsFailCnt[role] (подряд неудачных чтений — для
// аварийного стопа) и dsRoleSt[role] (0 не привязана / 1 ок / 2 потерян).
float dsRoleTemp(uint8_t role) {
  if (!dsBindHas[role]) { dsRoleSt[role] = 0; return ds.getTempCByIndex(role); }
  int k = dsScanFindAddr(dsBind[role]);
  if (k >= 0 && dsScanTemp[k] > -100.0f) {     // −127 = DEVICE_DISCONNECTED (отвал)
    dsFailCnt[role] = 0;
    dsRoleSt[role] = 1;
    return dsScanTemp[k];
  }
  if (dsFailCnt[role] < 255) dsFailCnt[role]++;
  dsRoleSt[role] = 2;
  return -127.0f;                              // как при обычном отвале датчика
}

void readDs() {
  // П-3 (Сессия 57): конверт запускается ЗАРАНЕЕ и без ожидания (в loop() —
  // requestTemperatures() при setWaitForConversion(false)); сюда попадаем через
  // DS_CONV_MS после запуска, когда показания готовы — здесь ТОЛЬКО чтение
  // скратчпадов, loop не замирает. Дальше — прежний код (T-007):
  // скан шины — адреса и показания всех найденных датчиков (чтение из
  // скратчпадов, нового конверта не запускаем). Роль привязана (NVS, морда
  // «Калибровка» → «Привязка датчиков») → температура по адресу привязки;
  // НЕ привязана → прежний путь: по порядку шины (IDX_*). Точки: ТСА, куб,
  // вода вых.1, вода вых.2; «Царга 1 (верх)»/«Царга 2 (низ)» — только PT1000.
  dsScanCnt = 0;
  uint8_t devCnt = ds.getDeviceCount();
  if (devCnt > 8) devCnt = 8;
  for (uint8_t i = 0; i < devCnt; i++) {
    uint8_t a[8];
    if (!ds.getAddress(a, i)) continue;
    memcpy(dsScanAddr[dsScanCnt], a, 8);
    dsScanTemp[dsScanCnt] = ds.getTempCByIndex(i);
    dsScanCnt++;
  }
  // Показания ролей с калибровочными смещениями (веб-морда: «Смещения DS18B20, °C»).
  tCube   = dsRoleTemp(IDX_CUBE)        + dsOffset[IDX_CUBE];
  tTca    = dsRoleTemp(IDX_TCA)         + dsOffset[IDX_TCA];
  tWater1 = dsRoleTemp(IDX_WATER_OUT1)  + dsOffset[IDX_WATER_OUT1];
  tWater2 = dsRoleTemp(IDX_WATER_OUT2)  + dsOffset[IDX_WATER_OUT2];
  // Царга 1 (верх) и Царга 2 (низ) — ТОЛЬКО PT1000 через MAX31865;
  // резервных DS18B20 в этих точках больше нет (на шине 4 датчика).
  // Ошибка датчика (обрыв/КЗ) — показания «—» и предупреждение в журнале.
  if (rtdOk) {
    uint8_t f1 = rtdTs1.readFault(), f2 = rtdTs2.readFault();
    rtdTs1.clearFault(); rtdTs2.clearFault();
    // T-007: счётчики подряд ошибок по КАЖДОМУ каналу (0=GPIO12, 1=GPIO13) —
    // для аварийного стопа по потере привязанной роли (Царга 1/2).
    if (f1) { if (rtdFailCnt[0] < 255) rtdFailCnt[0]++; } else rtdFailCnt[0] = 0;
    if (f2) { if (rtdFailCnt[1] < 255) rtdFailCnt[1]++; } else rtdFailCnt[1] = 0;
    if (f1 || f2) {
      rtdFault = f1 | f2;
      tTsarga = NAN; tSteam = NAN;
      rtdRaw[0] = NAN; rtdRaw[1] = NAN;
      rtdSt[0] = (f1 ? 2 : 1);               // привязка ролей PT1000 задана всегда
      rtdSt[1] = (f2 ? 2 : 1);
      static bool rtdWarned = false;
      if (!rtdWarned) { webLogAdd("MAX31865: ошибка датчика — царга 1/2 недоступны (резерва DS18B20 нет)"); rtdWarned = true; }
    } else {
      rtdFault = 0;
      rtdRaw[0] = rtdTs1.temperature(RTD_R_NOMINAL, RTD_RREF);   // канал 0 — GPIO12
      rtdRaw[1] = rtdTs2.temperature(RTD_R_NOMINAL, RTD_RREF);   // канал 1 — GPIO13
      // Привязка «роль → канал» (NVS, морда «Калибровка»): по умолчанию
      // верх = GPIO12, низ = GPIO13 (прежнее поведение). Смещения — по ролям.
      tTsarga = (rtdBind[0] == 1 ? rtdRaw[1] : rtdRaw[0]) + rtdOffset[0];
      tSteam  = (rtdBind[1] == 0 ? rtdRaw[0] : rtdRaw[1]) + rtdOffset[1];
      rtdSt[0] = 1; rtdSt[1] = 1;
    }
  } else { tTsarga = NAN; tSteam = NAN; rtdRaw[0] = NAN; rtdRaw[1] = NAN; rtdSt[0] = 2; rtdSt[1] = 2; }
  // T-007 (решение заказчика Сессии 53): потеря ПРИВЯЗАННОГО датчика при запущенном
  // процессе — авария. Порог — DS_FAIL_ESTOP подряд неудачных чтений (моргнувший
  // контакт не даёт ложный стоп). Вода не перекрывается (leak=false, closeW2=false)
  // — как при потере связи с облаком; снятие — вручную «Снять аварию».
  if (running && !emgAlarm) {
    if (dsBindHas[IDX_TCA] && dsFailCnt[IDX_TCA] >= DS_FAIL_ESTOP)
      emergencyStop("Потеря датчика ТСА (не найден на шине)", false, false);
    else if (rtdFailCnt[rtdBind[0]] >= DS_FAIL_ESTOP)
      emergencyStop(String("Потеря PT1000: ") + RTD_ROLE_NAME[0], false, false);
    else if (rtdFailCnt[rtdBind[1]] >= DS_FAIL_ESTOP)
      emergencyStop(String("Потеря PT1000: ") + RTD_ROLE_NAME[1], false, false);
  }
}

void readFlow() {
  static uint32_t last = 0;
  static uint32_t lastPulses = 0;
  static bool waterCounting = false;
  uint32_t now = millis();
  if (now - last >= 1000) {
    uint32_t p = flowPulses;
    flowLmin = (p - lastPulses) / flowPulsesPerL * 60.0f / ((now - last) / 1000.0f);
    lastPulses = p;
    last = now;
    // Счётчик литров за процесс (плитка «Расход воды, л»)
    if (running && !emgAlarm) {
      if (!waterCounting) waterCounting = true;  // продолжаем с текущего значения:
      waterLitres += flowLmin / 60.0f;           // обнуление — ТОЛЬКО командами razgon/start
    } else waterCounting = false;                // (новый процесс); «Снять аварию» счёт
                                                 // НЕ сбрасывает — итог продолжает считаться
  }
}

void readPressure() {
  float v = analogReadMilliVolts(PIN_PRESSURE) / 1000.0f;
  pressureKpa = (v - PRESSURE_ZERO_V) * PRESSURE_KPA_PER_V;
  if (pressureKpa < 0) pressureKpa = 0;
}

void readPzem() {
  // PZEM-004T при обрыве UART возвращает NAN — раньше показания «замораживались»
  // незаметно. Теперь: отказ фиксируется (pzemOk=false, предупреждение в журнале
  // один раз на серию отказов), в /api/status и телеметрии уходит pzem:"false",
  // а мощность/энергия в JSON обнуляются (не «зависший» мусор).
  float p = pzem.power();
  float e = pzem.energy();
  if (isnan(p) || isnan(e) || p < 0 || e < 0) {
    if (pzemOk) webLogAdd("PZEM-004T: нет ответа (обрыв UART?) — показания недействительны");
    pzemOk = false;                    // последние валидные значения не портим
    return;
  }
  pzemOk = true;
  powerW = p;
  energyKwh = e;
}

// ---------- Контроль безопасности ----------
void checkSafety() {
  static bool waterOk = true;
  // Пока клапан воды №2 держит воду перекрытой (пролив / «Аварийный стоп»), проверка
  // «Нет воды охлаждения» ОТКЛЮЧЕНА: расхода нет намеренно — иначе через 15 с после
  // перекрытия была бы ложная вторая тревога.
  waterOk = w2Latched || flowLmin >= WATER_MIN_FLOW_LMIN;
  if (emgAlarm) {                          // тревога уже активна: первая причина зафиксирована,
    waterLostSince = 0;                 // повторные вызовы не спамят журнал (иначе при затяжной
    return;                             // аварии sdLog писал бы строку на каждый проход loop)
  }
  if (!waterOk) {
    if (waterLostSince == 0) waterLostSince = millis();
    else if (millis() - waterLostSince > WATER_LOST_TIMEOUT_MS)
      emergencyStop("Нет воды охлаждения!");
  } else waterLostSince = 0;

  if (!isnan(tCube) && tCube > CUBE_TEMP_MAX) emergencyStop("Перегрев куба");
  if (pressureKpa > PRESSURE_ALARM_KPA) emergencyStop("Давление в кубе!");
  if (!isnan(tTca) && tTca > TCA_TEMP_MAX) emergencyStop("Перегрев ТСА");
  if ((!isnan(tWater1) && tWater1 > WATER_OUT_TEMP_MAX) ||
      (!isnan(tWater2) && tWater2 > WATER_OUT_TEMP_MAX))
    emergencyStop("Перегрев воды на выходе");
}

// ---------- Режимы ----------
// Состояние фаз ректификации — файловые переменные (раньше были static внутри
// rect_process и НЕ сбрасывались: после Стопа новый «Старт» продолжал с фазы
// тела с несброшенным tsargaRef — процесс пропускал разгон/стабилизацию).
bool rectStabilizing = true;
uint32_t rectStabStart = 0;
float rectTsargaRef = NAN;

void rectProcessReset() {              // новый процесс — начинаем с разгона
  rectStabilizing = true;
  rectStabStart = 0;
  rectTsargaRef = NAN;
}

void rect_process() {
  // Режим Ректификация:
  // 1) выход на режим: разгон до стабилизации Т царги;
  // 2) работа «на себя» RECT_STAB_MIN_S секунд;
  // 3) отбор голов основных — узел №1 (дозирование; автопереход к телу
  //    по целевому объёму — см. selectionDose);
  // 4) отбор тела — узел №2 (+ пастеризация узлом №1 при pastOn);
  //    контроль дрейфа Т царги: выход за RECT_BODY_TSARGA_BAND -> пауза отбора.
  if (rectStabilizing) {
    setPowerMode(true);  // разгон
    selectionStop();
    if (isnan(rectTsargaRef)) { rectTsargaRef = tTsarga; rectStabStart = millis(); }
    if (!isnan(tTsarga) && fabs(tTsarga - rectTsargaRef) < 0.05f &&
        millis() - rectStabStart > RECT_STAB_MIN_S * 1000UL) {
      rectStabilizing = false;
      setPowerMode(false);
      rectTsargaRef = tTsarga;
      webLogAdd("Стабилизация завершена");
      // Автопереход после стабилизации: обычный ход — отбор голов. Если стабилизация
      // была пост-аварийной (после «Снять аварию») — возврат в фазу, которая была
      // до аварии: был отбор голов — отбор голов, был отбор тела — отбор тела.
      if (selPhase == SEL_OFF) {
        if (emgRestore && preEmgPhase == SEL_BODY) {
          webLogAdd("Возврат в фазу до аварии: отбор тела");
          selectionStart(SEL_BODY);
        } else selectionStart(SEL_HEADS);
      }
      emgRestore = false;
    } else if (!isnan(tTsarga)) rectTsargaRef = tTsarga;
  } else {
    setPowerMode(false);  // рабочий отбор
    if (selPhase == SEL_OFF) selectionStart(SEL_HEADS);
    if (!isnan(tTsarga) && !isnan(rectTsargaRef) && selPhase == SEL_BODY) {
      float drift = tTsarga - rectTsargaRef;
      if (fabs(drift) > RECT_BODY_TSARGA_BAND) {
        valveWrite(PIN_VALVE_BODY, false); valveBodyOpen = false;  // пауза отбора тела
        rm2mPause(true);
      } else {
        rm2mPause(false);
        rectTsargaRef = 0.9f * rectTsargaRef + 0.1f * tTsarga;  // мягкое слежение уставки
      }
    }
  }
}

// ---------- Дисплей ----------
void drawLcd() {
  tft.fillScreen(ST77XX_BLACK);
  tft.setTextColor(ST77XX_WHITE);
  tft.setTextSize(1);
  tft.setCursor(0, 0);
  tft.printf("RECT P=%.0fW %.2fkWh %.1fl\n",
    pzemOk ? powerW : 0.0f, pzemOk ? energyKwh : 0.0f, waterLitres);
  tft.printf("Kub:%5.1f Ts1:%5.1f\n", tCube, tTsarga);
  tft.printf("Ts2:%5.1f TCA:%5.1f\n", tSteam, tTca);
  tft.printf("W1:%5.1f W2:%5.1f\n", tWater1, tWater2);
  tft.printf("P:%4.1fkPa %4.1fl/min\n", pressureKpa, flowLmin);
  float tW = NAN;
  if (!isnan(tWater1) && !isnan(tWater2)) tW = tWater1 > tWater2 ? tWater1 : tWater2;
  tft.printf("WaterV:%s %.1fC\n",                       // состояние клапана воды №1 (НО)
    wMode == W_AUTO ? String(wPower ? "AUTO-CL" : "AUTO-OP").c_str()
                    : (wMode == W_MAN_ON ? "MAN-CL" : "MAN-OP"), isnan(tW) ? 0.0f : tW);
  tft.printf("Water2:%s %s\n",                          // клапан воды №2 (НО): перекрытие при аварии
    w2Power ? "CLOSED" : "open", w2Latched ? "(emg)" : "");
  tft.printf("%s%s H%d B%d %.0fml/h\n",                 // фаза отбора и клапаны
    selPhase == SEL_HEADS ? "HEADS" : selPhase == SEL_BODY ? "BODY" : "SEL-",
    (selPhase == SEL_BODY && pastOn) ? "+PAST" : "",
    (int)valveHeadsOpen, (int)valveBodyOpen, selectionRate);
  tft.printf("H=%lum P=%lum B=%luml\n",                 // объёмы: осн.головы / паст / тело
    (unsigned long)selVolumeHeadMl, (unsigned long)selVolumePastMl, (unsigned long)selVolumeBodyMl);
  if (emgAlarm) tft.printf("!!! %s\n", alarmMsg.c_str());
}

// ---------- Настройки: сохранение/загрузка (NVS + SD-карта) ----------
// NVS — основное хранилище; SD-карта (/settings.cfg) — резервная копия, которая
// переживает и перезагрузку, и сброс NVS. Формат файла — «ключ=значение» построчно.
void sdSettingsBackup();

void settingsSave() {
  nvs.begin("cfg", false);
  nvs.putFloat("period", selPeriod);
  nvs.putFloat("hRate", headsRate);  nvs.putFloat("pRate", pastRate);  nvs.putFloat("bRate", bodyRate);
  nvs.putBool("past", pastOn);
  nvs.putFloat("hTgt", headsTarget); nvs.putFloat("bTgt", bodyTarget);
  nvs.putFloat("wTMax", wTMax);      nvs.putFloat("wTMin", wTMin);
  nvs.putFloat("wMax", waterValveMax); nvs.putFloat("hMax", headsValveMax); nvs.putFloat("bMax", bodyValveMax);
  nvs.putFloat("ppl", flowPulsesPerL);
  nvs.putBytes("dsOff", dsOffset, sizeof(dsOffset));
  nvs.putBytes("rtdOff", rtdOffset, sizeof(rtdOffset));
  nvs.putBytes("dsBind", dsBind, sizeof(dsBind));      // T-007: привязка «роль → серийник»
  nvs.putBytes("rtdBind", rtdBind, sizeof(rtdBind));   // T-007: привязка «роль → канал»
  nvs.putString("ssid", wifiSsid);    // домашняя сеть — через веб-морду
  nvs.putString("wpass", wifiPass);
  nvs.putString("apssid", apSsid);    // собственная сеть — через вкладку «Сеть»
  nvs.putString("appass", apPass);
  nvs.putString("mqhost", mqttHost);  // облако (MQTT) — через вкладку «Сеть»
  nvs.putUShort("mqport", mqttPort);
  nvs.putString("mquser", mqttUser);
  nvs.putString("mqpass", mqttPass);
  nvs.putString("mqdev", mqttDevId);
  nvs.putBool("ctlCloud", ctlCloud);  // источник управления «Локально»/«Облако» — из морд
  nvs.end();
  sdSettingsBackup();                   // копия всех калибровок и настроек на карту
}

void settingsLoad() {
  nvs.begin("cfg", true);
  selPeriod = nvs.getFloat("period", selPeriod);
  headsRate = nvs.getFloat("hRate", headsRate);
  pastRate  = nvs.getFloat("pRate", pastRate);
  bodyRate  = nvs.getFloat("bRate", bodyRate);
  pastOn    = nvs.getBool("past", pastOn);
  headsTarget = nvs.getFloat("hTgt", headsTarget);
  bodyTarget  = nvs.getFloat("bTgt", bodyTarget);
  wTMax = nvs.getFloat("wTMax", wTMax);
  wTMin = nvs.getFloat("wTMin", wTMin);
  if (wTMin >= wTMax) wTMin = wTMax - 0.5f;
  waterValveMax = nvs.getFloat("wMax", waterValveMax);
  headsValveMax = nvs.getFloat("hMax", headsValveMax);
  bodyValveMax  = nvs.getFloat("bMax", bodyValveMax);
  flowPulsesPerL = nvs.getFloat("ppl", flowPulsesPerL);
  if (nvs.getBytesLength("dsOff") == sizeof(dsOffset))
    nvs.getBytes("dsOff", dsOffset, sizeof(dsOffset));
  if (nvs.getBytesLength("rtdOff") == sizeof(rtdOffset))
    nvs.getBytes("rtdOff", rtdOffset, sizeof(rtdOffset));
  // T-007: привязки ролей (NVS). Роль DS18B20 считается привязанной, если адрес
  // задан; каналы PT1000 санитарим к {0,1}.
  if (nvs.getBytesLength("dsBind") == sizeof(dsBind))
    nvs.getBytes("dsBind", dsBind, sizeof(dsBind));
  if (nvs.getBytesLength("rtdBind") == sizeof(rtdBind))
    nvs.getBytes("rtdBind", rtdBind, sizeof(rtdBind));
  for (int i = 0; i < DS_COUNT; i++) dsBindHas[i] = (dsBind[i][0] != 0);
  if (rtdBind[0] > 1 || rtdBind[1] > 1) { rtdBind[0] = 0; rtdBind[1] = 1; }
  wifiSsid = nvs.getString("ssid", "");
  wifiPass = nvs.getString("wpass", "");
  apSsid = nvs.getString("apssid", apSsid);
  apPass = nvs.getString("appass", apPass);
  mqttHost = nvs.getString("mqhost", mqttHost);
  mqttPort = nvs.getUShort("mqport", mqttPort);
  mqttUser = nvs.getString("mquser", mqttUser);
  mqttPass = nvs.getString("mqpass", mqttPass);
  mqttDevId = nvs.getString("mqdev", mqttDevId);
  ctlCloud = nvs.getBool("ctlCloud", false);  // по умолчанию «Локально» (решение заказчика 2026-12-30)
  nvs.end();
}

// ---------- SD: копия настроек и калибровок (/settings.cfg) ----------
// Пароли (Wi-Fi и MQTT) пишутся НЕ в открытом виде, а обфусцированными:
// XOR с ключом из eFuse MAC устройства + hex-кодирование (ключи *X).
// Это НЕ шифрование, но карта, отданная/потерянная отдельно от автоматики,
// больше не раскрывает пароли; при переносе карты на другое устройство
// пароли не восстановятся (привязка к железу) — их нужно ввести заново.
String pwObf(const String& s) {
  uint64_t mac = ESP.getEfuseMac();
  const uint8_t* key = (const uint8_t*)&mac;
  String out; char b[3];
  for (unsigned int i = 0; i < s.length(); i++) {
    snprintf(b, sizeof(b), "%02x", (uint8_t)(s[i] ^ key[i % 6]));
    out += b;
  }
  return out;
}

String pwDeobf(const String& hex) {
  uint64_t mac = ESP.getEfuseMac();
  const uint8_t* key = (const uint8_t*)&mac;
  String out;
  for (unsigned int i = 0; i + 1 < hex.length(); i += 2) {
    uint8_t c = (uint8_t)strtol(hex.substring(i, i + 2).c_str(), nullptr, 16);
    out += (char)(c ^ key[(i / 2) % 6]);
  }
  return out;
}

void sdSettingsBackup() {
  if (!sdOk) return;
  File f = SD.open("/settings.cfg", FILE_WRITE);
  if (!f) return;
  f.printf("period=%.3f\n", selPeriod);
  f.printf("hRate=%.1f\npRate=%.1f\nbRate=%.1f\n", headsRate, pastRate, bodyRate);
  f.printf("past=%d\n", pastOn ? 1 : 0);
  f.printf("hTgt=%.1f\nbTgt=%.1f\n", headsTarget, bodyTarget);
  f.printf("wTMax=%.2f\nwTMin=%.2f\n", wTMax, wTMin);
  f.printf("wMax=%.1f\nhMax=%.1f\nbMax=%.1f\n", waterValveMax, headsValveMax, bodyValveMax);
  f.printf("ppl=%.1f\n", flowPulsesPerL);
  // dso0..dso3 — смещения DS18B20 в новом порядке (ТСА, куб, вода вых.1/2);
  // старые ключи dsOff0..5 (6 датчиков, прежний порядок) намеренно НЕ читаются
  for (int i = 0; i < DS_COUNT; i++) f.printf("dso%d=%.3f\n", i, dsOffset[i]);
  f.printf("rtdOff0=%.3f\nrtdOff1=%.3f\n", rtdOffset[0], rtdOffset[1]);
  f.printf("ssid=%s\n", wifiSsid.c_str());   // пароли — обфусцированные ключи *X ниже
  f.printf("wpassX=%s\n", pwObf(wifiPass).c_str());
  f.printf("apssid=%s\n", apSsid.c_str());
  f.printf("appassX=%s\n", pwObf(apPass).c_str());
  f.printf("mqhost=%s\nmqport=%d\nmquser=%s\n", mqttHost.c_str(), mqttPort, mqttUser.c_str());
  f.printf("mqpassX=%s\nmqdev=%s\n", pwObf(mqttPass).c_str(), mqttDevId.c_str());
  f.close();
}

void sdSettingsRestore() {              // файл на карте перекрывает NVS (если есть)
  if (!sdOk) return;
  File f = SD.open("/settings.cfg", FILE_READ);
  if (!f) return;                       // файла нет — остаёмся на NVS/умолчаниях
  int restored = 0;
  while (f.available()) {
    String line = f.readStringUntil('\n'); line.trim();
    int eq = line.indexOf('=');
    if (eq <= 0) continue;
    String k = line.substring(0, eq), v = line.substring(eq + 1);
    float val = v.toFloat();
    if      (k == "period") selPeriod = val;
    else if (k == "hRate")  headsRate = val;
    else if (k == "pRate")  pastRate = val;
    else if (k == "bRate")  bodyRate = val;
    else if (k == "past")   pastOn = (v.toInt() != 0);
    else if (k == "hTgt")   headsTarget = val;
    else if (k == "bTgt")   bodyTarget = val;
    else if (k == "wTMax")  wTMax = val;
    else if (k == "wTMin")  wTMin = val;
    else if (k == "wMax")   waterValveMax = val;
    else if (k == "hMax")   headsValveMax = val;
    else if (k == "bMax")   bodyValveMax = val;
    else if (k == "ppl")    flowPulsesPerL = val;
    else if (k == "ssid")   wifiSsid = v;
    else if (k == "wpassX") wifiPass = pwDeobf(v);      // обфусцированные пароли (*X);
    else if (k == "appassX") apPass = pwDeobf(v);       // старые открытые wpass/appass/mqpass
    else if (k == "mqpassX") mqttPass = pwDeobf(v);     // намеренно НЕ читаются
    else if (k == "apssid") apSsid = v;
    else if (k == "mqhost") mqttHost = v;
    else if (k == "mqport") mqttPort = (uint16_t)v.toInt();
    else if (k == "mquser") mqttUser = v;
    else if (k == "mqdev")  mqttDevId = v;
    else if (k.startsWith("dso") && k.length() > 3) {
      int i = k.substring(3).toInt();
      if (i >= 0 && i < DS_COUNT) { dsOffset[i] = val; }
      else continue;
    }
    else if (k == "rtdOff0") rtdOffset[0] = val;
    else if (k == "rtdOff1") rtdOffset[1] = val;
    else continue;
    restored++;
  }
  f.close();
  if (wTMin >= wTMax) wTMin = wTMax - 0.5f;
  if (restored > 0) webLogAdd("Настройки/калибровки загружены с SD-карты (" + String(restored) + ")");
}

// ---------- Веб-сервер ----------
// ---------- Источник управления: «Локально» / «Облако» (решение заказчика 2026-12-30) ----------
// Меняется командами ctl_cloud / ctl_local — из встроенной морды (POST /api/cmd),
// из облачной морды или из интернета (топик cmd/... — решение заказчика: доступ к
// брокеру = право переключать). Выбор сохраняется в NVS и попадает в /api/status
// и телеметрию полем "ctl" — морды при загрузке сверяются с кубом.
void ctlSet(bool cloud) {
  if (ctlCloud == cloud) return;        // значение не изменилось — память и журнал не трогаем
  ctlCloud = cloud;
  nvs.begin("cfg", false);              // открыть NVS на запись (тот же сегмент «cfg», что у настроек)
  nvs.putBool("ctlCloud", ctlCloud);
  nvs.end();
  webLogAdd(String("Источник управления: ") + (cloud ? "Облако" : "Локально"));
}

void handleCmd(const String& c) {
  webLogAdd("Команда: " + c);
  if (c == "razgon") { emgAlarm = false; alarmMsg = ""; digitalWrite(PIN_BUZZER, LOW);
    rectProcessReset();                 // рестарт: с разгона/стабилизации, не с тела
    preEmgPhase = SEL_OFF; emgRestore = false;  // обычный старт: доаварийную фазу не восстанавливаем
    w2Latched = false; w2Mode = W_AUTO; waterValve2Apply(false); // запуск открывает воду (№2 ОТКРЫТ), ручной режим №2 → АВТО
    setPowerMode(true); running = true; processStartMs = millis(); energyAtStart = energyKwh;
    waterLitres = 0; }
  else if (c == "pause") { rm2mPause(true); }
  else if (c == "start") { emgAlarm = false; alarmMsg = ""; digitalWrite(PIN_BUZZER, LOW); running = true;
    rectProcessReset();                 // рестарт: с разгона/стабилизации, не с тела
    preEmgPhase = SEL_OFF; emgRestore = false;  // обычный старт: доаварийную фазу не восстанавливаем
    w2Latched = false; w2Mode = W_AUTO; waterValve2Apply(false); // запуск открывает воду (№2 ОТКРЫТ), ручной режим №2 → АВТО
    rm2mPause(false); processStartMs = millis(); energyAtStart = energyKwh; waterLitres = 0;
    webLogAdd("Старт процесса"); }
  else if (c == "stop") { digitalWrite(PIN_BUZZER, LOW); emgAlarm = false; alarmMsg = "";
    leak1 = false;                        // тревога протечки снята оператором (лента должна быть сухой)
    preEmgPhase = selPhase;               // фаза до «Аварийного стопа» — для «Снять аварию»
    emgRestore = false;
    processFinish();                      // итог (время, кВт·ч, литры) в журнал
    w2Latched = true;                     // «Аварий стоп» перекрывает воду клапаном №2 —
    waterValve2Apply(true);               // перекрытие держится до «Снять аварию»
    webLogAdd("Аварий стоп: вода перекрыта клапаном №2 (до «Снять аварию»)"); }
  else if (c == "estop") emergencyStop("Аварийный стоп", false, true);   // доступен и из облака; клапан воды №2 перекрывает воду
  else if (c == "ctl_cloud") ctlSet(true);   // источник управления: «Облако» (слежение за связью включено)
  else if (c == "ctl_local") ctlSet(false);  // источник управления: «Локально» (по умолчанию)
  else if (c == "emg_clear") {          // «Снять аварию»: снять ВСЕ ограничения, наложенные аварией, и вернуть
                                        // всё в режим СТАРТ: разгон → стабилизация → возврат в фазу,
                                        // которая была до аварии (был отбор голов — отбор голов,
                                        // был отбор тела — отбор тела)
    emgAlarm = false; alarmMsg = ""; digitalWrite(PIN_BUZZER, LOW);
    leak1 = false;                      // если лента ещё мокрая — авария вернётся через 0,5 с (антидребезг)
    waterLostSince = 0;
    w2Latched = false;                  // клапан воды №2: питание снято — ОТКРЫТ (вода снова идёт)
    w2Mode = W_AUTO;                    // T-017: ручной режим Воды №2 → АВТО (вода под аварийной логикой)
    waterValve2Apply(false);
    wMode = W_AUTO;                     // клапан воды №1 — обратно под термостат (АВТО)
    rectProcessReset();                 // процесс с разгона/стабилизации, не с отбора
    emgRestore = true;                  // после стабилизации — возврат в доаварийную фазу
    setPowerMode(true); running = true;
    // Таймер итога (processStartMs/energyAtStart/waterLitres) НЕ сбрасывается —
    // итог продолжает считаться с исходного старта процесса.
    webLogAdd("Снять аварию: разгон → стабилизация, затем " +
              String(preEmgPhase == SEL_BODY ? "возврат в отбор тела" : "отбор голов")); }
  // --- отбор ---
  else if (c == "sel_heads")  selectionStart(SEL_HEADS);   // узел №1 — головы основные
  else if (c == "sel_body")   selectionStart(SEL_BODY);    // узел №2 — тело
  else if (c == "sel_stop")   selectionStop();
  else if (c == "sel_reset")  { selVolumeHeadMl = 0; selVolumePastMl = 0; selVolumeBodyMl = 0;
                                webLogAdd("Объёмы сброшены"); }
  // --- пастеризация ---
  else if (c == "past_on")  { pastOn = true;  settingsSave(); webLogAdd("Отбор голов в пастеризации: ВКЛ"); }
  else if (c == "past_off") { pastOn = false; settingsSave(); webLogAdd("Отбор голов в пастеризации: ВЫКЛ"); }
  // --- клапан воды: АВТО / ВКЛ (питание, закрыт) / ВЫКЛ (без питания, открыт) ---
  else if (c == "water_auto") { wMode = W_AUTO; webLogAdd("Клапан воды: АВТО (термостат)"); }
  else if (c == "water_on")  { wMode = W_MAN_ON;  webLogAdd("Клапан воды: ВКЛ (питание, закрыт)"); }
  else if (c == "water_off") { wMode = W_MAN_OFF; webLogAdd("Клапан воды: ВЫКЛ (без питания, открыт)"); }
  // T-017 (Сессия 61): ручные режимы клапанов отбора и Воды №2 — только локально
  // (MQTT-whitelist облака не расширяется, решение Сессии 53).
  else if (c == "sel1_auto") { selMan1 = W_AUTO;    webLogAdd("Узел №1: АВТО (дозирование)"); }
  else if (c == "sel1_off")  { selMan1 = W_MAN_OFF; webLogAdd("Узел №1: ВЫКЛ вручную (закрыт)"); }
  else if (c == "sel1_on")   { selMan1 = W_MAN_ON;  webLogAdd("Узел №1: ВКЛ вручную (открыт)"); }
  else if (c == "sel2_auto") { selMan2 = W_AUTO;    webLogAdd("Узел №2: АВТО (дозирование)"); }
  else if (c == "sel2_off")  { selMan2 = W_MAN_OFF; webLogAdd("Узел №2: ВЫКЛ вручную (закрыт)"); }
  else if (c == "sel2_on")   { selMan2 = W_MAN_ON;  webLogAdd("Узел №2: ВКЛ вручную (открыт)"); }
  // Вода №2 (НО): ВКЛ = питание → ЗАКРЫТ; ВЫКЛ = без питания → ОТКРЫТ; АВТО —
  // только аварийная логика. Пролив/«Аварийный стоп» перекрывают воду при любом
  // ручном режиме (приоритет аварии — см. waterValve2Manual() в loop()).
  else if (c == "w2_auto")   { w2Mode = W_AUTO;    webLogAdd("Вода №2: АВТО (аварийная логика)"); }
  else if (c == "w2_on")     { w2Mode = W_MAN_ON;  webLogAdd("Вода №2: ВКЛ (питание — ЗАКРЫТ)"); }
  else if (c == "w2_off")    { w2Mode = W_MAN_OFF; webLogAdd("Вода №2: ВЫКЛ (без питания — ОТКРЫТ)"); }
  // --- SD-карта: копия настроек ---
  else if (c == "cfg_backup")  { if (sdOk) { sdSettingsBackup(); webLogAdd("Настройки сохранены на SD-карту"); }
                                 else webLogAdd("SD-карта не найдена!"); }
  else if (c == "cfg_restore") { if (sdOk) { sdSettingsRestore(); }
                                 else webLogAdd("SD-карта не найдена!"); }
}

// ---------- Обновление веб-морды из репозитория (GitHub → SD) ----------
// Скачивает index.html из avtomatika-ui и пишет на SD /www/index.html.
// Предыдущая версия сохраняется как /www/index.html.bak. Выполняется в loop()
// по флагу uiUpdReq, чтобы не блокировать веб-сервер. Требуется домашняя сеть.
void uiUpdateFromGithub() {
  webLogAdd("Обновление морды с GitHub...");
  WiFiClientSecure sec;
  // Проверка цепочки TLS по корневым CA (ISRG Root X1/X2, Let's Encrypt — см. certs.h).
  // setInsecure() убран: GitHub CDN отдавал контент без проверки сервера (MITM-риск).
  sec.setCACert(TLS_CA_PEM);
  HTTPClient http;
  if (!http.begin(sec, UI_GITHUB_URL)) { webLogAdd("HTTP begin failed"); return; }
  http.setTimeout(15000);
  int code = http.GET();
  if (code != 200 || http.getSize() <= 0) {
    webLogAdd("GitHub HTTP " + String(code) + " — обновление не выполнено");
    http.end(); return;
  }
  WiFiClient* st = http.getStreamPtr();
  // бэкап текущей версии
  if (SD.exists("/www/index.html")) SD.rename("/www/index.html", "/www/index.html.bak");
  File f = SD.open("/www/index.html", FILE_WRITE);
  if (!f) { webLogAdd("Не открыть /www/index.html на SD"); http.end(); return; }
  uint8_t buf[1024]; size_t total = 0;
  int n;
  while ((n = st->readBytes(buf, sizeof(buf))) > 0) { f.write(buf, n); total += n; }
  f.close(); http.end();
  if (total > 1024) {                    // sanity: настоящая страница — десятки КБ
    webLogAdd("Морда обновлена с GitHub: " + String(total) + " байт (бекап: index.html.bak)");
    sdLog("UI обновлён с GitHub, " + String(total) + " байт");
  } else {
    webLogAdd("Файл подозрительно мал (" + String(total) + " Б) — откат");
    SD.remove("/www/index.html");
    if (SD.exists("/www/index.html.bak")) SD.rename("/www/index.html.bak", "/www/index.html");
  }
}

// ---------- Облако (MQTT): телеметрия и ограниченные команды из интернета ----------
// Устройство подключается к брокеру ТОЛЬКО из домашней сети (STA). Из облака
// принимаются только: «estop» (аварийный стоп) и управление клапаном воды —
// процесс идёт по настройкам, заданным на устройстве в домашней сети.
WiFiClientSecure mqttSecure;
PubSubClient mqtt(mqttSecure);

// База тем по правилам Clusterfly: <логин>/avtomatika/<id> (префикс логина обязателен)
String mqttTopicBase() {
  return mqttUser + "/" + MQTT_TOPIC_BASE + "/" + mqttDevId;
}

void mqttCallback(char* topic, byte* payload, unsigned int len) {
  String t = String(topic), p;
  for (unsigned int i = 0; i < len; i++) p += (char)payload[i];
  String base = mqttTopicBase() + "/cmd/";
  if (!t.startsWith(base)) return;
  String cmd = t.substring(base.length());
  webLogAdd("Команда из облака: " + cmd);
  if (cmd == "estop")        emergencyStop("Аварийный стоп (из интернета)", false, true);  // клапан воды №2 перекрывает воду
  else if (cmd == "water_on")  { wMode = W_MAN_ON;  webLogAdd("Вода: ВКЛ (облако)"); }
  else if (cmd == "water_off") { wMode = W_MAN_OFF; webLogAdd("Вода: ВЫКЛ (облако)"); }
  else if (cmd == "water_auto"){ wMode = W_AUTO;    webLogAdd("Вода: АВТО (облако)"); }
  else if (cmd == "ctl_cloud") ctlSet(true);   // источник: «Облако» — менять из интернета может любой
                                               // с доступом к брокеру (решение заказчика 2026-12-30)
  else if (cmd == "ctl_local") ctlSet(false);  // источник: «Локально» — fail-safe связи выключается
  else webLogAdd("Из облака команда не принята (запрещено): " + cmd);
}

void mqttConnect() {                    // вызывается из loop при неудаче (не чаще 5 с)
  if (!staConnected || !mqttHost.length()) return;
  // TLS с проверкой корневых CA (certs.h) вместо setInsecure() — защита от MITM:
  // брокер Clusterfly использует цепочку Let's Encrypt (ISRG Root X2/X1).
  mqttSecure.setCACert(TLS_CA_PEM);
  mqtt.setServer(mqttHost.c_str(), mqttPort);
  mqtt.setCallback(mqttCallback);
  // Уникальный ClientID на устройство (правило Clusterfly): user_XXXX_avtomatika_<id>-<mac>
  String cid = mqttUser + "_avtomatika_" + mqttDevId + "-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  mqttOk = mqtt.connect(cid.c_str(), mqttUser.c_str(), mqttPass.c_str());
  if (mqttOk) {
    mqtt.subscribe((mqttTopicBase() + "/cmd/+").c_str());
    webLogAdd("Облако (MQTT): подключено к " + mqttHost + ", id=" + mqttDevId);
  } else webLogAdd("Облако (MQTT): не подключился (" + String(mqtt.state()) + ")");
}

void mqttTelemetry() {                  // компактный статус в облако раз в 2 с
  if (!mqttOk || !mqtt.connected()) return;
  String s = "{\"cube\":" + String(tCube, 1) + ",\"tsarga\":" + String(tTsarga, 2) +
    ",\"steam\":" + String(tSteam, 2) + ",\"tca\":" + String(tTca, 1) +
    ",\"water1\":" + String(tWater1, 1) + ",\"water2\":" + String(tWater2, 1) +
    ",\"press\":" + String(pressureKpa, 1) + ",\"flow\":" + String(flowLmin, 2) +
    ",\"power\":" + String(pzemOk ? powerW : 0.0f, 0) +
    ",\"energy\":" + String(pzemOk ? energyKwh : 0.0f, 2) +
    ",\"pzem\":" + String(pzemOk ? "true" : "false") +
    ",\"running\":" + String(running ? "true" : "false") +
    ",\"alarm\":" + String(emgAlarm ? "true" : "false") +
    ",\"alarmMsg\":\"" + alarmMsg + "\"" +
    ",\"leak1\":" + String(leak1 ? "true" : "false") +
    ",\"wMode\":\"" + String(wMode == W_AUTO ? "auto" : wMode == W_MAN_ON ? "on" : "off") + "\"" +
    ",\"m1\":\"" + String(selMan1 == W_AUTO ? "auto" : selMan1 == W_MAN_ON ? "on" : "off") + "\"" +
    ",\"m2\":\"" + String(selMan2 == W_AUTO ? "auto" : selMan2 == W_MAN_ON ? "on" : "off") + "\"" +
    ",\"w2Mode\":\"" + String(w2Mode == W_AUTO ? "auto" : w2Mode == W_MAN_ON ? "on" : "off") + "\"" +
    ",\"w2Power\":" + String(w2Power ? "true" : "false") +
    ",\"ctl\":\"" + String(ctlCloud ? "cloud" : "local") + "\"" +
    ",\"dsSt\":[" + String(dsRoleSt[0]) + "," + String(dsRoleSt[1]) + "," +
    String(dsRoleSt[2]) + "," + String(dsRoleSt[3]) + "]" +
    ",\"rtdSt\":[" + String(rtdSt[0]) + "," + String(rtdSt[1]) + "]" +
    ",\"time\":\"" + rtcNowStr() + "\"}";
  mqtt.publish((mqttTopicBase() + "/telemetry").c_str(), s.c_str());
}

void webSetup() {
  // ---------- Запрос обновления морды с GitHub (POST /api/ui_update) ----------
  // Само скачивание выполняется в loop() по флагу — веб-сервер не блокируется.
  server.on("/api/ui_update", HTTP_POST, [](AsyncWebServerRequest* r) {
    // П-3 (Сессия 57): скачивание морды и запись на SD замораживают loop на
    // секунды — при запущенном процессе запрещено. Кнопка в морде при running
    // неактивна; проверка на сервере — защита от прямого вызова API.
    if (running) { r->send(409, "text/plain", "остановите процесс"); return; }
    if (sdOk && staConnected) { uiUpdReq = true; r->send(200, "text/plain", "started"); }
    else r->send(400, "text/plain", sdOk ? "нужна домашняя сеть" : "SD-карта не найдена");
  });

  // Настройки облака (MQTT): POST /api/mqtt (host, port, user, pass, dev) + перезагрузка
  server.on("/api/mqtt", HTTP_POST, [](AsyncWebServerRequest* r) {
    mqttHost = r->hasParam("host", true) ? r->getParam("host", true)->value() : "";
    if (r->hasParam("port", true)) mqttPort = r->getParam("port", true)->value().toInt();
    if (!mqttPort) mqttPort = MQTT_DEFAULT_PORT;
    mqttUser = r->hasParam("user", true) ? r->getParam("user", true)->value() : "";
    // пароль брокера: пустое поле = оставить прежний (не затирать при смене host)
    if (r->hasParam("pass", true) && r->getParam("pass", true)->value().length())
      mqttPass = r->getParam("pass", true)->value();
    if (r->hasParam("dev", true) && r->getParam("dev", true)->value().length())
      mqttDevId = r->getParam("dev", true)->value();
    settingsSave();                    // NVS + копия на SD (/settings.cfg)
    webLogAdd("Настройки облака (MQTT) сохранены, перезагрузка...");
    r->send(200, "text/plain", "ok");
    delay(500);
    ESP.restart();
  });
  // ---------- Точка доступа: поднимается ВСЕГДА ----------
  // Автоматика сама раздаёт сеть «Avtomatika-RC»: подключаешься к ней
  // с телефона/ноутбука и открываешь http://192.168.4.1
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apSsid.c_str(), apPass.c_str());
  Serial.print("AP \""); Serial.print(apSsid); Serial.print("\" поднят, IP: ");
  Serial.println(WiFi.softAPIP());
  webLogAdd(String("Сеть AP: ") + apSsid + ", http://" + WiFi.softAPIP().toString());

  // ---------- Домашняя сеть (STA): подключение для удалённого управления ----------
  // Учётные данные задаются во вкладке «Сеть» веб-морды, хранятся в NVS и на SD.
  staConnected = false;
  if (wifiSsid.length()) {
    Serial.print("STA: подключение к \""); Serial.print(wifiSsid); Serial.print("\" ");
    WiFi.begin(wifiSsid.c_str(), wifiPass.c_str());
    for (int i = 0; i < WIFI_STA_TIMEOUT_S * 2 && WiFi.status() != WL_CONNECTED; i++) {
      delay(500); Serial.print('.');
    }
    Serial.println();
    staConnected = (WiFi.status() == WL_CONNECTED);
    if (staConnected) {
      Serial.print("Веб-интерфейс в домашней сети: http://"); Serial.println(WiFi.localIP());
      webLogAdd("Домашняя сеть \"" + wifiSsid + "\": http://" + WiFi.localIP().toString());
    } else {
      WiFi.disconnect();               // не мешаем AP
      webLogAdd("Домашняя сеть \"" + wifiSsid + "\": не подключилась (работает AP)");
    }
  } else {
    webLogAdd("Домашняя сеть не задана — доступ через AP \"" + apSsid + "\"");
  }

  // ---------- mDNS: http://avtomatika.local в домашней сети ----------
  if (staConnected && MDNS.begin(MDNS_NAME)) MDNS.addService("http", "tcp", WEB_PORT);

  // Главная страница: если на карте есть /www/index.html — отдаём её
  // (веб-морда хранится на SD и обновляется простым копированием файла);
  // иначе — встроенную прошивку WEB_PAGE (fallback).
  server.on("/", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (sdOk && SD.exists("/www/index.html")) r->send(SD, "/www/index.html", "text/html");
    else r->send_P(200, "text/html", WEB_PAGE);
  });

  // Сеть из веб-морды (вкладка «Сеть»): POST /api/wifi + перезагрузка.
  // ssid/pass — домашняя сеть; apssid/appass — собственная сеть автоматики (пароль от 8 символов).
  server.on("/api/wifi", HTTP_POST, [](AsyncWebServerRequest* r) {
    bool upd = false;
    if (r->hasParam("ssid", true)) {                       // домашняя сеть (ssid обязателен)
      if (!r->getParam("ssid", true)->value().length()) { r->send(400, "text/plain", "ssid required"); return; }
      wifiSsid = r->getParam("ssid", true)->value();
      // пароль: пустое поле = оставить прежний (морда пароли из /api/status не получает)
      if (r->hasParam("pass", true) && r->getParam("pass", true)->value().length())
        wifiPass = r->getParam("pass", true)->value();
      upd = true;
    }
    if (r->hasParam("apssid", true)) {                     // собственная сеть (пароль от 8 символов)
      String s = r->getParam("apssid", true)->value();
      String p = r->hasParam("appass", true) ? r->getParam("appass", true)->value() : "";
      if (!s.length() || (p.length() && p.length() < 8)) { r->send(400, "text/plain", "AP: ssid и пароль от 8 символов"); return; }
      apSsid = s;
      if (p.length()) apPass = p;        // пустое поле = оставить прежний пароль AP
      upd = true;
    }
    if (upd) {
      settingsSave();                  // NVS + копия на SD (/settings.cfg)
      webLogAdd("Сеть сохранена: AP \"" + apSsid + "\"" +
                (wifiSsid.length() ? ", дом. сеть \"" + wifiSsid + "\"" : "") + ", перезагрузка...");
      r->send(200, "text/plain", "ok");
      delay(500);
      ESP.restart();                   // Wi-Fi применяется при перезапуске
    } else r->send(400, "text/plain", "nothing to save");
  });
  server.on("/api/status", HTTP_GET, [](AsyncWebServerRequest* r) {
    String s = "{\"cube\":" + String(tCube, 1) + ",\"tsarga\":" + String(tTsarga, 2) +
      ",\"steam\":" + String(tSteam, 2) +
      ",\"tca\":" + String(tTca, 1) +
      ",\"water1\":" + String(tWater1, 1) + ",\"water2\":" + String(tWater2, 1) +
      ",\"flow\":" + String(flowLmin, 2) + ",\"press\":" + String(pressureKpa, 1) +
      ",\"power\":" + String(pzemOk ? powerW : 0.0f, 0) +
      ",\"energy\":" + String(pzemOk ? energyKwh : 0.0f, 2) +
      ",\"pzem\":" + String(pzemOk ? "true" : "false") +
      ",\"volW\":" + String(waterLitres, 1) +
      ",\"sel\":" + String(selectionRate, 0) +
      ",\"time\":\"" + rtcNowStr() + "\"" +
      // Wi-Fi: режим и адрес веб-морды
      ",\"wifi\":\"" + String(staConnected ? "ap+sta" : "ap") + "\"" +
      ",\"ip\":\"" + String(staConnected ? WiFi.localIP().toString()
                                         : WiFi.softAPIP().toString()) + "\"" +
      ",\"ap\":\"" + apSsid + "\"" +
      // облако (MQTT): подключён ли брокер и его настройки для вкладки «Сеть».
      // ВАЖНО: пароли (mqPass/apPass/staPass) НАМЕРЕННО не отдаются — /api/status
      // читает ЛЮБОЙ, подключившийся к сети автоматики. Пустое поле пароля в
      // веб-морде теперь означает «оставить прежний» (обрабатывается в /api/wifi и /api/mqtt).
      ",\"mqtt\":" + String(mqttOk && mqtt.connected() ? "true" : "false") +
      ",\"mqHost\":\"" + mqttHost + "\",\"mqPort\":" + String(mqttPort) +
      ",\"mqUser\":\"" + mqttUser + "\"" +
      ",\"mqDev\":\"" + mqttDevId + "\"" +
      // источник управления «Локально»/«Облако» (решение заказчика 2026-12-30):
      // морды сверяют свой селектор с этим полем — куб источник только он знает
      ",\"ctl\":\"" + String(ctlCloud ? "cloud" : "local") + "\"" +
      ",\"apIp\":\"" + WiFi.softAPIP().toString() + "\"" +
      ",\"apSsid\":\"" + apSsid + "\"" +
      ",\"staSsid\":\"" + wifiSsid + "\"" +
      ",\"rssi\":" + String(staConnected ? WiFi.RSSI() : 0) +
      ",\"sd\":" + String(sdOk ? "true" : "false") +
      ",\"ui\":\"" + String(sdOk && SD.exists("/www/index.html") ? "sd" : "flash") + "\"" +
      ",\"razgon\":" + String(razgonOn ? "true" : "false") +
      ",\"pause\":" + String(pauseOn ? "true" : "false") +
      ",\"running\":" + String(running ? "true" : "false") +
      ",\"alarm\":" + String(emgAlarm ? "true" : "false") +
      ",\"selPhase\":\"" + String(selPhase == SEL_HEADS ? "HEADS" : selPhase == SEL_BODY ? "BODY" : "OFF") + "\"" +
      ",\"vHeads\":" + String(valveHeadsOpen ? "true" : "false") +
      ",\"vBody\":" + String(valveBodyOpen ? "true" : "false") +
      // дозирование (веб-морда: «Настройки дозирования»)
      ",\"period\":" + String(selPeriod, 0) +
      ",\"hRate\":" + String(headsRate, 0) + ",\"pRate\":" + String(pastRate, 0) +
      ",\"bRate\":" + String(bodyRate, 0) +
      ",\"past\":" + String(pastOn ? "true" : "false") +
      ",\"hTarget\":" + String(headsTarget, 0) + ",\"bTarget\":" + String(bodyTarget, 0) +
      ",\"volHead\":" + String((unsigned long)selVolumeHeadMl) +
      ",\"volPast\":" + String((unsigned long)selVolumePastMl) +
      ",\"volBody\":" + String((unsigned long)selVolumeBodyMl) +
      // клапан воды (НО) и термостат
      ",\"wMode\":\"" + String(wMode == W_AUTO ? "auto" : wMode == W_MAN_ON ? "on" : "off") + "\"" +
      ",\"m1\":\"" + String(selMan1 == W_AUTO ? "auto" : selMan1 == W_MAN_ON ? "on" : "off") + "\"" +
      ",\"m2\":\"" + String(selMan2 == W_AUTO ? "auto" : selMan2 == W_MAN_ON ? "on" : "off") + "\"" +
      ",\"w2Mode\":\"" + String(w2Mode == W_AUTO ? "auto" : w2Mode == W_MAN_ON ? "on" : "off") + "\"" +
      ",\"wPower\":" + String(wPower ? "true" : "false") +
      ",\"w2Power\":" + String(w2Power ? "true" : "false") +
      ",\"wTMax\":" + String(wTMax, 1) + ",\"wTMin\":" + String(wTMin, 1) +
      // калибровки (веб-морда: «Счетчик расхода воды», «Счетчик отбора»)
      ",\"ppl\":" + String(flowPulsesPerL, 0) +
      ",\"wMax\":" + String(waterValveMax, 0) +
      ",\"hMax\":" + String(headsValveMax, 0) + ",\"bMax\":" + String(bodyValveMax, 0) +
      ",\"alarmMsg\":\"" + alarmMsg + "\",\"leak1\":" + String(leak1 ? "true" : "false") + ",\"dsOff\":[" +
      String(dsOffset[0],1)+","+String(dsOffset[1],1)+","+
      String(dsOffset[2],1)+","+String(dsOffset[3],1)+"]" +
      ",\"rtd\":" + String(rtdOk ? "true" : "false") +
      ",\"rtdFault\":" + String(rtdFault) +
      ",\"rtdOff\":[" + String(rtdOffset[0],1) + "," + String(rtdOffset[1],1) + "]" +
      // T-007: статусы ролей датчиков (0 не привязана / 1 ок / 2 потерян) — для бейджей морд
      ",\"dsSt\":[" + String(dsRoleSt[0]) + "," + String(dsRoleSt[1]) + "," +
      String(dsRoleSt[2]) + "," + String(dsRoleSt[3]) + "]" +
      ",\"rtdBind\":[" + String(rtdBind[0]) + "," + String(rtdBind[1]) + "]" +
      ",\"rtdSt\":[" + String(rtdSt[0]) + "," + String(rtdSt[1]) + "]" +
      ",\"log\":[";
    for (int i = 0; i < 40; i++) {
      const String& line = webLog[(webLogIdx + i) % 40];
      if (line.length()) s += "\"" + line + "\"" + (i < 39 ? "," : "");
    }
    s += "]}";
    r->send(200, "application/json", s);
  });
  server.on("/api/cmd", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (r->hasParam("c")) handleCmd(r->getParam("c")->value());
    r->send(200, "text/plain", "ok");
  });
  // Настройки (веб-морда: кнопки «Сохранить»). Любой параметр — отдельно:
  // /api/set?period=10&heads=250&hpRate=50&body=2500&hTarget=60&bTarget=5000
  //           &past=1&wTMax=26&wTMin=24&ppl=450&wMax=6000&hMax=6000&bMax=6000
  server.on("/api/set", HTTP_POST, [](AsyncWebServerRequest* r) {
    auto getF = [&](const char* k, float& v, float lo, float hi) {
      if (r->hasParam(k)) {
        float x = r->getParam(k)->value().toFloat();
        if (x >= lo && x <= hi) { v = x; webLogAdd(String(k) + " = " + String(x, 1)); }
      }
    };
    getF("period",  selPeriod,   2, 60);
    getF("heads",   headsRate,   0, SEL_RATE_MAX);
    getF("hpRate",  pastRate,    0, SEL_RATE_MAX);
    getF("body",    bodyRate,    0, SEL_RATE_MAX);
    getF("hTarget", headsTarget, 0, 100000);
    getF("bTarget", bodyTarget,  0, 1000000);
    getF("wTMax",   wTMax,       0, 100);
    getF("wTMin",   wTMin,       0, 100);
    if (wTMin >= wTMax) wTMin = wTMax - 0.5f;
    getF("ppl",  flowPulsesPerL, 1, 10000);
    getF("wMax", waterValveMax,  100, SEL_RATE_MAX);
    getF("hMax", headsValveMax,  100, SEL_RATE_MAX);
    getF("bMax", bodyValveMax,   100, SEL_RATE_MAX);
    if (r->hasParam("past")) pastOn = r->getParam("past")->value() == "1";
    // П-5 (решение заказчика, Сессия 58): если введённая скорость выше калибровки
    // клапана («Поток клапана 100%») — предупреждение в журнал куба. Значение НЕ
    // блокируем: оператор предупреждён и проверяет всё перед запуском. Проверяем
    // только параметры, пришедшие в ЭТОМ запросе, чтобы не спамить журнал.
    auto rateWarn = [&](const char* p, const char* what, float vmax) {
      if (r->hasParam(p) && vmax > 0) {
        float x = r->getParam(p)->value().toFloat();
        if (x > vmax) webLogAdd(String(what) + " (" + String(x, 0) + " мл/ч) выше пропускной способности клапана (" +
                                String(vmax, 0) + " мл/ч) — проверь всё перед запуском");
      }
    };
    rateWarn("heads", "Скорость голов", headsValveMax);           // узел №1 (головы/пастеризация)
    rateWarn("hpRate", "Скорость голов в пастеризации", headsValveMax);
    rateWarn("body",  "Скорость тела", bodyValveMax);             // узел №2
    settingsSave();
    r->send(200, "text/plain", "ok");
  });
  // Смещения DS18B20: /api/set_ds?o0=..&o3=.. (веб-морда: «Смещения DS18B20, °C»;
  // порядок: o0 — ТСА, o1 — куб, o2 — вода вых.1, o3 — вода вых.2)
  server.on("/api/set_ds", HTTP_POST, [](AsyncWebServerRequest* r) {
    for (int i = 0; i < DS_COUNT; i++) {
      String k = "o" + String(i);
      if (r->hasParam(k)) {
        float x = r->getParam(k)->value().toFloat();
        if (x >= -10 && x <= 10) dsOffset[i] = x;   // −10…+10 (решение заказчика Сессии 53)
      }
    }
    settingsSave();
    r->send(200, "text/plain", "ok");
  });
  // Смещения PT1000: /api/set_rtd?o0=..&o1=.. (веб-морда: «Смещения PT1000, °C»)
  server.on("/api/set_rtd", HTTP_POST, [](AsyncWebServerRequest* r) {
    for (int i = 0; i < 2; i++) {
      String k = "o" + String(i);
      if (r->hasParam(k)) {
        float x = r->getParam(k)->value().toFloat();
        if (x >= -10 && x <= 10) rtdOffset[i] = x;  // −10…+10 (решение заказчика Сессии 53)
      }
    }
    settingsSave();
    r->send(200, "text/plain", "ok");
  });
  // ================== T-007: привязка датчиков к ролям ==================
  // /api/ds (GET) — таблица для морды «Калибровка» → «Привязка датчиков»:
  // найденные на шине серийники + живые показания, привязки/статусы ролей,
  // каналы PT1000. Только локальный HTTP (из облака привязка не принимается —
  // MQTT-whitelist не расширялся, решение заказчика Сессии 53).
  server.on("/api/ds", HTTP_GET, [](AsyncWebServerRequest* r) {
    String s = "{\"cnt\":" + String(dsScanCnt) + ",\"found\":[";
    for (uint8_t i = 0; i < dsScanCnt; i++) {
      if (i) s += ",";
      s += "{\"a\":\"" + dsAddrHex(dsScanAddr[i]) + "\",\"t\":" + String(dsScanTemp[i], 1) + "}";
    }
    s += "],\"bind\":[";
    for (uint8_t i = 0; i < DS_COUNT; i++) {
      if (i) s += ",";
      s += "{\"a\":\"" + String(dsBindHas[i] ? dsAddrHex(dsBind[i]) : "") +
           "\",\"st\":" + String(dsRoleSt[i]) + "}";
    }
    s += "],\"rtd\":[{\"gpio\":" + String(PIN_RTD_TS1_CS) + ",\"t\":" + String(rtdRaw[0], 1) +
         "},{\"gpio\":" + String(PIN_RTD_TS2_CS) + ",\"t\":" + String(rtdRaw[1], 1) + "}]" +
         ",\"rtdBind\":[" + String(rtdBind[0]) + "," + String(rtdBind[1]) + "]" +
         ",\"running\":" + String(running ? "true" : "false") + "}";
    r->send(200, "application/json", s);
  });
  // /api/ds_bind?role=0..3&addr=28FF…&set=1|0 — привязка/отвязка роли DS18B20.
  // Только при остановленном процессе (решение заказчика); адрес должен быть
  // найден на шине; «один адрес — одна роль» — при занятости адрес снимается
  // с другой роли; привязка записывается в NVS и в журнал куба.
  server.on("/api/ds_bind", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (running) { r->send(409, "text/plain", "остановите процесс"); return; }
    if (!r->hasParam("role")) { r->send(400, "text/plain", "нет role"); return; }
    int role = r->getParam("role")->value().toInt();
    if (role < 0 || role >= DS_COUNT) { r->send(400, "text/plain", "role 0..3"); return; }
    bool set = !r->hasParam("set") || r->getParam("set")->value() != "0";
    if (!set) {                                  // отвязка роли
      memset(dsBind[role], 0, 8);
      for (int i = 0; i < DS_COUNT; i++) dsBindHas[i] = (dsBind[i][0] != 0);
      settingsSave();
      webLogAdd(String("Привязка снята: ") + DS_ROLE_NAME[role]);
      r->send(200, "text/plain", "ok");
      return;
    }
    if (!r->hasParam("addr")) { r->send(400, "text/plain", "нет addr"); return; }
    String hex = r->getParam("addr")->value();
    hex.toUpperCase(); hex.trim();
    if (hex.length() != 16) { r->send(400, "text/plain", "адрес: 16 hex-символов"); return; }
    uint8_t a[8];
    for (int i = 0; i < 8; i++)
      a[i] = (uint8_t)strtol(hex.substring(i * 2, i * 2 + 2).c_str(), nullptr, 16);
    int k = dsScanFindAddr(a);
    if (k < 0) { r->send(400, "text/plain", "адрес не найден на шине"); return; }
    for (int i = 0; i < DS_COUNT; i++)           // один адрес — одна роль
      if (i != role && dsBindHas[i] && memcmp(dsBind[i], a, 8) == 0) memset(dsBind[i], 0, 8);
    memcpy(dsBind[role], a, 8);
    for (int i = 0; i < DS_COUNT; i++) dsBindHas[i] = (dsBind[i][0] != 0);
    dsFailCnt[role] = 0;
    settingsSave();
    webLogAdd(String("Привязка: ") + DS_ROLE_NAME[role] + " ← " + hex +
              " (" + String(dsScanTemp[k], 1) + " °C)");
    r->send(200, "text/plain", "ok");
  });
  // /api/rtd_bind?role=0|1&ch=0|1 — назначение канала MAX31865 роли
  // (0 = GPIO12 «№1», 1 = GPIO13 «№2»). Роль 0 = «Царга 1 (верх)», 1 = «Царга 2 (низ)».
  // При занятости канала другой ролью — перестановка (ролей и каналов ровно по 2).
  server.on("/api/rtd_bind", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (running) { r->send(409, "text/plain", "остановите процесс"); return; }
    if (!r->hasParam("role") || !r->hasParam("ch")) { r->send(400, "text/plain", "нужны role и ch"); return; }
    int role = r->getParam("role")->value().toInt();
    int ch   = r->getParam("ch")->value().toInt();
    if (role < 0 || role > 1 || ch < 0 || ch > 1) { r->send(400, "text/plain", "role 0..1, ch 0..1"); return; }
    int other = 1 - role;
    if (rtdBind[other] == (uint8_t)ch) rtdBind[other] = rtdBind[role];
    rtdBind[role] = (uint8_t)ch;
    settingsSave();
    webLogAdd(String("Привязка PT1000: ") + RTD_ROLE_NAME[role] + " → канал GPIO" +
              String(ch == 0 ? PIN_RTD_TS1_CS : PIN_RTD_TS2_CS));
    r->send(200, "text/plain", "ok");
  });
  server.begin();
}

void setup() {
  Serial.begin(115200);
  nvs.begin("cfg", true); nvs.end();    // инициализация NVS до чтения настроек
  settingsLoad();
  pinMode(PIN_RM2M_RAZGON, OUTPUT); digitalWrite(PIN_RM2M_RAZGON, LOW);
  pinMode(PIN_RM2M_PAUSE, OUTPUT);  digitalWrite(PIN_RM2M_PAUSE, LOW);
  pinMode(PIN_VALVE_HEADS, OUTPUT); pinMode(PIN_VALVE_BODY, OUTPUT);
  valvesAllClosed();                    // НЗ-клапаны отбора: закрыты при старте
  pinMode(PIN_WATER_VALVE, OUTPUT);
  waterValveApply(false);               // НО-клапан воды №1: без питания = ОТКРЫТ (вода идёт)
  pinMode(PIN_WATER_VALVE_2, OUTPUT);
  waterValve2Apply(false);              // НО-клапан воды №2: без питания = ОТКРЫТ (вода идёт);
                                        // перекрытие — только аварийной логикой, до «Снять аварию»
  pinMode(PIN_BUZZER, OUTPUT);      digitalWrite(PIN_BUZZER, LOW);
  pinMode(PIN_LEAK_1, INPUT);          // лента KonNaD: ВНЕШНЯЯ подтяжка 100 кОм к 3,3 В (без внутренней)

  Wire.begin(I2C_SDA, I2C_SCL);         // часы DS3231 / EEPROM AT24C32 (дисплей — на SPI)
  tft.init(240, 320);                  // ST7789 2.0" 240×320, общая шина SPI (SD_SCK/SD_MOSI)
  tft.setRotation(1);                  // ландшафт: 320×240 — строки телеметрии помещаются
  tft.fillScreen(ST77XX_BLACK);        // очистка при старте
  rtcOk = rtc.begin();                 // DS3231 (0x68); AT24C32 (0x50) — резерв под журнал
  if (rtcOk && rtc.lostPower()) rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));

  SPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  sdOk = SD.begin(SD_CS);              // MicroSD: журнал /journal.csv, настройки /settings.cfg, UI /www/
  if (sdOk) {
    sdSettingsRestore();               // файл на карте перекрывает NVS (резерв настроек)
    sdLog("Старт системы");
  }

  ds.begin();
  ds.setResolution(11);
  // П-3 (Сессия 57): конверт без блокировки loop — requestTemperatures() только
  // отправляет команду «мерить» и сразу возвращается; готовые показания читаем
  // через DS_CONV_MS (config.h) в loop().
  ds.setWaitForConversion(false);

  // PT1000 (MAX31865) — царга верх/низ, 4-wire, общая SPI с SD-картой
  rtdOk = rtdTs1.begin(MAX31865_4WIRE) && rtdTs2.begin(MAX31865_4WIRE);
  if (rtdOk) webLogAdd("PT1000 (MAX31865): царга верх/низ подключены (4-wire)");
  else webLogAdd("MAX31865 не ответил — царга 1/2 недоступны (резерва DS18B20 нет)");

  pinMode(PIN_WATER_FLOW, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_WATER_FLOW), flowIsr, RISING);

  analogReadResolution(12);

  webSetup();
}

void loop() {
  uint32_t now = millis();
  if (uiUpdReq) {                                             // морда с GitHub → SD
    uiUpdReq = false;
    // П-3 (Сессия 57): страховка — запрос мог прийти прямо перед стартом процесса;
    // обновление морды во время процесса запрещено (замораживает loop на секунды).
    if (running) webLogAdd("Обновление морды отклонено: идёт процесс");
    else uiUpdateFromGithub();
  }
  // П-3 (Сессия 57): неблокирующие DS18B20 — раз в 800 мс запускаем конверт
  // (мгновенно, без ожидания), через DS_CONV_MS читаем готовые показания.
  // Темп обновления температур прежний (каждые 800 мс), loop не замирает.
  if (now - lastDs >= 800 && !dsConvWait) {
    lastDs = now;
    ds.requestTemperatures(); dsReqMs = now; dsConvWait = true;
  }
  if (dsConvWait && now - dsReqMs >= DS_CONV_MS) { dsConvWait = false; readDs(); }
  readFlow();
  if (now - lastPzem >= 1000) { lastPzem = now; readPzem(); }
  readPressure();
  checkSafety();
  readLeak();        // лента KonNaD: вода на периметре -> emergencyStop (НЗ-клапаны закрыть,
                     // РМ-2м пауза, клапан воды №2 перекрывает воду; клапан воды №1 не трогается)
  waterProcess();    // клапан воды: термостат АВТО / ручные ВКЛ-закрыт / ВЫКЛ-открыт
  selectionDose();   // дозирование отбора: головы/пастеризация/тело + цели объёма
  waterValve2Manual(); // T-017: ручной режим Воды №2 (аварийный latch имеет приоритет)
  if (!emgAlarm && running) {
    rect_process();
  }
  if (now - lastLcd >= 500) { lastLcd = now; drawLcd(); }
  // ---------- Облако (MQTT): поддержка связи + телеметрия ----------
  if (staConnected && mqttHost.length()) {
    if (now - lastMqttTry >= 5000) {   // пересоединение не чаще раза в 5 с
      lastMqttTry = now;
      if (!mqtt.connected()) mqttConnect();
    }
    mqtt.loop();
    if (now - lastTelemetry >= MQTT_TELEMETRY_MS) { lastTelemetry = now; mqttTelemetry(); }
  }
  // ---------- Fail-safe облака (раздел 12 правил.md; решение заказчика 2026-12-30) ----------
  // Метка «контакт с брокером есть» обновляется при каждом проходе, пока брокер на связи
  // (вне guard'а staConnected: если упал Wi-Fi — connected() тоже false, таймер идёт).
  if (mqtt.connected()) lastMqttOk = now;
  // Режим «Облако» + процесс запущен + аварии нет + контакта нет дольше MQTT_LOST_EMG_MS
  // → СУЩЕСТВУЮЩАЯ аварийная процедура emergencyStop: клапаны отбора закрыты, РМ-2м
  // пауза + разгон выкл, зуммер, фаза отбора запоминается для «Снять аварию». Вода НЕ
  // перекрывается (leak=false, closeW2=false): клапан №1 открыт (охлаждение), клапан №2
  // не трогается — он закрывается только при проливе и «Аварийном стопе». Снятие аварии —
  // только вручную («Снять аварию»), решение заказчика 2026-12-30.
  if (ctlCloud && running && !emgAlarm && now - lastMqttOk >= MQTT_LOST_EMG_MS) {
    emergencyStop("Потеря связи с сервером >" + String(MQTT_LOST_EMG_MS / 1000UL) + " с",
                  false, false);
    ctlSet(false);                      // авто-возврат источника в «Локально»: повторных
                                        // срабатываний не будет, пока оператор не выберет «Облако»
  }
}
