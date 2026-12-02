// =====================================================================
// Автоматика «тест» — Ректификация / НБК
// Платформа: ESP32-S3-DevKitC-1 N16R8 (Arduino, PlatformIO)
// Образец: проект «Самовар» (LKosoj)
// =====================================================================
#include <Arduino.h>
#include <Wire.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <PZEM004Tv30.h>
#include <Adafruit_SSD1306.h>
#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include "web.h"

#include "config.h"

// ---------- Оборудование ----------
OneWire oneWire(PIN_ONE_WIRE);
DallasTemperature ds(&oneWire);
PZEM004Tv30 pzem(Serial1, PZEM_RX, PZEM_TX);
Adafruit_SSD1306 oled(128, 64, &Wire, -1);

// ---------- Состояние ----------
enum Mode { MODE_RECT, MODE_NBK };
Mode mode = MODE_RECT;

float tCube = NAN, tTsarga = NAN, tTca = NAN, tWater1 = NAN, tWater2 = NAN, tSpare = NAN;
float pressureKpa = 0;
float flowLmin = 0;
float powerW = 0, energyKwh = 0;
float selectionRate = 0;  // расчётная скорость отбора, мл/ч (по дельте Т царги, каркас)

volatile uint32_t flowPulses = 0;
void IRAM_ATTR flowIsr() { flowPulses++; }

uint32_t waterLostSince = 0;
bool alarm = false;
String alarmMsg = "";

uint32_t lastLcd = 0, lastDs = 0, lastPzem = 0;

// ---------- Веб-интерфейс ----------
AsyncWebServer server(WEB_PORT);
bool razgonOn = false, pauseOn = false;
bool running = false;                       // процесс запущен (Старт)
String webLog[20]; int webLogIdx = 0;       // кольцевой журнал для страницы

void webLogAdd(const String& s) {
  uint32_t sec = millis() / 1000;
  webLog[webLogIdx] = String(sec / 60) + "м " + String(sec % 60) + "с  " + s;
  webLogIdx = (webLogIdx + 1) % 20;
}

// ---------- Клапаны отбора (нормально закрытые) ----------
// НЗ-клапан: обесточен = закрыт (безопасно при аварии/перезагрузке).
// Отбор регулируется времязадающим дозированием: внутри периода SEL_PERIOD_S
// клапан открыт долю, пропорциональную заданной скорости (мл/ч).
// phase: SEL_OFF / SEL_HEADS (узел №1, царга пастеризации) / SEL_BODY (узел №2, основная царга)
enum SelPhase { SEL_OFF, SEL_HEADS, SEL_BODY };
SelPhase selPhase = SEL_OFF;
float headsRate = HEADS_RATE_DEFAULT;   // мл/ч
float bodyRate  = BODY_RATE_DEFAULT;    // мл/ч
float valveHeadsOpen = false, valveBodyOpen = false;
uint32_t selVolumeHeadMl = 0, selVolumeBodyMl = 0;   // накопленный объём

void valveWrite(int pin, bool open) { digitalWrite(pin, open ? VALVE_OPEN_STATE : !VALVE_OPEN_STATE); }

void valvesAllClosed() {
  valveWrite(PIN_VALVE_HEADS, false);
  valveWrite(PIN_VALVE_BODY, false);
  valveHeadsOpen = false;
  valveBodyOpen = false;
}

void selectionDose() {
  // Времязадающее дозирование: внутри периода SEL_PERIOD_S клапан открыт долю
  // периода, пропорциональную заданной скорости. За полный (100%) отбор принято
  // SEL_RATE_MAX мл/ч (калибруется в config.h под производительность узла отбора).
  static uint32_t periodStart = 0;
  uint32_t now = millis();
  if (periodStart == 0 || now - periodStart >= (uint32_t)(SEL_PERIOD_S * 1000))
    periodStart = now;
  uint32_t inPeriod = now - periodStart;

  bool headsOpen = false, bodyOpen = false;
  if (selPhase == SEL_HEADS && headsRate > 0) {
    float duty = headsRate / SEL_RATE_MAX;                 // доля периода, 0..1
    headsOpen = inPeriod < (uint32_t)(duty * SEL_PERIOD_S * 1000);
  } else if (selPhase == SEL_BODY && bodyRate > 0) {
    float duty = bodyRate / SEL_RATE_MAX;
    bodyOpen = inPeriod < (uint32_t)(duty * SEL_PERIOD_S * 1000);
  }
  valveWrite(PIN_VALVE_HEADS, headsOpen);
  valveWrite(PIN_VALVE_BODY, bodyOpen);
  valveHeadsOpen = headsOpen;
  valveBodyOpen = bodyOpen;

  // Учёт отобранного объёма (расчётный, по заданной скорости при открытом клапане)
  static uint32_t lastTick = 0;
  float dt = lastTick ? (now - lastTick) / 1000.0f : 0;
  lastTick = now;
  if (valveHeadsOpen) selVolumeHeadMl += (uint32_t)(headsRate / 3600.0f * dt);
  if (valveBodyOpen)  selVolumeBodyMl += (uint32_t)(bodyRate / 3600.0f * dt);
  selectionRate = selPhase == SEL_HEADS ? headsRate : selPhase == SEL_BODY ? bodyRate : 0;
}

