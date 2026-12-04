/*
 * NHOM9 - SMART SHELF / 3 INDEPENDENT SHELVES, ONE ESP32 / ONE WOKWI PROJECT
 * Based on the user's Enhanced SV3 firmware (HX711, RGB, LCD, TARE, MQTT, ACK, LWT).
 * One ESP32 + three HX711 50kg + three RGB LEDs + three TARE buttons + one rotating LCD.
 * Each shelf has independent sensor state, alert mute timer, TARE, topic, and ACK.
 * IMPORTANT: Set ALL THREE HX711 sliders to 0kg before first boot/calibration.
 * Demo broker: broker.hivemq.com:1883 (public; no authorization!).
 */
#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <HX711.h>
#include <LiquidCrystal_I2C.h>
#include <Preferences.h>
#include <math.h>

const char *WIFI_SSID = "Wokwi-GUEST";
const char *WIFI_PASSWORD = "";
const char *MQTT_HOST = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;

const int SHELF_COUNT = 3;
const int GRAMS_PER_ITEM = 330;
const int CAPACITY = 20;
const int MIN_QTY = 3;
const int TOLERANCE_G = 50;
const float CALIBRATION_FACTOR = 0.42f; // Specific to original Wokwi 50kg model.
const float ZERO_DISPLAY_BAND_G = 15.0f;
const float TARE_SAFE_BAND_G = 30.0f;

const uint32_t SAMPLE_INTERVAL_MS = 2500;
const uint32_t WIFI_RETRY_MS = 10000;
const uint32_t MQTT_RETRY_MS = 5000;
const uint32_t MUTE_INTERVAL_MS = 10000;
const uint32_t LCD_ROTATE_MS = 3500;
const uint32_t BUTTON_DEBOUNCE_MS = 50;

const uint8_t HX_DOUT[SHELF_COUNT] = {4, 32, 34};
const uint8_t HX_SCK[SHELF_COUNT] = {5, 33, 25};
const uint8_t RGB_R[SHELF_COUNT] = {18, 26, 16};
const uint8_t RGB_G[SHELF_COUNT] = {19, 14, 17};
const uint8_t RGB_B[SHELF_COUNT] = {23, 13, 2};
// GPIO35 and GPIO36 are INPUT_ONLY: external 10K pull-up resistors in diagram.json.
const uint8_t TARE_BUTTON[SHELF_COUNT] = {27, 35, 36};

const char *DEVICE_IDS[SHELF_COUNT] = {
    "SHELF_01_NHOM9", "SHELF_02_NHOM9", "SHELF_03_NHOM9"};
const char *TOPIC_TELEMETRY[SHELF_COUNT] = {
    "smartretail/shelves/nhom9_demo/telemetry",
    "smartretail/shelves/shelf_02/telemetry",
    "smartretail/shelves/shelf_03/telemetry"};
const char *TOPIC_COMMANDS[SHELF_COUNT] = {
    "smartretail/shelves/nhom9_demo/commands",
    "smartretail/shelves/shelf_02/commands",
    "smartretail/shelves/shelf_03/commands"};
const char *TOPIC_STATUS[SHELF_COUNT] = {
    "smartretail/shelves/nhom9_demo/status",
    "smartretail/shelves/shelf_02/status",
    "smartretail/shelves/shelf_03/status"};
const char *TOPIC_ACK[SHELF_COUNT] = {
    "smartretail/shelves/nhom9_demo/ack",
    "smartretail/shelves/shelf_02/ack",
    "smartretail/shelves/shelf_03/ack"};
const char *STORAGE_NS[SHELF_COUNT] = {"nhom9_s1", "nhom9_s2", "nhom9_s3"};

WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
HX711 scales[SHELF_COUNT];
LiquidCrystal_I2C lcd(0x27, 16, 2);

struct ShelfState
{
    int weightG = 0;
    int qty = 0;
    bool sensorOk = false;
    bool haveSample = false;
    bool pendingFirstTare = false;
    bool ledMuted = false;
    uint32_t mutedAt = 0;
    const char *alert = "WAITING";
    const char *led = "BLUE";
    bool buttonRaw = HIGH;
    bool buttonStable = HIGH;
    uint32_t buttonChangedAt = 0;
};
ShelfState shelf[SHELF_COUNT];
uint32_t lastSampleAt = 0;
uint32_t lastWifiAttemptAt = 0;
uint32_t lastMqttAttemptAt = 0;
uint32_t lastLcdAt = 0;
uint8_t lcdShelf = 0;

void lcdLine(uint8_t row, String txt)
{
    if (txt.length() > 16)
        txt = txt.substring(0, 16);
    while (txt.length() < 16)
        txt += ' ';
    lcd.setCursor(0, row);
    lcd.print(txt);
}

