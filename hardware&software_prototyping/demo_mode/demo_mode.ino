
#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Adafruit_BMP280.h>
#include <Adafruit_NeoPixel.h>
#include <math.h>

#include "wifi_secrets.h"

// =====================================================
// Pin definitions
// =====================================================

#define TEC_IN1_PIN 8
#define TEC_IN2_PIN 7
#define FAN_PIN 10

#define NTC_PIN 1

#define WS2812_PIN 3
#define WS2812_COUNT 1

#define BUZZER_PIN 13

#define ENCODER_CLK 4
#define ENCODER_DT 5
#define ENCODER_SW 6

#define I2C_SDA_PIN 12
#define I2C_SCL_PIN 11

// =====================================================
// NTC parameters
// =====================================================

const float R_FIXED = 10000.0;
const float R0 = 10000.0;
const float T0 = 298.15;
const float BETA = 3950.0;
const float NTC_OFFSET = 5.0;

// =====================================================
// PID parameters
// =====================================================

float Kp = 30.0;
float Ki = 0.15;
float Kd = 10.0;

const float DEADBAND = 0.3;

const int PWM_FREQUENCY = 1000;
const int PWM_RESOLUTION = 8;

// =====================================================
// Timing
// =====================================================

const unsigned long TEMP_INTERVAL = 1000;
const unsigned long SENSOR_INTERVAL = 2000;

const unsigned long FAN_COOLDOWN = 300000;
const unsigned long REVERSE_DELAY = 1000;

const unsigned long WEATHER_INTERVAL = 600000;
const unsigned long WEATHER_RETRY_INTERVAL = 60000;
const unsigned long WIFI_RETRY_INTERVAL = 15000;

const unsigned long ALARM_DELAY = 60000;
const unsigned long LED_DURATION = 60000;

const unsigned long DEBOUNCE_TIME = 50;
const unsigned long ENCODER_LOCKOUT = 400;

const unsigned long BEEP_ON_TIME = 100;
const unsigned long BEEP_OFF_TIME = 100;

const int BUZZER_FREQUENCY = 2500;

// =====================================================
// Weather location: London
// =====================================================

const float WEATHER_LATITUDE = 51.5074;
const float WEATHER_LONGITUDE = -0.1278;

// =====================================================
// Objects
// =====================================================

Adafruit_BMP280 bmp;

Adafruit_NeoPixel pixel(
  WS2812_COUNT,
  WS2812_PIN,
  NEO_GRB + NEO_KHZ800
);

// =====================================================
// System variables
// =====================================================

float currentTemp = 0.0;
float targetTemp = 20.0;

float indoorTemp = NAN;
float outdoorTemp = NAN;
float indoorPressure = NAN;

bool bmpAvailable = false;
bool outdoorValid = false;

bool systemRunning = false;
bool alarmOn = false;
bool beepOn = false;

bool fanCooldownActive = false;

unsigned long cycleStartTime = 0;
unsigned long beepTimer = 0;

unsigned long lastTempRead = 0;
unsigned long lastSensorRead = 0;
unsigned long lastWeatherFetch = 0;
unsigned long lastWifiAttempt = 0;

unsigned long fanCooldownStart = 0;
unsigned long reverseStartTime = 0;
unsigned long lastEncoderAction = 0;
unsigned long lastEncoderEdgeTime = 0;

float integral = 0.0;
float previousError = 0.0;

unsigned long lastPIDTime = 0;

bool lastRawButton = HIGH;
bool stableButton = HIGH;
unsigned long debounceTimer = 0;

int lastEncoderCLK = HIGH;

enum Direction {
  OFF,
  HEATING,
  COOLING
};

Direction currentDirection = OFF;
Direction requestedDirection = OFF;

// =====================================================
// Read NTC temperature
// =====================================================

bool readNTC(float &temperature) {
  const int samples = 16;
  uint32_t totalMv = 0;

  for (int i = 0; i < samples; i++) {
    totalMv += analogReadMilliVolts(NTC_PIN);
  }

  float voltage = (totalMv / (float)samples) / 1000.0;

  if (voltage <= 0.005 || voltage >= 3.295) {
    return false;
  }

  float resistance =
    R_FIXED * voltage / (3.3 - voltage);

  float temperatureK =
    1.0 / (
      1.0 / T0 +
      log(resistance / R0) / BETA
    );

  temperature = temperatureK - 273.15;

  return isfinite(temperature);
}

// =====================================================
// Stop TEC
// =====================================================

