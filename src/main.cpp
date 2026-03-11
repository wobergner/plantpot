#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include "esp_sleep.h"

// ---------------------------
// Hardware mapping (anpassen)
// ---------------------------
static constexpr int PIN_PUMP_FET = 16;
static constexpr int PIN_MOISTURE_PWR = 17;
static constexpr int PIN_MOISTURE_ADC = 34;
static constexpr int PIN_BATTERY_ADC = 35;

// 6 Touch-Eingänge für Reservoir-Level (oben -> unten oder umgekehrt, je nach Einbau)
static constexpr int TOUCH_PINS[6] = {T0, T3, T4, T5, T6, T7};
static constexpr int TOUCH_THRESHOLDS[6] = {35, 35, 35, 35, 35, 35};

// ---------------------------
// Netzwerk / MQTT
// ---------------------------
const char* WIFI_SSID = "YOUR_WIFI";
const char* WIFI_PASS = "YOUR_PASS";
const char* MQTT_HOST = "192.168.1.10";
const uint16_t MQTT_PORT = 1883;
const char* MQTT_USER = "";
const char* MQTT_PASS = "";
const char* DEVICE_ID = "plantpot01";

// Topics
String topicState;
String topicConfigSet;
String topicAlarm;
String topicLwt;

WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
WebServer server(80);
Preferences prefs;

struct Settings {
  uint32_t measurementIntervalSec = 12UL * 60UL * 60UL; // 2x pro 24h
  bool deepSleepEnabled = true;
  uint16_t pumpDurationMs = 2500;
  uint16_t moistureDryThreshold = 1800; // ADC dry/wet anpassen
  uint16_t moistureWetThreshold = 1200;
  float lowBatteryVolt = 3.45f;
  uint8_t lowReservoirPercent = 20;
};

struct Measurements {
  uint16_t moistureRaw = 0;
  uint8_t moisturePercent = 0;
  uint8_t reservoirPercent = 0;
  float batteryVolt = 0.0f;
  bool lowBatteryAlarm = false;
  bool lowReservoirAlarm = false;
};

Settings settings;
Measurements data;

// ---------------------------
// Hilfsfunktionen
// ---------------------------
uint8_t mapMoistureToPercent(uint16_t raw) {
  if (raw >= settings.moistureDryThreshold) return 0;
  if (raw <= settings.moistureWetThreshold) return 100;
  long pct = map(raw, settings.moistureDryThreshold, settings.moistureWetThreshold, 0, 100);
  return static_cast<uint8_t>(constrain(pct, 0, 100));
}

float readBatteryVoltage() {
  // Annahme: Spannungsteiler 2:1 (anpassen!), ADC 12-bit mit ~3.3V Referenz
  uint16_t raw = analogRead(PIN_BATTERY_ADC);
  float vAdc = (raw / 4095.0f) * 3.3f;
  return vAdc * 2.0f;
}

uint8_t readReservoirPercent() {
  int wetCount = 0;
  for (int i = 0; i < 6; i++) {
    uint16_t t = touchRead(TOUCH_PINS[i]);
    // Bei kapazitiven Touch-Pads: niedrigerer Wert = mehr Kapazität / Feuchtekontakt
    bool active = t < TOUCH_THRESHOLDS[i];
    if (active) wetCount++;
  }
  return static_cast<uint8_t>((wetCount * 100) / 6);
}

uint16_t readMoistureRaw() {
  digitalWrite(PIN_MOISTURE_PWR, HIGH);
  delay(30);
  uint16_t raw = analogRead(PIN_MOISTURE_ADC);
  digitalWrite(PIN_MOISTURE_PWR, LOW);
  return raw;
}

void pumpWater(uint16_t durationMs) {
  digitalWrite(PIN_PUMP_FET, HIGH);
  delay(durationMs);
  digitalWrite(PIN_PUMP_FET, LOW);
}

void saveSettings() {
  prefs.putULong("interval", settings.measurementIntervalSec);
  prefs.putBool("sleep", settings.deepSleepEnabled);
  prefs.putUShort("pumpMs", settings.pumpDurationMs);
  prefs.putUShort("dry", settings.moistureDryThreshold);
  prefs.putUShort("wet", settings.moistureWetThreshold);
  prefs.putFloat("lowBat", settings.lowBatteryVolt);
  prefs.putUChar("lowRes", settings.lowReservoirPercent);
}

