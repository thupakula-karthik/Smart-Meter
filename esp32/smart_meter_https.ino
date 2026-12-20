#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <PZEM004Tv30.h>
#include <Preferences.h>

// ===================== USER CONFIG =====================
const char* WIFI_SSID     = "YOUR_WIFI_NAME";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
const char* SERVER_URL    = "https://smartmeterkucet.netlify.app";
const char* ALERT_PHONE   = "+91XXXXXXXXXX";

// Pin Definitions (matches mounted board)
#define PZEM_RX_PIN    16
#define PZEM_TX_PIN    17
#define SSR_PIN        25
#define SIM800_RX_PIN  26
#define SIM800_TX_PIN  27
#define BUZZER_PIN     32
#define LED_PIN        33
// =======================================================

PZEM004Tv30 pzem(Serial2, PZEM_RX_PIN, PZEM_TX_PIN);
HardwareSerial sim800(1);
Preferences prefs;

bool masterRelayOn     = true;
bool isTripped         = false;
bool isLowCurrentAlert = false;
bool highSmsSent       = false;
bool lowSmsSent        = false;

float highLimit        = 15.0;
float lowLimit         = 0.25;
float unitPrice        = 6.50;
float dailyStartEnergy = 0.0;

bool s_bulb = false, s_fan = false, s_tv = false, s_fridge = false, s_ac = false;
float r_bulb_i = 0.09, r_fan_p = 75.0, r_tv_p = 120.0, r_fridge_p = 250.0, r_ac_p = 1800.0;

float v = 0, i = 0, p = 0, e = 0, f = 0, pf = 0;

unsigned long lastReadMs = 0;
unsigned long lastSyncMs = 0;
unsigned long lowStartMs = 0;

void applyRelayOutput() {
  bool outputOn = masterRelayOn && !isTripped;
  digitalWrite(SSR_PIN, outputOn ? HIGH : LOW);
  digitalWrite(LED_PIN, (isTripped || isLowCurrentAlert) ? HIGH : LOW);
  digitalWrite(BUZZER_PIN, isTripped ? HIGH : LOW);
}

void sendSMS(const String& message) {
  sim800.println("AT+CMGF=1");
  delay(200);
  sim800.print("AT+CMGS=\"");
  sim800.print(ALERT_PHONE);
  sim800.println("\"");
  delay(200);
  sim800.print(message);
  delay(100);
  sim800.write(26);
  delay(500);
  Serial.println("[GSM] SMS sent: " + message);
}

void loadSettings() {
  prefs.begin("smartmeter", false);
  highLimit        = prefs.getFloat("highLimit", 15.0);
  lowLimit         = prefs.getFloat("lowLimit", 0.25);
  unitPrice        = prefs.getFloat("unitPrice", 6.50);
  dailyStartEnergy = prefs.getFloat("dailyBase", 0.0);
  r_bulb_i         = prefs.getFloat("r_bulb_i", 0.09);
  r_fan_p          = prefs.getFloat("r_fan_p", 75.0);
  r_tv_p           = prefs.getFloat("r_tv_p", 120.0);
  r_fridge_p       = prefs.getFloat("r_fridge_p", 250.0);
  r_ac_p           = prefs.getFloat("r_ac_p", 1800.0);
}

void saveSettings() {
  prefs.putFloat("highLimit", highLimit);
  prefs.putFloat("lowLimit", lowLimit);
  prefs.putFloat("unitPrice", unitPrice);
  prefs.putFloat("r_bulb_i", r_bulb_i);
  prefs.putFloat("r_fan_p", r_fan_p);
  prefs.putFloat("r_tv_p", r_tv_p);
  prefs.putFloat("r_fridge_p", r_fridge_p);
  prefs.putFloat("r_ac_p", r_ac_p);
}

void executeCommand(JsonObject doc) {
  if (doc.containsKey("set_relay") && !isTripped) {
    masterRelayOn = doc["set_relay"].as<bool>();
    applyRelayOutput();
  }
  if (doc.containsKey("reset_trip") && doc["reset_trip"].as<bool>()) {
    isTripped = false;
    isLowCurrentAlert = false;
    highSmsSent = false;
    lowSmsSent = false;
    masterRelayOn = true;
    applyRelayOutput();
  }
  if (doc.containsKey("set_limit")) {
    highLimit = doc["set_limit"].as<float>();
    saveSettings();
  }
  if (doc.containsKey("set_low_limit")) {
    lowLimit = doc["set_low_limit"].as<float>();
    saveSettings();
  }
  if (doc.containsKey("set_unit_price")) {
    unitPrice = doc["set_unit_price"].as<float>();
    saveSettings();
  }
  if (doc.containsKey("toggle")) {
    String id = doc["toggle"].as<String>();
    bool st = doc["state"].as<bool>();
    if (id == "bulb") s_bulb = st;
    else if (id == "fan") s_fan = st;
    else if (id == "tv") s_tv = st;
    else if (id == "fridge") s_fridge = st;
    else if (id == "ac") s_ac = st;
  }
  if (doc.containsKey("update_ratings")) {
    if (doc.containsKey("bulb_i"))   r_bulb_i   = doc["bulb_i"].as<float>();
    if (doc.containsKey("fan_p"))    r_fan_p    = doc["fan_p"].as<float>();
    if (doc.containsKey("tv_p"))     r_tv_p     = doc["tv_p"].as<float>();
    if (doc.containsKey("fridge_p")) r_fridge_p = doc["fridge_p"].as<float>();
    if (doc.containsKey("ac_p"))     r_ac_p     = doc["ac_p"].as<float>();
    saveSettings();
  }
}