void stopTEC() {
  bool wasRunning = (currentDirection != OFF);

  ledcWrite(TEC_IN1_PIN, 0);
  ledcWrite(TEC_IN2_PIN, 0);

  digitalWrite(TEC_IN1_PIN, LOW);
  digitalWrite(TEC_IN2_PIN, LOW);

  currentDirection = OFF;

  integral = 0.0;
  previousError = 0.0;

  if (wasRunning) {
    fanCooldownActive = true;
    fanCooldownStart = millis();
  }
}

// =====================================================
// Fan control
// =====================================================

void startFan() {
  digitalWrite(FAN_PIN, HIGH);
  fanCooldownActive = false;
}

void handleFanCooldown() {
  if (
    fanCooldownActive &&
    millis() - fanCooldownStart >= FAN_COOLDOWN
  ) {
    digitalWrite(FAN_PIN, LOW);
    fanCooldownActive = false;

    Serial.println("Fan OFF");
  }
}

// =====================================================
// TEC output
// =====================================================

void runTEC(Direction direction, int pwm) {
  pwm = constrain(pwm, 0, 255);

  if (direction == HEATING) {
    ledcWrite(TEC_IN2_PIN, 0);
    digitalWrite(TEC_IN2_PIN, LOW);

    ledcWrite(TEC_IN1_PIN, pwm);
  }
  else if (direction == COOLING) {
    ledcWrite(TEC_IN1_PIN, 0);
    digitalWrite(TEC_IN1_PIN, LOW);

    ledcWrite(TEC_IN2_PIN, pwm);
  }

  currentDirection = direction;
  startFan();
}

// =====================================================
// Start a new operating cycle
// =====================================================

void startSystemCycle() {
  systemRunning = true;
  alarmOn = false;
  beepOn = false;

  ledcWriteTone(BUZZER_PIN, 0);

  cycleStartTime = millis();

  integral = 0.0;
  previousError = 0.0;

  lastPIDTime = millis();
  reverseStartTime = millis() - REVERSE_DELAY;

  requestedDirection = OFF;

  if (outdoorValid) {
    targetTemp = outdoorTemp;
  }

  Serial.println("System WOKEN UP");
  Serial.println("NTC control started.");
  Serial.println("LED active for 1 minute.");
}

// =====================================================
// Stop cycle after alarm acknowledgement
// =====================================================

void stopSystemCycle() {
  alarmOn = false;
  beepOn = false;

  ledcWriteTone(BUZZER_PIN, 0);

  systemRunning = false;
  requestedDirection = OFF;

  stopTEC();

  // Preserve the fan cooldown if the fan is already running
  if (
    digitalRead(FAN_PIN) == HIGH &&
    !fanCooldownActive
  ) {
    fanCooldownActive = true;
    fanCooldownStart = millis();
  }

  pixel.clear();
  pixel.show();

  Serial.println("Alarm OFF");
  Serial.println("TEC OFF");
  Serial.println("Fan cooldown: 5 minutes.");
  Serial.println("System in standby.");
}

// =====================================================
// Encoder rotation detection
// =====================================================


void handleEncoderRotation() {
  int clk = digitalRead(ENCODER_CLK);
  unsigned long now = millis();

  if (lastEncoderCLK == HIGH && clk == LOW) {

    if (now - lastEncoderAction >= 5) {
      lastEncoderAction = now;

      bool newRotation =
        (now - lastEncoderEdgeTime >= 500);

      lastEncoderEdgeTime = now;

      if (alarmOn) {
        stopSystemCycle();
      }
      else if (!systemRunning && newRotation) {
        startSystemCycle();
      }
    }
  }

  lastEncoderCLK = clk;
}

// =====================================================
// Alarm timer
// =====================================================

void handleAlarm() {
  unsigned long now = millis();

  // Start alarm 1 minute after the operating cycle begins
  if (
    systemRunning &&
    !alarmOn &&
    now - cycleStartTime >= ALARM_DELAY
  ) {
    alarmOn = true;
    beepOn = true;
    beepTimer = now;

    ledcWriteTone(BUZZER_PIN, BUZZER_FREQUENCY);

    Serial.println("ALARM ON");
    Serial.println("Rotate encoder to stop alarm and TEC.");
  }

  // Non-blocking buzzer pattern
  if (alarmOn) {
    unsigned long interval =
      beepOn ? BEEP_ON_TIME : BEEP_OFF_TIME;

    if (now - beepTimer >= interval) {
      beepTimer = now;
      beepOn = !beepOn;

      ledcWriteTone(
        BUZZER_PIN,
        beepOn ? BUZZER_FREQUENCY : 0
      );
    }
  }
}