void loadSettings() {
  settings.measurementIntervalSec = prefs.getULong("interval", settings.measurementIntervalSec);
  settings.deepSleepEnabled = prefs.getBool("sleep", settings.deepSleepEnabled);
  settings.pumpDurationMs = prefs.getUShort("pumpMs", settings.pumpDurationMs);
  settings.moistureDryThreshold = prefs.getUShort("dry", settings.moistureDryThreshold);
  settings.moistureWetThreshold = prefs.getUShort("wet", settings.moistureWetThreshold);
  settings.lowBatteryVolt = prefs.getFloat("lowBat", settings.lowBatteryVolt);
  settings.lowReservoirPercent = prefs.getUChar("lowRes", settings.lowReservoirPercent);
}

void publishState() {
  StaticJsonDocument<512> doc;
  doc["device"] = DEVICE_ID;
  doc["moisture_raw"] = data.moistureRaw;
  doc["moisture_percent"] = data.moisturePercent;
  doc["reservoir_percent"] = data.reservoirPercent;
  doc["battery_v"] = data.batteryVolt;
  doc["alarm_low_battery"] = data.lowBatteryAlarm;
  doc["alarm_low_reservoir"] = data.lowReservoirAlarm;
  doc["deep_sleep_enabled"] = settings.deepSleepEnabled;
  doc["measurement_interval_s"] = settings.measurementIntervalSec;

  String payload;
  serializeJson(doc, payload);
  mqtt.publish(topicState.c_str(), payload.c_str(), true);

  if (data.lowBatteryAlarm || data.lowReservoirAlarm) {
    StaticJsonDocument<256> alarm;
    alarm["device"] = DEVICE_ID;
    alarm["low_battery"] = data.lowBatteryAlarm;
    alarm["low_reservoir"] = data.lowReservoirAlarm;
    String alarmPayload;
    serializeJson(alarm, alarmPayload);
    mqtt.publish(topicAlarm.c_str(), alarmPayload.c_str(), true);
  }
}

void readSensorsAndEvaluate() {
  data.moistureRaw = readMoistureRaw();
  data.moisturePercent = mapMoistureToPercent(data.moistureRaw);
  data.reservoirPercent = readReservoirPercent();
  data.batteryVolt = readBatteryVoltage();

  data.lowBatteryAlarm = data.batteryVolt < settings.lowBatteryVolt;
  data.lowReservoirAlarm = data.reservoirPercent < settings.lowReservoirPercent;
}

void maybeAutoWater() {
  // Nur bewässern wenn zu trocken, Reservoir OK und Batterie OK
  bool dry = data.moisturePercent < 35;
  if (dry && !data.lowReservoirAlarm && !data.lowBatteryAlarm) {
    pumpWater(settings.pumpDurationMs);
  }
}

void handleMqttMessage(char* topic, byte* payload, unsigned int length) {
  String t = String(topic);
  String msg;
  msg.reserve(length);
  for (unsigned int i = 0; i < length; i++) msg += static_cast<char>(payload[i]);

  if (t != topicConfigSet) return;

  StaticJsonDocument<512> doc;
  DeserializationError err = deserializeJson(doc, msg);
  if (err) return;

  if (doc.containsKey("measurement_interval_s")) {
    settings.measurementIntervalSec = doc["measurement_interval_s"].as<uint32_t>();
  }
  if (doc.containsKey("deep_sleep_enabled")) {
    settings.deepSleepEnabled = doc["deep_sleep_enabled"].as<bool>();
  }
  if (doc.containsKey("pump_duration_ms")) {
    settings.pumpDurationMs = doc["pump_duration_ms"].as<uint16_t>();
  }
  if (doc.containsKey("moisture_dry_threshold")) {
    settings.moistureDryThreshold = doc["moisture_dry_threshold"].as<uint16_t>();
  }
  if (doc.containsKey("moisture_wet_threshold")) {
    settings.moistureWetThreshold = doc["moisture_wet_threshold"].as<uint16_t>();
  }
  if (doc.containsKey("low_battery_v")) {
    settings.lowBatteryVolt = doc["low_battery_v"].as<float>();
  }
  if (doc.containsKey("low_reservoir_percent")) {
    settings.lowReservoirPercent = doc["low_reservoir_percent"].as<uint8_t>();
  }
  if (doc.containsKey("pump_now") && doc["pump_now"].as<bool>()) {
    pumpWater(settings.pumpDurationMs);
  }

  saveSettings();
  publishState();
}

