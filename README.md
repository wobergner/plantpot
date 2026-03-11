# Selbstbewässernder Blumentopf (Lolin32 Lite)

Dieses Projekt ist ein Firmware-Grundgerüst für deinen beschriebenen Aufbau:

- **Lolin32 Lite (ESP32)** mit direktem Batterieanschluss
- **Pumpe über FET** geschaltet
- **CAP-SHYG** kapazitiver Bodenfeuchte-Sensor mit abschaltbarer Versorgung (Strom sparen)
- **6 Touch-Eingänge** zur Reservoir-Level-Messung
- **MQTT zu Node-RED** für Messwerte, Alarme und Konfiguration
- **Webinterface** auf dem Gerät für Messwerte + Einstellungen
- Messung standardmäßig **2x pro 24h** (Intervall 12h)
- optionaler **Deep-Sleep**, per MQTT oder Webinterface abschaltbar
- **Batteriespannungsüberwachung** + Alarm bei niedrigem Wert
- **Reservoir-Alarm** bei niedrigem Füllstand

## 1) Projektstruktur

- `src/main.cpp`: Firmware
- `platformio.ini`: PlatformIO-Konfiguration

## 2) Hardware-Pins (anpassen)

In `src/main.cpp` oben konfigurieren:

- `PIN_PUMP_FET`
- `PIN_MOISTURE_PWR`
- `PIN_MOISTURE_ADC`
- `PIN_BATTERY_ADC`
- `TOUCH_PINS[6]`
- `TOUCH_THRESHOLDS[6]`

> Hinweis: Touch-Schwellen und ADC-Kennlinie müssen am echten Aufbau kalibriert werden.

## 3) WLAN / MQTT

In `src/main.cpp` anpassen:

- `WIFI_SSID`, `WIFI_PASS`
- `MQTT_HOST`, `MQTT_PORT`, `MQTT_USER`, `MQTT_PASS`
- `DEVICE_ID`

### MQTT Topics

- State: `plantpot/<deviceId>/state`
- Alarm: `plantpot/<deviceId>/alarm`
- Online-Status (LWT): `plantpot/<deviceId>/status`
- Konfig setzen: `plantpot/<deviceId>/config/set`

## 4) Konfiguration via MQTT (Node-RED UI)

Sende JSON an `plantpot/<deviceId>/config/set`.

Beispiel:

```json
{
  "measurement_interval_s": 43200,
  "deep_sleep_enabled": true,
  "pump_duration_ms": 2500,
  "moisture_dry_threshold": 1800,
  "moisture_wet_threshold": 1200,
  "low_battery_v": 3.45,
  "low_reservoir_percent": 20,
  "pump_now": false
}
```

## 5) Webinterface

Nach dem Verbinden über die IP des ESP32 erreichbar:

- `/` zeigt Messwerte + Alarme + Formular für Einstellungen
- `/pump` startet manuelle Pumpen-Aktion

## 6) Batteriemessung

Aktuell ist ein **2:1 Spannungsteiler** im Code angenommen. Falls dein Teiler anders ist, die Umrechnung in `readBatteryVoltage()` anpassen.

## 7) Build/Flash

```bash
pio run
pio run -t upload
pio device monitor
```

## 8) Nächste Schritte

- Touch-Level exakt kalibrieren
- Feuchte-Rohwert dry/wet kalibrieren
- Node-RED Flow für Dashboard/Alarm ergänzen
- optional: OTA-Update ergänzen