// =====================================================
// PID control
// =====================================================

void controlTEC() {
  if (!systemRunning || !outdoorValid) return;

  float error = targetTemp - currentTemp;

  if (fabs(error) <= DEADBAND) {
    requestedDirection = OFF;
    stopTEC();
    return;
  }

  Direction newDirection =
    (error > 0) ? HEATING : COOLING;

  float absError = fabs(error);

  unsigned long now = millis();

  float dt = (now - lastPIDTime) / 1000.0;

  if (dt <= 0.0) {
    dt = 1.0;
  }

  integral += absError * dt;
  integral = constrain(integral, 0.0, 100.0);

  float derivative =
    (absError - previousError) / dt;

  float output =
    Kp * absError +
    Ki * integral +
    Kd * derivative;

  int pwm = constrain((int)output, 0, 255);

  previousError = absError;
  lastPIDTime = now;

  // Stop before changing direction
  if (
    currentDirection != OFF &&
    currentDirection != newDirection
  ) {
    stopTEC();

    requestedDirection = newDirection;
    reverseStartTime = now;

    return;
  }

  // Wait before reversing direction
  if (
    currentDirection == OFF &&
    now - reverseStartTime < REVERSE_DELAY
  ) {
    requestedDirection = newDirection;
    return;
  }

  requestedDirection = newDirection;

  runTEC(newDirection, pwm);
}

// =====================================================
// BMP280 indoor sensor
// =====================================================

void initIndoorSensor() {
  Wire.begin(
    I2C_SDA_PIN,
    I2C_SCL_PIN,
    100000
  );

  if (bmp.begin(0x76)) {
    bmpAvailable = true;
  }
  else if (bmp.begin(0x77)) {
    bmpAvailable = true;
  }
  else {
    bmpAvailable = false;
  }

  if (bmpAvailable) {
    bmp.setSampling(
      Adafruit_BMP280::MODE_NORMAL,
      Adafruit_BMP280::SAMPLING_X2,
      Adafruit_BMP280::SAMPLING_X16,
      Adafruit_BMP280::FILTER_X16,
      Adafruit_BMP280::STANDBY_MS_500
    );

    Serial.println("BMP280 detected.");
  }
  else {
    Serial.println("BMP280 not detected!");
  }
}

void readIndoorSensor() {
  if (!bmpAvailable) return;

  indoorTemp = bmp.readTemperature();
  indoorPressure = bmp.readPressure() / 100.0;

  if (
    !isfinite(indoorTemp) ||
    !isfinite(indoorPressure)
  ) {
    indoorTemp = NAN;
    indoorPressure = NAN;
  }
}

// =====================================================
// WiFi connection
// =====================================================

// =====================================================
// WiFi connection with backup
// =====================================================

int currentWiFi = 0;