void setupWeb() {
  server.on("/", HTTP_GET, []() {
    String html = "<!doctype html><html><head><meta charset='utf-8'><title>Plantpot</title></head><body>";
    html += "<h2>Plantpot " + String(DEVICE_ID) + "</h2>";
    html += "<p>Bodenfeuchte: " + String(data.moisturePercent) + "% (" + String(data.moistureRaw) + ")</p>";
    html += "<p>Reservoir: " + String(data.reservoirPercent) + "%</p>";
    html += "<p>Batterie: " + String(data.batteryVolt, 2) + " V</p>";
    html += "<p>Alarm Batterie: " + String(data.lowBatteryAlarm ? "JA" : "Nein") + "</p>";
    html += "<p>Alarm Reservoir: " + String(data.lowReservoirAlarm ? "JA" : "Nein") + "</p>";
    html += "<h3>Einstellungen</h3>";
    html += "<form method='POST' action='/config'>";
    html += "Intervall [s]: <input name='interval' value='" + String(settings.measurementIntervalSec) + "'><br>";
    html += "Pumpdauer [ms]: <input name='pump' value='" + String(settings.pumpDurationMs) + "'><br>";
    html += "Low Battery [V]: <input name='lowbat' value='" + String(settings.lowBatteryVolt, 2) + "'><br>";
    html += "Low Reservoir [%]: <input name='lowres' value='" + String(settings.lowReservoirPercent) + "'><br>";
    html += "DeepSleep: <input type='checkbox' name='sleep' " + String(settings.deepSleepEnabled ? "checked" : "") + "><br>";
    html += "<button type='submit'>Speichern</button></form>";
    html += "<form method='POST' action='/pump'><button type='submit'>Jetzt pumpen</button></form>";
    html += "</body></html>";
    server.send(200, "text/html", html);
  });

  server.on("/config", HTTP_POST, []() {
    if (server.hasArg("interval")) settings.measurementIntervalSec = server.arg("interval").toInt();
    if (server.hasArg("pump")) settings.pumpDurationMs = server.arg("pump").toInt();
    if (server.hasArg("lowbat")) settings.lowBatteryVolt = server.arg("lowbat").toFloat();
    if (server.hasArg("lowres")) settings.lowReservoirPercent = server.arg("lowres").toInt();
    settings.deepSleepEnabled = server.hasArg("sleep");

    saveSettings();
    publishState();
    server.sendHeader("Location", "/");
    server.send(303);
  });

  server.on("/pump", HTTP_POST, []() {
    pumpWater(settings.pumpDurationMs);
    readSensorsAndEvaluate();
    publishState();
    server.sendHeader("Location", "/");
    server.send(303);
  });

  server.begin();
}

void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
    delay(250);
  }
}

void ensureMqtt() {
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(handleMqttMessage);

  if (mqtt.connected()) return;

  String clientId = String(DEVICE_ID) + "-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  bool ok;
  if (strlen(MQTT_USER) > 0) {
    ok = mqtt.connect(clientId.c_str(), MQTT_USER, MQTT_PASS, topicLwt.c_str(), 1, true, "offline");
  } else {
    ok = mqtt.connect(clientId.c_str(), topicLwt.c_str(), 1, true, "offline");
  }

  if (ok) {
    mqtt.publish(topicLwt.c_str(), "online", true);
    mqtt.subscribe(topicConfigSet.c_str());
  }
}

void maybeSleep() {
  if (!settings.deepSleepEnabled) return;
  mqtt.loop();
  delay(100);
  esp_sleep_enable_timer_wakeup((uint64_t)settings.measurementIntervalSec * 1000000ULL);
  esp_deep_sleep_start();
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_PUMP_FET, OUTPUT);
  digitalWrite(PIN_PUMP_FET, LOW);

  pinMode(PIN_MOISTURE_PWR, OUTPUT);
  digitalWrite(PIN_MOISTURE_PWR, LOW);

  analogReadResolution(12);

  prefs.begin("plantpot", false);
  loadSettings();

  topicState = String("plantpot/") + DEVICE_ID + "/state";
  topicConfigSet = String("plantpot/") + DEVICE_ID + "/config/set";
  topicAlarm = String("plantpot/") + DEVICE_ID + "/alarm";
  topicLwt = String("plantpot/") + DEVICE_ID + "/status";

  connectWiFi();
  ensureMqtt();
  setupWeb();

  readSensorsAndEvaluate();
  maybeAutoWater();
  readSensorsAndEvaluate();
  publishState();
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();
  ensureMqtt();

  mqtt.loop();
  server.handleClient();

  static bool slept = false;
  if (!slept) {
    slept = true;
    delay(3000); // kurz Zeit für Web/MQTT
    maybeSleep();
  }
}
