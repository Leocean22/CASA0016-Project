#define BUZZER_PIN 4
#define BUTTON_PIN 5

bool alarmOn = false;
bool beepOn = false;

bool lastRawButton = HIGH;
bool stableButton = HIGH;

unsigned long debounceTimer = 0;
unsigned long beepTimer = 0;

const unsigned long DEBOUNCE_TIME = 50;
const unsigned long BEEP_ON_TIME = 100;
const unsigned long BEEP_OFF_TIME = 100;

const int FREQUENCY = 2500;

void setup() {
  Serial.begin(115200);

  pinMode(BUTTON_PIN, INPUT_PULLUP);

  ledcAttach(BUZZER_PIN, FREQUENCY, 8);
  ledcWriteTone(BUZZER_PIN, 0);
}

void loop() {
  unsigned long now = millis();

  // Button detection
  bool reading = digitalRead(BUTTON_PIN);

  if (reading != lastRawButton) {
    lastRawButton = reading;
    debounceTimer = now;
  }

  if (now - debounceTimer > DEBOUNCE_TIME) {
    if (reading != stableButton) {
      stableButton = reading;

      if (stableButton == LOW) {
        alarmOn = !alarmOn;

        Serial.println(alarmOn ? "Alarm ON" : "Alarm OFF");

        if (alarmOn) {
          beepOn = true;
          beepTimer = now;
          ledcWriteTone(BUZZER_PIN, FREQUENCY);
        } else {
          beepOn = false;
          ledcWriteTone(BUZZER_PIN, 0);
        }
      }
    }
  }

  // Buzzer pattern
  if (alarmOn) {
    unsigned long interval = beepOn ? BEEP_ON_TIME : BEEP_OFF_TIME;

    if (now - beepTimer >= interval) {
      beepTimer = now;
      beepOn = !beepOn;

      ledcWriteTone(BUZZER_PIN, beepOn ? FREQUENCY : 0);
    }
  }
}