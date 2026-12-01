#define IN1 7
#define IN2 8
#define BUTTON_PIN 5

bool direction = true;

// Button debounce
bool lastRawButton = HIGH;
bool stableButton = HIGH;

unsigned long debounceTimer = 0;
const unsigned long DEBOUNCE_TIME = 50;

// Direction switching
bool switchPending = false;
unsigned long switchTimer = 0;
const unsigned long SWITCH_DELAY = 100;

void setup() {
  Serial.begin(115200);

  pinMode(IN1, OUTPUT);
  pinMode(IN2, OUTPUT);

  pinMode(BUTTON_PIN, INPUT_PULLUP);

  // Start with the first direction
  digitalWrite(IN1, HIGH);
  digitalWrite(IN2, LOW);

  Serial.println("Direction 1");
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

  if (now - debounceTimer >= DEBOUNCE_TIME) {
    if (reading != stableButton) {
      stableButton = reading;

      // Detect button press
      if (stableButton == LOW && !switchPending) {

        // Stop H-Bridge output before reversing
        digitalWrite(IN1, LOW);
        digitalWrite(IN2, LOW);

        switchPending = true;
        switchTimer = now;

        Serial.println("Switching direction...");
      }
    }
  }

  // Apply the new direction after a short pause
  if (switchPending && now - switchTimer >= SWITCH_DELAY) {

    direction = !direction;

    if (direction) {
      digitalWrite(IN1, HIGH);
      digitalWrite(IN2, LOW);

      Serial.println("Direction 1");
    } else {
      digitalWrite(IN1, LOW);
      digitalWrite(IN2, HIGH);

      Serial.println("Direction 2");
    }

    switchPending = false;
  }
}