void pushTelemetryAndPollCommands() {
  if (WiFi.status() != WL_CONNECTED) return;

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String telUrl = String(SERVER_URL) + "/api/telemetry";
  http.begin(client, telUrl);
  http.addHeader("Content-Type", "application/json");

  StaticJsonDocument<512> doc;
  doc["v"]         = isnan(v)  ? 0 : v;
  doc["i"]         = isnan(i)  ? 0 : i;
  doc["p"]         = isnan(p)  ? 0 : p;
  doc["e"]         = isnan(e)  ? 0 : e;
  doc["f"]         = isnan(f)  ? 0 : f;
  doc["pf"]        = isnan(pf) ? 0 : pf;
  doc["trip"]      = isTripped;
  doc["limit"]     = highLimit;
  doc["low_limit"] = lowLimit;
  doc["low_alert"] = isLowCurrentAlert;
  doc["relay"]     = masterRelayOn && !isTripped;
  doc["daily_kwh"] = (!isnan(e) && e >= dailyStartEnergy) ? (e - dailyStartEnergy) : 0.0;
  doc["s_bulb"]    = s_bulb;
  doc["s_fan"]     = s_fan;
  doc["s_tv"]      = s_tv;
  doc["s_fridge"]  = s_fridge;
  doc["s_ac"]      = s_ac;
  doc["r_bulb_i"]   = r_bulb_i;
  doc["r_fan_p"]    = r_fan_p;
  doc["r_tv_p"]     = r_tv_p;
  doc["r_fridge_p"] = r_fridge_p;
  doc["r_ac_p"]     = r_ac_p;

  String json;
  serializeJson(doc, json);
  int code = http.POST(json);
  http.end();
  Serial.printf("[POST] /api/telemetry -> HTTP %d\n", code);

  HTTPClient httpCmd;
  String cmdUrl = String(SERVER_URL) + "/api/commands";
  httpCmd.begin(client, cmdUrl);
  int cmdCode = httpCmd.GET();
  if (cmdCode == 200) {
    String resp = httpCmd.getString();
    StaticJsonDocument<1024> cmdDoc;
    if (!deserializeJson(cmdDoc, resp)) {
      JsonArray arr = cmdDoc["commands"].as<JsonArray>();
      for (JsonObject cmd : arr) {
        executeCommand(cmd);
      }
    }
  }
  httpCmd.end();
}

void setup() {
  Serial.begin(115200);
  sim800.begin(9600, SERIAL_8N1, SIM800_RX_PIN, SIM800_TX_PIN);

  pinMode(SSR_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_PIN, OUTPUT);
  applyRelayOutput();
  loadSettings();

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Connecting to Wi-Fi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWi-Fi Connected! IP: " + WiFi.localIP().toString());

  delay(2000);
  sim800.println("AT");
  delay(300);
  sim800.println("AT+CMGF=1");
}

void loop() {
  unsigned long now = millis();

  if (now - lastReadMs >= 1000) {
    lastReadMs = now;
    v  = pzem.voltage();
    i  = pzem.current();
    p  = pzem.power();
    e  = pzem.energy();
    f  = pzem.frequency();
    pf = pzem.pf();

    if (!isnan(e) && dailyStartEnergy == 0.0 && e > 0.0) {
      dailyStartEnergy = e;
      prefs.putFloat("dailyBase", dailyStartEnergy);
    }

    if (!isnan(i) && i > highLimit && !isTripped) {
      isTripped = true;
      masterRelayOn = false;
      applyRelayOutput();
      if (!highSmsSent) {
        highSmsSent = true;
        sendSMS("ALERT: Overload Trip! Current " + String(i, 2) + "A > " + String(highLimit, 1) + "A. SSR OFF.");
      }
    }

    bool anyLoadExpected = s_bulb || s_fan || s_tv || s_fridge || s_ac;
    if (!isTripped && masterRelayOn && anyLoadExpected && !isnan(i) && i < lowLimit) {
      if (lowStartMs == 0) lowStartMs = now;
      if (now - lowStartMs >= 5000 && !isLowCurrentAlert) {
        isLowCurrentAlert = true;
        applyRelayOutput();
        if (!lowSmsSent) {
          lowSmsSent = true;
          sendSMS("WARNING: Low Current (" + String(i, 2) + "A). Check circuit/appliance.");
        }
      }
    } else {
      lowStartMs = 0;
    }
  }

  // Sync with https://smartmeterkucet.netlify.app every 4 seconds
  if (now - lastSyncMs >= 4000) {
    lastSyncMs = now;
    pushTelemetryAndPollCommands();
  }
}