void setShelfLed(int i, bool red, bool green, bool blue, const char *label)
{
    digitalWrite(RGB_R[i], red ? HIGH : LOW);
    digitalWrite(RGB_G[i], green ? HIGH : LOW);
    digitalWrite(RGB_B[i], blue ? HIGH : LOW);
    shelf[i].led = label;
}

void renderShelfLed(int i)
{
    const ShelfState &s = shelf[i];
    if (s.ledMuted)
    {
        setShelfLed(i, false, false, false, "OFF");
    }
    else if (strcmp(s.alert, "WAITING") == 0)
    {
        setShelfLed(i, false, false, true, "BLUE");
    }
    else if (strcmp(s.alert, "OK") == 0)
    {
        setShelfLed(i, false, true, false, "GREEN");
    }
    else if (strcmp(s.alert, "LOW_STOCK") == 0)
    {
        setShelfLed(i, true, false, false, "RED");
    }
    else
    {
        setShelfLed(i, true, true, false, "YELLOW");
    }
}

// Median of 3 individual readings to reject random spikes.
float readMedian(int i)
{
    float a = scales[i].get_units(1);
    float b = scales[i].get_units(1);
    float c = scales[i].get_units(1);
    if (a > b)
    {
        const float tmp = a;
        a = b;
        b = tmp;
    }
    if (b > c)
    {
        const float tmp = b;
        b = c;
        c = tmp;
    }
    if (a > b)
    {
        const float tmp = a;
        a = b;
        b = tmp;
    }
    return b;
}

void publishAck(int i, const char *command, const char *result, const char *source)
{
    StaticJsonDocument<256> doc;
    doc["device_id"] = DEVICE_IDS[i];
    doc["command"] = command;
    doc["result"] = result;
    doc["source"] = source;
    doc["led_state"] = shelf[i].led;
    doc["uptime_ms"] = millis();
    char buffer[320];
    serializeJson(doc, buffer, sizeof(buffer));
    if (mqtt.connected())
        mqtt.publish(TOPIC_ACK[i], buffer, false);
    Serial.printf("[KE%02d][ACK] %s\n", i + 1, buffer);
}

void saveOffset(int i)
{
    Preferences prefs;
    prefs.begin(STORAGE_NS[i], false);
    prefs.putLong("offset", scales[i].get_offset());
    prefs.end();
}

const char *doTare(int i)
{
    if (!scales[i].is_ready())
        return "DENIED_SENSOR";
    if (!shelf[i].haveSample)
        return "DENIED_WAIT_FIRST_SAMPLE";
    const float weight = readMedian(i);
    if (fabsf(weight) > TARE_SAFE_BAND_G)
        return "DENIED_NOT_EMPTY";
    scales[i].tare(10);
    saveOffset(i);
    shelf[i].weightG = 0;
    shelf[i].qty = 0;
    shelf[i].haveSample = false; // next sampling cycle will validate zero
    Serial.printf("[KE%02d][TARE] SUCCESS\n", i + 1);
    return "SUCCESS";
}

void onMqttMessage(char *topic, byte *bytes, unsigned int length)
{
    int index = -1;
    for (int i = 0; i < SHELF_COUNT; i++)
    {
        if (strcmp(topic, TOPIC_COMMANDS[i]) == 0)
        {
            index = i;
            break;
        }
    }
    if (index < 0)
        return;
    StaticJsonDocument<192> doc;
    DeserializationError err = deserializeJson(doc, bytes, length);
    if (err)
    {
        Serial.printf("[KE%02d] Invalid MQTT command JSON\n", index + 1);
        return;
    }
    const char *cmd = doc["command"] | "";
    if (strcmp(cmd, "RESET_ALERT") == 0)
    {
        shelf[index].ledMuted = true;
        shelf[index].mutedAt = millis();
        renderShelfLed(index);
        publishAck(index, "RESET_ALERT", "SUCCESS", "MQTT");
        Serial.printf("[KE%02d][RESET] LED off for 10 simulated seconds\n", index + 1);
    }
    else if (strcmp(cmd, "TARE") == 0)
    {
        publishAck(index, "TARE", doTare(index), "MQTT");
    }
    else
    {
        publishAck(index, "UNKNOWN", "DENIED_UNKNOWN_COMMAND", "MQTT");
    }
}

