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

// ---------- Управление РМ2м ----------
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
  // Каркас режима Ректификация (по образцу Самовара, distiller.h):
  // 1) выход на режим: разгон до стабилизации Т царги;
  // 2) работа «на себя» RECT_STAB_MIN_S секунд;
  // 3) отбор: РМ2м в рабочем режиме, контроль дрейфа Т царги;
  //    дрейф > RECT_BODY_TSARGA_BAND -> пауза отбора.
  static bool stabilizing = true;
  static uint32_t stabStart = 0;
  static float tsargaRef = NAN;

  if (stabilizing) {
    setPowerMode(true);  // разгон
    if (isnan(tsargaRef)) { tsargaRef = tTsarga; stabStart = millis(); }
    if (!isnan(tTsarga) && fabs(tTsarga - tsargaRef) < 0.05f &&
        millis() - stabStart > RECT_STAB_MIN_S * 1000UL) {
      stabilizing = false;
      setPowerMode(false);
      tsargaRef = tTsarga;
    } else if (!isnan(tTsarga)) tsargaRef = tTsarga;
  } else {
    setPowerMode(false);  // рабочий отбор
    if (!isnan(tTsarga) && !isnan(tsargaRef)) {
      float drift = tTsarga - tsargaRef;
      selectionRate = drift < -RECT_BODY_TSARGA_BAND ? 0 : selectionRate;  // упрощённый каркас
      if (fabs(drift) > RECT_BODY_TSARGA_BAND) {
        rm2mPause(true);   // дрейф температуры — пауза отбора
      } else {
        rm2mPause(false);
        tsargaRef = 0.9f * tsargaRef + 0.1f * tTsarga;  // мягкое слежение уставки
      }
    }
  }
}

void nbk_process() {
  // Каркас режима НБК (по образцу Самовара, nbk.h):
  // держим Т пара (резервный датчик IDX_SPARE) около уставки NBK_STEAM_SETPOINT,
  // управляая РМ2м клеммами разгон/пауза (гистерезис NBK_STEAM_TOL).
  float tSteam = isnan(tSpare) ? tTsarga : tSpare;
  if (isnan(tSteam)) return;
  if (tSteam > NBK_STEAM_SETPOINT + NBK_STEAM_TOL) {
    rm2mRazgon(false); rm2mPause(true);   // перегрев пара -> снять мощность
  } else if (tSteam < NBK_STEAM_SETPOINT - NBK_STEAM_TOL) {
    rm2mPause(false); rm2mRazgon(true);   // недобор -> разгон/нагрев
  } else {
    rm2mRazgon(false); rm2mPause(false);  // рабочий режим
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
  oled.printf("Sel: %5.0f ml/h\n", selectionRate);
  if (alarm) oled.printf("!!! %s\n", alarmMsg.c_str());
  oled.display();
}

// ---------- Setup / Loop ----------
// ---------- Веб-сервер ----------
void handleCmd(const String& c) {
  webLogAdd("Команда: " + c);
  if (c == "mode_rect") { mode = MODE_RECT; running = false; }
  else if (c == "mode_nbk") { mode = MODE_NBK; running = false; }
  else if (c == "razgon") { alarm = false; digitalWrite(PIN_BUZZER, LOW); setPowerMode(true); running = true; }
  else if (c == "pause") { rm2mPause(true); }
  else if (c == "start") { alarm = false; alarmMsg = ""; digitalWrite(PIN_BUZZER, LOW); running = true;
    rm2mPause(false); webLogAdd("Старт процесса"); }
  else if (c == "stop") { emergencyStop("Стоп по команде"); digitalWrite(PIN_BUZZER, LOW); running = false; }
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
  server.begin();
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_RM2M_RAZGON, OUTPUT); digitalWrite(PIN_RM2M_RAZGON, LOW);
  pinMode(PIN_RM2M_PAUSE, OUTPUT);  digitalWrite(PIN_RM2M_PAUSE, LOW);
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
  if (!alarm && running) {
    if (mode == MODE_RECT) rect_process(); else nbk_process();
  }
  if (digitalRead(PIN_BTN) == LOW) {  // короткое нажатие: смена режима
    mode = (mode == MODE_RECT) ? MODE_NBK : MODE_RECT;
    delay(300);
  }
  if (now - lastLcd >= 500) { lastLcd = now; drawLcd(); }
}