bool tryWiFi(const char* ssid, const char* password) {

  WiFi.disconnect();
  delay(500);

  Serial.print("Connecting to: ");
  Serial.println(ssid);

  WiFi.begin(ssid, password);

  unsigned long startTime = millis();

  while (
    WiFi.status() != WL_CONNECTED &&
    millis() - startTime < 15000
  ) {
    delay(300);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {

    Serial.println();
    Serial.println("WiFi connected!");

    Serial.print("Connected SSID: ");
    Serial.println(WiFi.SSID());

    Serial.print("IP address: ");
    Serial.println(WiFi.localIP());

    return true;
  }

  Serial.println();
  Serial.println("Connection failed.");

  return false;
}


void connectWiFi() {

  WiFi.mode(WIFI_STA);

  // Try primary WiFi first
  if (tryWiFi(WIFI_SSID, WIFI_PASSWORD)) {
    currentWiFi = 1;
  }

  // Try backup WiFi
  else if (tryWiFi(WIFI_SSID_2, WIFI_PASSWORD_2)) {
    currentWiFi = 2;
  }

  else {
    currentWiFi = 0;
    Serial.println("All WiFi connections failed.");
  }

  lastWifiAttempt = millis();
}


void maintainWiFi() {

  if (WiFi.status() == WL_CONNECTED) return;

  if (
    millis() - lastWifiAttempt >= WIFI_RETRY_INTERVAL
  ) {

    lastWifiAttempt = millis();

    Serial.println("WiFi disconnected. Reconnecting...");

    // Try the other WiFi first
    if (currentWiFi == 1) {

      if (tryWiFi(WIFI_SSID_2, WIFI_PASSWORD_2)) {
        currentWiFi = 2;
      }
      else if (tryWiFi(WIFI_SSID, WIFI_PASSWORD)) {
        currentWiFi = 1;
      }

    }

    else {

      if (tryWiFi(WIFI_SSID, WIFI_PASSWORD)) {
        currentWiFi = 1;
      }
      else if (tryWiFi(WIFI_SSID_2, WIFI_PASSWORD_2)) {
        currentWiFi = 2;
      }

    }

  }
}


// =====================================================
// Outdoor weather API
// =====================================================

bool fetchOutdoorTemperature() {
  if (WiFi.status() != WL_CONNECTED) {
    return false;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;

  String url =
    "https://api.open-meteo.com/v1/forecast"
    "?latitude=51.5074"
    "&longitude=-0.1278"
    "&current=temperature_2m"
    "&temperature_unit=celsius"
    "&timezone=Europe%2FLondon";

  http.setTimeout(10000);

  if (!http.begin(client, url)) {
    return false;
  }

  int httpCode = http.GET();

  if (httpCode != HTTP_CODE_OK) {
    Serial.print("Weather HTTP error: ");
    Serial.println(httpCode);

    http.end();
    return false;
  }

  String payload = http.getString();
  http.end();

  StaticJsonDocument<512> doc;

  DeserializationError error =
    deserializeJson(doc, payload);

  if (error) {
    Serial.println("Weather JSON parsing failed.");
    return false;
  }

  if (doc["current"]["temperature_2m"].isNull()) {
    return false;
  }

  float newTemperature =
    doc["current"]["temperature_2m"].as<float>();

  if (
    !isfinite(newTemperature) ||
    newTemperature < -60.0 ||
    newTemperature > 60.0
  ) {
    return false;
  }

  outdoorTemp = newTemperature;
  outdoorValid = true;

  // Automatically follow outdoor temperature
  targetTemp = outdoorTemp;

  Serial.print("Outdoor temperature: ");
  Serial.print(outdoorTemp, 1);
  Serial.println(" C");

  return true;
}

void handleWeatherUpdate() {
  if (WiFi.status() != WL_CONNECTED) return;

  unsigned long interval =
    outdoorValid
      ? WEATHER_INTERVAL
      : WEATHER_RETRY_INTERVAL;

  if (millis() - lastWeatherFetch >= interval) {
    lastWeatherFetch = millis();
    fetchOutdoorTemperature();
  }
}

// =====================================================
// WS2812 temperature difference
// =====================================================

void updateTemperatureLED() {
  unsigned long now = millis();

  // LED only works during the first minute of each cycle
  if (
    !systemRunning ||
    now - cycleStartTime >= LED_DURATION ||
    !isfinite(indoorTemp) ||
    !outdoorValid
  ) {
    pixel.setPixelColor(0, 0, 0, 0);
    pixel.show();
    return;
  }

  float difference = fabs(indoorTemp - outdoorTemp);

  // Select colour according to temperature difference
  uint8_t red, green, blue;

  if (difference < 1.0) {
    red = 255;
    green = 180;
    blue = 40;
  }
  else if (difference < 3.0) {
    red = 255;
    green = 100;
    blue = 0;
  }
  else if (difference < 5.0) {
    red = 255;
    green = 40;
    blue = 0;
  }
  else if (difference < 8.0) {
    red = 255;
    green = 0;
    blue = 0;
  }
  else {
    red = 180;
    green = 0;
    blue = 255;
  }

  // Slow breathing: 6 seconds per cycle
  float phase = (micros() % 6000000UL) / 6000000.0;

  float wave =
    (1.0 - cos(phase * 2.0 * PI)) / 2.0;

  float smoothWave = pow(wave, 1.5);

  // Comfortable brightness range
  int brightness = 5 + smoothWave * 100;

  red = red * brightness / 255;
  green = green * brightness / 255;
  blue = blue * brightness / 255;

  pixel.setPixelColor(
    0,
    pixel.Color(red, green, blue)
  );

  pixel.show();
}

// =====================================================
// Independent LED animation task
// =====================================================

void ledBreathingTask(void *parameter) {
  while (true) {
    updateTemperatureLED();
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// =====================================================
// Serial status
// =====================================================

void printStatus() {
  Serial.println("--------------------------------");

  Serial.print("Indoor temperature: ");

  if (isfinite(indoorTemp)) {
    Serial.print(indoorTemp, 2);
    Serial.println(" C");
  }
  else {
    Serial.println("Unavailable");
  }

  Serial.print("Outdoor temperature: ");

  if (outdoorValid) {
    Serial.print(outdoorTemp, 2);
    Serial.println(" C");
  }
  else {
    Serial.println("Unavailable");
  }

  Serial.print("Temperature target: ");
  if (outdoorValid) {
    Serial.print(targetTemp, 2);
    Serial.println(" C");
  }
  else {
    Serial.println("Waiting for outdoor temperature");
  }

  Serial.print("NTC temperature: ");
  Serial.print(currentTemp, 2);
  Serial.println(" C");

  if (isfinite(indoorTemp) && outdoorValid) {
    Serial.print("Temperature difference: ");
    Serial.print(fabs(indoorTemp - outdoorTemp), 2);
    Serial.println(" C");
  }

  Serial.print("Alarm: ");
  Serial.println(alarmOn ? "ON" : "OFF");

  Serial.print("System: ");
  Serial.println(systemRunning ? "RUNNING" : "STANDBY");

  Serial.print("Fan: ");
  Serial.println(
    digitalRead(FAN_PIN) == HIGH ? "ON" : "OFF"
  );

  if (currentDirection == HEATING) {
    Serial.println("TEC: HEATING");
  }
  else if (currentDirection == COOLING) {
    Serial.println("TEC: COOLING");
  }
  else {
    Serial.println("TEC: OFF");
  }

  Serial.println("--------------------------------");
}

// =====================================================
// Setup
// =====================================================

void setup() {
  Serial.begin(115200);

  pinMode(TEC_IN1_PIN, OUTPUT);
  pinMode(TEC_IN2_PIN, OUTPUT);
  pinMode(FAN_PIN, OUTPUT);

  pinMode(ENCODER_CLK, INPUT_PULLUP);
  pinMode(ENCODER_DT, INPUT_PULLUP);
  pinMode(ENCODER_SW, INPUT_PULLUP);

  digitalWrite(TEC_IN1_PIN, LOW);
  digitalWrite(TEC_IN2_PIN, LOW);
  digitalWrite(FAN_PIN, LOW);

  analogReadResolution(12);
  analogSetPinAttenuation(NTC_PIN, ADC_11db);

  // TEC PWM
  ledcAttach(
    TEC_IN1_PIN,
    PWM_FREQUENCY,
    PWM_RESOLUTION
  );

  ledcAttach(
    TEC_IN2_PIN,
    PWM_FREQUENCY,
    PWM_RESOLUTION
  );

  ledcWrite(TEC_IN1_PIN, 0);
  ledcWrite(TEC_IN2_PIN, 0);

  // Buzzer PWM
  ledcAttach(
    BUZZER_PIN,
    BUZZER_FREQUENCY,
    8
  );

  ledcWriteTone(BUZZER_PIN, 0);

  // WS2812
  pixel.begin();
  pixel.clear();
  pixel.show();

  // Indoor sensor
  initIndoorSensor();

  // WiFi and outdoor weather
  connectWiFi();

  if (WiFi.status() == WL_CONNECTED) {
    fetchOutdoorTemperature();
  }

  lastWeatherFetch = millis();

  // Start initial operating cycle
  startSystemCycle();

  lastEncoderCLK = digitalRead(ENCODER_CLK);

  // Start independent LED animation
  xTaskCreatePinnedToCore(
    ledBreathingTask,
    "LEDBreathing",
    4096,
    NULL,
    1,
    NULL,
    0
  );

  Serial.println();
  Serial.println("Temperature controller ready.");
  Serial.println("NTC starts immediately.");
  Serial.println("Alarm starts after 1 minute.");
  Serial.println("Rotate encoder to stop alarm and TEC.");
}

// =====================================================
// Main loop
// =====================================================

void loop() {
  unsigned long now = millis();

  handleEncoderRotation();

  handleAlarm();

  handleFanCooldown();

  maintainWiFi();

  handleWeatherUpdate();

  // Read indoor sensor
  if (now - lastSensorRead >= SENSOR_INTERVAL) {
    lastSensorRead = now;

    readIndoorSensor();

    printStatus();
  }

  // Read NTC and run temperature control
  if (now - lastTempRead >= TEMP_INTERVAL) {
    lastTempRead = now;

    bool ntcValid = readNTC(currentTemp);

    if (ntcValid) {
      currentTemp -= NTC_OFFSET;

      if (systemRunning) {
        controlTEC();
      }
    }
    else {
      Serial.println("NTC reading error!");

      requestedDirection = OFF;
      stopTEC();
    }
  }
}