void serviceButtons(uint32_t now)
{
    for (int i = 0; i < SHELF_COUNT; i++)
    {
        const bool current = digitalRead(TARE_BUTTON[i]);
        if (current != shelf[i].buttonRaw)
        {
            shelf[i].buttonRaw = current;
            shelf[i].buttonChangedAt = now;
        }
        if (now - shelf[i].buttonChangedAt >= BUTTON_DEBOUNCE_MS && current != shelf[i].buttonStable)
        {
            shelf[i].buttonStable = current;
            if (current == LOW)
            {
                publishAck(i, "TARE", doTare(i), "BUTTON");
            }
        }
    }
}

void publishTelemetry(int i)
{
    StaticJsonDocument<384> doc;
    doc["device_id"] = DEVICE_IDS[i];
    doc["weight_g"] = shelf[i].weightG;
    doc["quantity"] = shelf[i].qty;
    doc["alert_status"] = shelf[i].alert;
    doc["sensor_ok"] = shelf[i].sensorOk;
    doc["led_state"] = shelf[i].led;
    doc["led_muted"] = shelf[i].ledMuted;
    doc["uptime_ms"] = millis();
    char buffer[420];
    serializeJson(doc, buffer, sizeof(buffer));
    if (mqtt.connected())
    {
        const bool ok = mqtt.publish(TOPIC_TELEMETRY[i], buffer, false);
        Serial.printf("[KE%02d] TELEMETRY %s %s\n", i + 1, ok ? "SENT" : "FAILED", buffer);
    }
    else
    {
        Serial.printf("[KE%02d] MQTT_OFFLINE %s\n", i + 1, buffer);
    }
}

void sampleShelf(int i)
{
    if (!scales[i].is_ready())
    {
        shelf[i].sensorOk = false;
        shelf[i].alert = "SENSOR_ERROR";
        shelf[i].haveSample = false;
        renderShelfLed(i);
        publishTelemetry(i);
        return;
    }
    // Delayed first calibration: HX711 is sometimes not ready during setup().
    if (shelf[i].pendingFirstTare)
    {
        scales[i].tare(10);
        saveOffset(i);
        shelf[i].pendingFirstTare = false;
        Serial.printf("[KE%02d] First TARE saved at empty platform\n", i + 1);
    }
    shelf[i].sensorOk = true;
    float weight = readMedian(i);
    shelf[i].haveSample = true;
    if (fabsf(weight) <= ZERO_DISPLAY_BAND_G)
        weight = 0;
    const int weightG = (int)roundf(weight);
    int qty = (int)roundf((float)weightG / GRAMS_PER_ITEM);
    if (qty < 0)
        qty = 0;
    shelf[i].weightG = weightG;
    shelf[i].qty = qty;
    const int diff = abs(weightG - qty * GRAMS_PER_ITEM);
    if (weightG < 0 || qty > CAPACITY || (weightG > 0 && diff > TOLERANCE_G))
    {
        shelf[i].alert = "ERR:OBJECT";
    }
    else if (qty < MIN_QTY)
    {
        shelf[i].alert = "LOW_STOCK";
    }
    else
    {
        shelf[i].alert = "OK";
    }
    renderShelfLed(i);
    publishTelemetry(i);
}

void rotateLCD(uint32_t now)
{
    if (now - lastLcdAt < LCD_ROTATE_MS)
        return;
    lastLcdAt = now;
    const int i = lcdShelf;
    const ShelfState &s = shelf[i];
    lcdLine(0, String("NHOM9 KE 0") + String(i + 1) + " " + String(s.weightG) + "g");
    String shortStatus = "WAIT";
    if (strcmp(s.alert, "OK") == 0)
        shortStatus = "OK";
    else if (strcmp(s.alert, "LOW_STOCK") == 0)
        shortStatus = "LOW";
    else if (strcmp(s.alert, "ERR:OBJECT") == 0)
        shortStatus = "OBJECT";
    else if (strcmp(s.alert, "SENSOR_ERROR") == 0)
        shortStatus = "SENSOR";
    lcdLine(1, String("SL:") + String(s.qty) + " " + shortStatus + (s.ledMuted ? " MUTE" : ""));
    lcdShelf = (lcdShelf + 1) % SHELF_COUNT;
}

