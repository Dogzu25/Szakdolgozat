#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BME280.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <esp_task_wdt.h>
#include <time.h>
#include "config.h"

const int SDA_PIN = 4;
const int SCL_PIN = 5;
const int UV_PIN  = 3;

const unsigned long MERESI_IDOKOZ_MS  = 60000UL;
const int           UV_MINTAK         = 16;
const char*         PUFFER_FAJL       = "/puffer.txt";
const char*         PUFFER_UJ_FAJL    = "/puffer_uj.txt";
const size_t        PUFFER_MAX_BAJT   = 200000;
const uint32_t      WDT_TIMEOUT_MS    = 120000;
const unsigned long TOKEN_ERVENYES_MS = 50UL * 60UL * 1000UL;
const time_t        ERVENYES_IDO      = 1700000000;

Adafruit_BME280 bme;
String idToken;
bool tokenVan = false;
unsigned long tokenIdo = 0;
unsigned long utolsoMeres = 0;
bool elsoMeres = true;

void wifiCsatlakozas() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.print("Wi-Fi csatlakozas");
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_JELSZO);
  unsigned long kezdet = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - kezdet < 15000) {
    delay(500);
    Serial.print(".");
    esp_task_wdt_reset();
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(" OK, IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println(" sikertelen");
  }
}

void idoSzinkron() {
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  Serial.print("Ido szinkronizalasa");
  unsigned long kezdet = millis();
  while (time(nullptr) < ERVENYES_IDO && millis() - kezdet < 15000) {
    delay(500);
    Serial.print(".");
    esp_task_wdt_reset();
  }
  Serial.println(time(nullptr) >= ERVENYES_IDO ? " OK" : " sikertelen");
}

bool bejelentkezes() {
  WiFiClientSecure kliens;
  kliens.setInsecure();
  HTTPClient http;

  String url = String("https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=") + FIREBASE_API_KEY;
  if (!http.begin(kliens, url)) return false;
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(10000);

  JsonDocument keres;
  keres["email"] = ESZKOZ_EMAIL;
  keres["password"] = ESZKOZ_JELSZO;
  keres["returnSecureToken"] = true;
  String torzs;
  serializeJson(keres, torzs);

  int kod = http.POST(torzs);
  bool siker = false;
  if (kod == 200) {
    JsonDocument valasz;
    if (!deserializeJson(valasz, http.getString())) {
      idToken = valasz["idToken"].as<String>();
      tokenIdo = millis();
      tokenVan = true;
      siker = true;
      Serial.println("Firebase bejelentkezes OK");
    }
  } else {
    Serial.printf("Firebase bejelentkezes sikertelen, HTTP %d\n", kod);
    if (kod > 0) Serial.println(http.getString());
  }
  http.end();
  return siker;
}

bool kuldes(const String& ts, const String& json) {
  WiFiClientSecure kliens;
  kliens.setInsecure();
  HTTPClient http;

  String url = String(FIREBASE_DB_URL) + "/meresek/" + ALLOMAS_ID + "/" + ts + ".json?auth=" + idToken;
  if (!http.begin(kliens, url)) return false;
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(10000);

  int kod = http.PUT(json);
  if (kod != 200) {
    Serial.printf("Kuldes sikertelen, HTTP %d\n", kod);
    if (kod == 401) tokenVan = false;
  }
  http.end();
  return kod == 200;
}

void pufferbeIr(const String& ts, const String& json) {
  File f = LittleFS.open(PUFFER_FAJL, FILE_APPEND);
  if (!f) {
    Serial.println("A puffer nem nyithato meg");
    return;
  }
  if (f.size() > PUFFER_MAX_BAJT) {
    Serial.println("A puffer megtelt, a meres elveszett");
    f.close();
    return;
  }
  f.print(ts);
  f.print(';');
  f.println(json);
  f.close();
  Serial.println("Meres a pufferbe mentve");
}

void pufferUrites() {
  if (!LittleFS.exists(PUFFER_FAJL)) return;
  File f = LittleFS.open(PUFFER_FAJL, FILE_READ);
  if (!f) return;

  File uj;
  bool hiba = false;
  int elkuldve = 0;

  while (f.available()) {
    String sor = f.readStringUntil('\n');
    sor.trim();
    if (sor.length() == 0) continue;

    if (!hiba) {
      int p = sor.indexOf(';');
      esp_task_wdt_reset();
      if (p > 0 && kuldes(sor.substring(0, p), sor.substring(p + 1))) {
        elkuldve++;
        continue;
      }
      hiba = true;
      uj = LittleFS.open(PUFFER_UJ_FAJL, FILE_WRITE);
    }
    if (uj) uj.println(sor);
  }
  f.close();
  if (uj) uj.close();

  LittleFS.remove(PUFFER_FAJL);
  if (hiba) LittleFS.rename(PUFFER_UJ_FAJL, PUFFER_FAJL);

  if (elkuldve > 0) Serial.printf("Pufferbol feltoltve: %d meres\n", elkuldve);
}

