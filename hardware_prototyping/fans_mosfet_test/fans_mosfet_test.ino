#define FAN_PIN 10
#define BUTTON_PIN 5

bool fanOn = false;

// Button debounce
bool lastRawButton = HIGH;
bool stableButton = HIGH;

unsigned long debounceTimer = 0;
const unsigned long DEBOUNCE_TIME = 50;

void setup() {
  Serial.begin(115200);

  pinMode(FAN_PIN, OUTPUT);
  digitalWrite(FAN_PIN, LOW);

  pinMode(BUTTON_PIN, INPUT_PULLUP);

  Serial.println("Ready, press button to toggle fan");
}

void loop() {
  unsigned long now = millis();

  // Read button
  bool reading = digitalRead(BUTTON_PIN);

  // Button debounce
  if (reading != lastRawButton) {
    lastRawButton = reading;
    debounceTimer = now;
  }

  // Check stable button state
  if (now - debounceTimer >= DEBOUNCE_TIME) {
    if (reading != stableButton) {
      stableButton = reading;

      // Detect button press
      if (stableButton == LOW) {
        fanOn = !fanOn;

        digitalWrite(FAN_PIN, fanOn ? HIGH : LOW);

        Serial.println(fanOn ? "Fan: ON" : "Fan: OFF");
      }
    }
  }
}