void selectionStop() {
  if (selPhase != SEL_OFF) webLogAdd("Отбор остановлен");
  selPhase = SEL_OFF;
  valvesAllClosed();
}

void selectionStart(SelPhase ph) {
  const char* name = ph == SEL_HEADS ? "Головы (узел №1, ц. пастеризации)"
                                     : "Тело (узел №2, над основной царгой)";
  selPhase = ph;
  webLogAdd(String("Отбор: ") + name);
}


void rm2mRazgon(bool on) { digitalWrite(PIN_RM2M_RAZGON, on ? HIGH : LOW); razgonOn = on;
  webLogAdd(on ? "Разгон ВКЛ" : "Разгон ВЫКЛ"); }
void rm2mPause(bool on)  { digitalWrite(PIN_RM2M_PAUSE, on ? HIGH : LOW); pauseOn = on;
  webLogAdd(on ? "Пауза отбора ВКЛ" : "Пауза отбора ВЫКЛ"); }

void setPowerMode(bool razgon) {
  // РМ2м: разгон = полная мощность (выход колонны на режим);
  // пауза снята = рабочий отбор, регулируемый самим РМ2м.
  rm2mRazgon(razgon);
  if (razgon) rm2mPause(false);
}

void emergencyStop(const String& why) {
  alarm = true;
  alarmMsg = why;
  valvesAllClosed();   // НЗ-клапаны отбора закрыть
  rm2mPause(true);     // клемма «Пауза» — снятие мощности
  rm2mRazgon(false);
  digitalWrite(PIN_BUZZER, HIGH);
  Serial.println("ALARM: " + why);
}

// ---------- Датчики ----------
void readDs() {
  ds.requestTemperatures();
  tCube   = ds.getTempCByIndex(IDX_CUBE);
  tTsarga = ds.getTempCByIndex(IDX_TSARGA);
  tTca    = ds.getTempCByIndex(IDX_TCA);
  tWater1 = ds.getTempCByIndex(IDX_WATER_OUT1);
  tWater2 = ds.getTempCByIndex(IDX_WATER_OUT2);
  tSpare  = ds.getTempCByIndex(IDX_SPARE);
}

void readFlow() {
  static uint32_t last = 0;
  static uint32_t lastPulses = 0;
  uint32_t now = millis();
  if (now - last >= 1000) {
    uint32_t p = flowPulses;
    flowLmin = (p - lastPulses) / FLOW_PULSES_PER_L * 60.0f / ((now - last) / 1000.0f);
    lastPulses = p;
    last = now;
  }
}

void readPressure() {
  float v = analogReadMilliVolts(PIN_PRESSURE) / 1000.0f;
  pressureKpa = (v - PRESSURE_ZERO_V) * PRESSURE_KPA_PER_V;
  if (pressureKpa < 0) pressureKpa = 0;
}

void readPzem() {
  powerW = pzem.power();
  energyKwh = pzem.energy();
}