bool meres(String& ts, String& json) {
  time_t most = time(nullptr);
  if (most < ERVENYES_IDO) {
    Serial.println("Meg nincs pontos ido, a meres kimarad");
    return false;
  }

  bme.takeForcedMeasurement();
  float homerseklet = bme.readTemperature();
  float paratartalom = bme.readHumidity();
  float legnyomas = bme.readPressure() / 100.0F;
  if (isnan(homerseklet) || isnan(paratartalom) || isnan(legnyomas)) {
    Serial.println("Hibas BME280-olvasas, a meres kimarad");
    return false;
  }

  uint32_t osszeg = 0;
  for (int i = 0; i < UV_MINTAK; i++) {
    osszeg += analogReadMilliVolts(UV_PIN);
    delay(5);
  }
  float uvMillivolt = osszeg / (float)UV_MINTAK;
  float uvIndex = uvMillivolt / 100.0F;

  char buf[160];
  snprintf(buf, sizeof(buf),
           "{\"temp\":%.2f,\"hum\":%.1f,\"pres\":%.1f,\"uv\":%.1f,\"uvmv\":%.0f}",
           homerseklet, paratartalom, legnyomas, uvIndex, uvMillivolt);
  json = buf;
  ts = String((uint32_t)most);
  Serial.printf("[%s] %s\n", ts.c_str(), buf);
  return true;
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("=== Meroallomas indul ===");

  esp_task_wdt_config_t wdtBeallitas = {
    .timeout_ms = WDT_TIMEOUT_MS,
    .idle_core_mask = 0,
    .trigger_panic = true
  };
  if (esp_task_wdt_reconfigure(&wdtBeallitas) != ESP_OK) {
    esp_task_wdt_init(&wdtBeallitas);
  }
  esp_task_wdt_add(NULL);

  Wire.begin(SDA_PIN, SCL_PIN);
  if (!bme.begin(0x76, &Wire)) {
    Serial.println("HIBA: a BME280 nem talalhato, ujraindulas 10 s mulva");
    delay(10000);
    ESP.restart();
  }
  bme.setSampling(Adafruit_BME280::MODE_FORCED,
                  Adafruit_BME280::SAMPLING_X1,
                  Adafruit_BME280::SAMPLING_X1,
                  Adafruit_BME280::SAMPLING_X1,
                  Adafruit_BME280::FILTER_OFF);
  Serial.println("BME280 rendben");

  analogReadResolution(12);
  analogSetPinAttenuation(UV_PIN, ADC_11db);

  if (!LittleFS.begin(true)) {
    Serial.println("HIBA: a LittleFS nem indul, puffer nelkul fut");
  }

  wifiCsatlakozas();
  if (WiFi.status() == WL_CONNECTED) {
    idoSzinkron();
    bejelentkezes();
  }
}

void loop() {
  esp_task_wdt_reset();

  if (elsoMeres || millis() - utolsoMeres >= MERESI_IDOKOZ_MS) {
    utolsoMeres = millis();
    elsoMeres = false;

    if (time(nullptr) < ERVENYES_IDO) {
      wifiCsatlakozas();
      if (WiFi.status() == WL_CONNECTED) idoSzinkron();
    }

    String ts, json;
    if (!meres(ts, json)) return;

    bool elkuldve = false;
    wifiCsatlakozas();
    if (WiFi.status() == WL_CONNECTED) {
      if (!tokenVan || millis() - tokenIdo > TOKEN_ERVENYES_MS) bejelentkezes();
      if (tokenVan) {
        pufferUrites();
        elkuldve = kuldes(ts, json);
        if (!elkuldve && !tokenVan && bejelentkezes()) {
          elkuldve = kuldes(ts, json);
        }
      }
    }

    if (elkuldve) {
      Serial.println("Elkuldve a Firebase-be");
    } else {
      pufferbeIr(ts, json);
    }
  }

  delay(100);
}