void serviceNetwork(uint32_t now)
{
    if (WiFi.status() != WL_CONNECTED)
    {
        if ((uint32_t)(now - lastWifiAttemptAt) >= WIFI_RETRY_MS)
        {
            lastWifiAttemptAt = now;
            WiFi.disconnect();
            WiFi.begin(WIFI_SSID, WIFI_PASSWORD, 6);
            Serial.println("[WiFi] Reconnecting...");
        }
        return;
    }
    if (mqtt.connected())
    {
        mqtt.loop();
        return;
    }
    if ((uint32_t)(now - lastMqttAttemptAt) < MQTT_RETRY_MS)
        return;
    lastMqttAttemptAt = now;
    // One MQTT client for the entire 3-shelf hub, not 3 separate clients.
    String clientId = String("NHOM9-HUB-") + String((uint32_t)ESP.getEfuseMac(), HEX);
    // One MQTT connection = one LWT only (shelf 01); 02/03 use the Dashboard's stale-data timeout.
    if (mqtt.connect(clientId.c_str(), TOPIC_STATUS[0], 1, true, "OFFLINE"))
    {
        for (int i = 0; i < SHELF_COUNT; i++)
        {
            mqtt.subscribe(TOPIC_COMMANDS[i], 0);
            mqtt.publish(TOPIC_STATUS[i], "ONLINE", true);
            Serial.printf("[MQTT] KE%02d ONLINE, command topic=%s\n", i + 1, TOPIC_COMMANDS[i]);
        }
    }
    else
    {
        Serial.printf("[MQTT] Connection failed rc=%d\n", mqtt.state());
    }
}

void setup()
{
    Serial.begin(115200);
    // ===== RESET CALIBRATION ALL SHELVES =====
    Preferences resetPrefs;

    const char *resetNamespaces[] = {
        "nhom9_s1",
        "nhom9_s2",
        "nhom9_s3"};

    for (int i = 0; i < 3; i++)
    {
        if (resetPrefs.begin(resetNamespaces[i], false))
        {
            bool cleared = resetPrefs.clear();
            resetPrefs.end();

            Serial.printf(
                "[CALIBRATION] KE%02d: %s\n",
                i + 1,
                cleared ? "CLEARED" : "FAILED");
        }
    }
    // ===== END RESET CALIBRATION =====
    lcd.init();
    lcd.backlight();
    lcdLine(0, "NHOM9 SMARTSHELF");
    lcdLine(1, "3 KE - 1 ESP32");
    for (int i = 0; i < SHELF_COUNT; i++)
    {
        pinMode(RGB_R[i], OUTPUT);
        pinMode(RGB_G[i], OUTPUT);
        pinMode(RGB_B[i], OUTPUT);
        // GPIO35 and GPIO36 have external pull-ups in diagram.json.
        pinMode(TARE_BUTTON[i], i == 0 ? INPUT_PULLUP : INPUT);
        setShelfLed(i, false, false, true, "BLUE");
        scales[i].begin(HX_DOUT[i], HX_SCK[i]);
        scales[i].set_scale(CALIBRATION_FACTOR);
        Preferences prefs;
        prefs.begin(STORAGE_NS[i], false);
        if (false && prefs.isKey("offset"))
        {
            scales[i].set_offset(prefs.getLong("offset", 0));
            Serial.printf("[KE%02d] Saved HX711 offset loaded\n", i + 1);
        }
        else
        {
            shelf[i].pendingFirstTare = true;
            Serial.printf("[KE%02d] Awaiting first TARE; keep load at 0kg\n", i + 1);
        }
        prefs.end();
    }
    mqtt.setServer(MQTT_HOST, MQTT_PORT);
    mqtt.setCallback(onMqttMessage);
    mqtt.setKeepAlive(20);
    mqtt.setSocketTimeout(2);
    mqtt.setBufferSize(512);
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD, 6);
    lastWifiAttemptAt = millis();
    lastMqttAttemptAt = millis() - MQTT_RETRY_MS;
    lastLcdAt = millis() - LCD_ROTATE_MS;
    lastSampleAt = millis() - SAMPLE_INTERVAL_MS;
    Serial.println("[NHOM9] ONE WOKWI / ONE ESP32 / THREE SHELVES");
    Serial.println("[NHOM9] RESET_ALERT and TARE are routed independently by MQTT topic");
}

void loop()
{
    uint32_t now = millis();
    serviceNetwork(now);
    serviceButtons(now);
    // Cập nhật thời gian sau khi xử lý lệnh MQTT
    now = millis();
    for (int i = 0; i < SHELF_COUNT; i++)
    {
        if (shelf[i].ledMuted && (uint32_t)(now - shelf[i].mutedAt) >= MUTE_INTERVAL_MS)
        {
            shelf[i].ledMuted = false;
            renderShelfLed(i);
            Serial.printf("[KE%02d] RESET window elapsed; LED restored\n", i + 1);
        }
    }
    if ((uint32_t)(now - lastSampleAt) >= SAMPLE_INTERVAL_MS)
    {
        lastSampleAt = now;
        for (int i = 0; i < SHELF_COUNT; i++)
        {
            sampleShelf(i);
            // Feed MQTT between sensors to reduce delays.
            if (mqtt.connected())
                mqtt.loop();
        }
    }
    rotateLCD(millis());
    delay(5);
}