// ---------- Контроль безопасности (как в Самоваре: воды нет -> нагрев off) ----------
void checkSafety() {
  static bool waterOk = true;
  waterOk = flowLmin >= WATER_MIN_FLOW_LMIN;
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
void rect_process() {
  // Режим Ректификация (по образцу Самовара, distiller.h):
  // 1) выход на режим: разгон до стабилизации Т царги;
  // 2) работа «на себя» RECT_STAB_MIN_S секунд;
  // 3) отбор голов — узел №1 на царге пастеризации (клапан НЗ, дозирование);
  // 4) отбор тела — узел №2 над основной царгой; контроль дрейфа Т царги:
  //    дрейф > RECT_BODY_TSARGA_BAND -> пауза отбора (клапаны закрыты, РМ2м пауза).
  static bool stabilizing = true;
  static uint32_t stabStart = 0;
  static float tsargaRef = NAN;

  if (stabilizing) {
    setPowerMode(true);  // разгон
    selectionStop();
    if (isnan(tsargaRef)) { tsargaRef = tTsarga; stabStart = millis(); }
    if (!isnan(tTsarga) && fabs(tTsarga - tsargaRef) < 0.05f &&
        millis() - stabStart > RECT_STAB_MIN_S * 1000UL) {
      stabilizing = false;
      setPowerMode(false);
      tsargaRef = tTsarga;
      webLogAdd("Стабилизация завершена, готов к отбору голов");
      if (selPhase == SEL_OFF) selectionStart(SEL_HEADS);  // авто-переход к головам
    } else if (!isnan(tTsarga)) tsargaRef = tTsarga;
  } else {
    setPowerMode(false);  // рабочий отбор
    if (selPhase == SEL_OFF) selectionStart(SEL_HEADS);
    if (!isnan(tTsarga) && !isnan(tsargaRef) && selPhase == SEL_BODY) {
      float drift = tTsarga - tsargaRef;
      if (fabs(drift) > RECT_BODY_TSARGA_BAND) {
        valveWrite(PIN_VALVE_BODY, false); valveBodyOpen = false;  // пауза отбора тела
        rm2mPause(true);
      } else {
        rm2mPause(false);
        tsargaRef = 0.9f * tsargaRef + 0.1f * tTsarga;  // мягкое слежение уставки
      }
    }
  }
}

void nbk_process() {
  // Режим НБК (по образцу Самовара, nbk.h): держим Т пара (IDX_SPARE) около
  // уставки NBK_STEAM_SETPOINT, управляя РМ2м клеммами разгон/пауза (гистерезис).
  // Тело отбирается непрерывно через узел №2 (клапан НЗ, дозирование bodyRate).
  if (selPhase == SEL_OFF) selectionStart(SEL_BODY);
  float tSteam = isnan(tSpare) ? tTsarga : tSpare;
  if (!isnan(tSteam)) {
    if (tSteam > NBK_STEAM_SETPOINT + NBK_STEAM_TOL) {
      rm2mRazgon(false); rm2mPause(true);   // перегрев пара -> снять мощность
    } else if (tSteam < NBK_STEAM_SETPOINT - NBK_STEAM_TOL) {
      rm2mPause(false); rm2mRazgon(true);   // недобор -> разгон/нагрев
    } else {
      rm2mRazgon(false); rm2mPause(false);  // рабочий режим
    }
  }
}

// ---------- Дисплей ----------
void drawLcd() {
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.printf("%s  P=%.0fW  %.1fkWh\n", mode == MODE_RECT ? "RECT" : "NBK", powerW, energyKwh);
  oled.printf("Kub:%5.1f Ts:%5.1f\n", tCube, tTsarga);
  oled.printf("TCA:%5.1f W1:%5.1f\n", tTca, tWater1);
  oled.printf("W2:%5.1f  P:%4.1fkPa\n", tWater2, pressureKpa);
  oled.printf("Water:%4.1fl/min\n", flowLmin);
  oled.printf("%s H%d B%d %.0fml/h\n",   // фаза отбора и состояние клапанов
    selPhase == SEL_HEADS ? "HEADS" : selPhase == SEL_BODY ? "BODY" : "SEL-",
    (int)valveHeadsOpen, (int)valveBodyOpen, selectionRate);
  oled.printf("Vol: H=%luml B=%luml\n", selVolumeHeadMl, selVolumeBodyMl);
  if (alarm) oled.printf("!!! %s\n", alarmMsg.c_str());
  oled.display();
}

// ---------- Setup / Loop ----------
// ---------- Веб-сервер ----------
void handleCmd(const String& c) {
  webLogAdd("Команда: " + c);
  if (c == "mode_rect") { mode = MODE_RECT; running = false; selectionStop(); }
  else if (c == "mode_nbk") { mode = MODE_NBK; running = false; selectionStop(); }
  else if (c == "razgon") { alarm = false; digitalWrite(PIN_BUZZER, LOW); setPowerMode(true); running = true; }
  else if (c == "pause") { rm2mPause(true); }
  else if (c == "start") { alarm = false; alarmMsg = ""; digitalWrite(PIN_BUZZER, LOW); running = true;
    rm2mPause(false); webLogAdd("Старт процесса"); }
  else if (c == "stop") { emergencyStop("Стоп по команде"); digitalWrite(PIN_BUZZER, LOW); running = false; }
  // --- отбор ---
  else if (c == "sel_heads")  selectionStart(SEL_HEADS);   // узел №1 (ц. пастеризации)
  else if (c == "sel_body")   selectionStart(SEL_BODY);    // узел №2 (над основной царгой)
  else if (c == "sel_stop")   selectionStop();
  else if (c == "sel_reset")  { selVolumeHeadMl = 0; selVolumeBodyMl = 0; webLogAdd("Объёмы сброшены"); }
}

void webSetup() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Wi-Fi");
  for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED; i++) { delay(500); Serial.print('.'); }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Веб-интерфейс: http://"); Serial.println(WiFi.localIP());
    webLogAdd("IP: " + WiFi.localIP().toString());
  } else webLogAdd("Wi-Fi не подключен!");

  server.on("/", HTTP_GET, [](AsyncWebServerRequest* r) {
    r->send_P(200, "text/html", WEB_PAGE);
  });
  server.on("/api/status", HTTP_GET, [](AsyncWebServerRequest* r) {
    String s = "{\"cube\":" + String(tCube, 1) + ",\"tsarga\":" + String(tTsarga, 2) +
      ",\"tca\":" + String(tTca, 1) + ",\"spare\":" + String(tSpare, 1) +
      ",\"water1\":" + String(tWater1, 1) + ",\"water2\":" + String(tWater2, 1) +
      ",\"flow\":" + String(flowLmin, 2) + ",\"press\":" + String(pressureKpa, 1) +
      ",\"power\":" + String(powerW, 0) + ",\"energy\":" + String(energyKwh, 2) +
      ",\"sel\":" + String(selectionRate, 0) +
      ",\"mode\":\"" + String(mode == MODE_RECT ? "RECT" : "NBK") + "\"" +
      ",\"razgon\":" + String(razgonOn ? "true" : "false") +
      ",\"pause\":" + String(pauseOn ? "true" : "false") +
      ",\"running\":" + String(running ? "true" : "false") +
      ",\"alarm\":" + String(alarm ? "true" : "false") +
      ",\"selPhase\":\"" + String(selPhase == SEL_HEADS ? "HEADS" : selPhase == SEL_BODY ? "BODY" : "OFF") + "\"" +
      ",\"vHeads\":" + String(valveHeadsOpen ? "true" : "false") +
      ",\"vBody\":" + String(valveBodyOpen ? "true" : "false") +
      ",\"headsRate\":" + String(headsRate, 0) + ",\"bodyRate\":" + String(bodyRate, 0) +
      ",\"volHead\":" + String(selVolumeHeadMl) + ",\"volBody\":" + String(selVolumeBodyMl) +
      ",\"alarmMsg\":\"" + alarmMsg + "\",\"log\":[";
    for (int i = 0; i < 20; i++) {
      const String& line = webLog[(webLogIdx + i) % 20];
      if (line.length()) s += "\"" + line + "\"" + (i < 19 ? "," : "");
    }
    s += "]}";
    r->send(200, "application/json", s);
  });
  server.on("/api/cmd", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (r->hasParam("c")) handleCmd(r->getParam("c")->value());
    r->send(200, "text/plain", "ok");
  });
  server.on("/api/set", HTTP_POST, [](AsyncWebServerRequest* r) {
    // Установка скоростей отбора, мл/ч: /api/set?heads=250&body=2500
    if (r->hasParam("heads")) {
      float v = r->getParam("heads")->value().toFloat();
      if (v >= 0 && v <= SEL_RATE_MAX) { headsRate = v; webLogAdd("Скорость голов: " + String(v, 0) + " мл/ч"); }
    }
    if (r->hasParam("body")) {
      float v = r->getParam("body")->value().toFloat();
      if (v >= 0 && v <= SEL_RATE_MAX) { bodyRate = v; webLogAdd("Скорость тела: " + String(v, 0) + " мл/ч"); }
    }
    r->send(200, "text/plain", "ok");
  });
  server.begin();
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_RM2M_RAZGON, OUTPUT); digitalWrite(PIN_RM2M_RAZGON, LOW);
  pinMode(PIN_RM2M_PAUSE, OUTPUT);  digitalWrite(PIN_RM2M_PAUSE, LOW);
  pinMode(PIN_VALVE_HEADS, OUTPUT); pinMode(PIN_VALVE_BODY, OUTPUT);
  valvesAllClosed();                // НЗ-клапаны отбора: закрыты при старте
  pinMode(PIN_BUZZER, OUTPUT);      digitalWrite(PIN_BUZZER, LOW);
  pinMode(PIN_BTN, INPUT_PULLUP);

  Wire.begin(OLED_SDA, OLED_SCL);
  oled.begin(SSD1306_SWITCHCAPVCC, 0x3C);

  ds.begin();
  ds.setResolution(11);

  pinMode(PIN_WATER_FLOW, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_WATER_FLOW), flowIsr, RISING);

  analogReadResolution(12);

  webSetup();
}

void loop() {
  uint32_t now = millis();
  if (now - lastDs >= 800)   { lastDs = now; readDs(); }
  readFlow();
  if (now - lastPzem >= 1000) { lastPzem = now; readPzem(); }
  readPressure();
  checkSafety();
  selectionDose();  // дозирование отбора через НЗ-клапаны (узел №1/№2)
  if (!alarm && running) {
    if (mode == MODE_RECT) rect_process(); else nbk_process();
  }
  if (digitalRead(PIN_BTN) == LOW) {  // короткое нажатие: смена режима
    mode = (mode == MODE_RECT) ? MODE_NBK : MODE_RECT;
    selectionStop();
    delay(300);
  }
  if (now - lastLcd >= 500) { lastLcd = now; drawLcd(); }
}
