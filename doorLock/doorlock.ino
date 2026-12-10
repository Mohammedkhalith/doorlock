// ============================================================
// eSSL EM DOOR LOCK SYSTEM
// ESP32 - Standalone / PC Serial Controlled
// Three States: LOCK, UNLOCK, DOOR OPEN
// ============================================================

// -------------------- GPIO CONFIGURATION --------------------

#define RELAY_PIN          25
#define OPEN_BUTTON_PIN    27
#define LIMIT_SWITCH_PIN   33
#define LED_RELAY_PIN      26
#define BUZZER_PIN         23

// -------------------- RELAY CONFIGURATION --------------------

// Both relay channels assumed ACTIVE LOW.
//
// Channel 1:
// NO = EM Lock ENABLED
// NC = EM Lock DISABLED
//
// Therefore:
// LOW  = LOCK (relay energized, NO selected)
// HIGH = UNLOCK (relay de-energized, NC selected)

#define LOCK_SIGNAL        LOW
#define UNLOCK_SIGNAL      HIGH

// Channel 2:
// NO = RED LED
// NC = GREEN LED

#define LED_RED_SIGNAL     LOW
#define LED_GREEN_SIGNAL   HIGH

// Buzzer
#define BUZZER_ON          HIGH
#define BUZZER_OFF         LOW

// -------------------- TIMING --------------------

#define UNLOCK_TIMEOUT_MS  10000UL
#define UNLOCK_BEEP_MS       500UL
#define LED_FLASH_MS         500UL
#define ALARM_BEEP_MS       250UL
#define SERIAL_STATUS_MS    500UL
#define DEBOUNCE_MS          30UL

// -------------------- THREE STATES --------------------

enum DoorState {
  LOCK_STATE,
  UNLOCK_STATE,
  DOOR_OPEN_STATE
};

DoorState currentState = LOCK_STATE;

// -------------------- INPUT STRUCTURE --------------------

struct DebouncedInput {

  uint8_t pin;
  bool lastReading;
  bool stableState;
  unsigned long lastChangeTime;

  void begin(uint8_t inputPin) {

    pin = inputPin;
    pinMode(pin, INPUT_PULLUP);

    lastReading = digitalRead(pin);
    stableState = lastReading;

    lastChangeTime = millis();
  }

  bool stateChanged(unsigned long now, bool &newState) {

    bool reading = digitalRead(pin);

    if (reading != lastReading) {
      lastReading = reading;
      lastChangeTime = now;
    }

    if ((now - lastChangeTime >= DEBOUNCE_MS) &&
        reading != stableState) {

      stableState = reading;
      newState = stableState;

      return true;
    }

    return false;
  }

  bool wasPressed(unsigned long now) {

    bool newState = HIGH;

    return stateChanged(now, newState) && newState == LOW;
  }
};

DebouncedInput openButton;
DebouncedInput limitSwitch;

// -------------------- VARIABLES --------------------

unsigned long unlockStartTime = 0;
unsigned long doorOpenAlarmStart = 0;
unsigned long lastStatusPrint = 0;

bool doorOpenedDuringUnlock = false;
bool emLockEnabledDuringOpenUnlock = false;
bool doorOpenSeenInAlarm = false;

// ============================================================
// BUZZER CONTROL
// ============================================================

void setBuzzer(bool on) {

  digitalWrite(BUZZER_PIN, on ? BUZZER_ON : BUZZER_OFF);
}

// ============================================================
// LED CONTROL
// ============================================================

void setRedLED() {

  digitalWrite(LED_RELAY_PIN, LED_RED_SIGNAL);
}

void setGreenLED() {

  digitalWrite(LED_RELAY_PIN, LED_GREEN_SIGNAL);
}

// ============================================================
// STATE 1: LOCK
// ============================================================

void enterLock(const char *source) {

  currentState = LOCK_STATE;

  doorOpenedDuringUnlock = false;
  emLockEnabledDuringOpenUnlock = false;
  doorOpenSeenInAlarm = false;

  // Enable EM Lock
  digitalWrite(RELAY_PIN, LOCK_SIGNAL);

  // Red LED ON
  setRedLED();

  // Buzzer OFF
  setBuzzer(false);

  Serial.println();
  Serial.println("================================");
  Serial.println("SYSTEM STATE: LOCK");
  Serial.println("EM LOCK: ENABLED");
  Serial.println("RED LED: ON");
  Serial.print("SOURCE: ");
  Serial.println(source);
  Serial.println("================================");
}

// ============================================================
// STATE 2: UNLOCK
// ============================================================

void enterUnlock(const char *source, unsigned long now) {

  currentState = UNLOCK_STATE;

  unlockStartTime = now;

  // Check whether door is already open
  doorOpenedDuringUnlock = (limitSwitch.stableState == HIGH);
  emLockEnabledDuringOpenUnlock = false;

  // Disable EM Lock
  digitalWrite(RELAY_PIN, UNLOCK_SIGNAL);

  // Green LED ON
  setGreenLED();

  setBuzzer(false);

  Serial.println();
  Serial.println("================================");
  Serial.println("SYSTEM STATE: UNLOCK");
  Serial.println("EM LOCK: DISABLED");
  Serial.println("GREEN LED: ON");
  Serial.println("10 SECOND TIMER STARTED");
  Serial.print("SOURCE: ");
  Serial.println(source);
  Serial.println("================================");
}

// ============================================================
// STATE 3: DOOR OPEN
// ============================================================

void enterDoorOpen(const char *source, unsigned long now) {

  currentState = DOOR_OPEN_STATE;

  doorOpenAlarmStart = now;

  // Door is expected to be physically open.
  doorOpenSeenInAlarm = (limitSwitch.stableState == HIGH);

  // Keep EM Lock disabled
  digitalWrite(RELAY_PIN, UNLOCK_SIGNAL);

  setBuzzer(false);

  Serial.println();
  Serial.println("================================");
  Serial.println("SYSTEM STATE: DOOR OPEN");
  Serial.println("EM LOCK: DISABLED");
  Serial.println("RED/GREEN LED: FLASHING");
  Serial.println("BUZZER: ALARM ACTIVE");
  Serial.print("SOURCE: ");
  Serial.println(source);
  Serial.println("================================");
}

// ============================================================
// UNLOCK BUZZER: 8th, 9th and 10th SECOND
// Each beep lasts 500 milliseconds.
// ============================================================

void updateUnlockBuzzer(unsigned long elapsed) {

  bool beep = false;

  // 8th second: 7.0 to 7.5 seconds
  // 9th second: 8.0 to 8.5 seconds
  // 10th second: 9.0 to 9.5 seconds

  if ((elapsed >= 7000UL && elapsed < 7500UL) ||
      (elapsed >= 8000UL && elapsed < 8500UL) ||
      (elapsed >= 9000UL && elapsed < 9500UL)) {

    beep = true;
  }

  setBuzzer(beep);
}

// ============================================================
// DOOR OPEN ALARM: ALTERNATING LEDs AND BEEPING
// ============================================================

void updateDoorOpenAlarm(unsigned long now) {

  unsigned long elapsed = now - doorOpenAlarmStart;

  // Alternate Red and Green every 500 ms
  if ((elapsed / LED_FLASH_MS) % 2 == 0) {
    setRedLED();
  } else {
    setGreenLED();
  }

  // Buzzer: 250 ms ON, 250 ms OFF
  bool beep = ((elapsed % (ALARM_BEEP_MS * 2)) < ALARM_BEEP_MS);

  setBuzzer(beep);
}

// ============================================================
// SERIAL COMMAND PROCESSING
// ============================================================

void processSerialCommand(unsigned long now) {

  if (!Serial.available()) {
    return;
  }

  String command = Serial.readStringUntil('\n');

  command.trim();
  command.toUpperCase();

  if (command == "LOCK" || command == "CLOSE") {

    enterLock("PC SERIAL");

  } else if (command == "UNLOCK" || command == "OPEN") {

    enterUnlock("PC SERIAL", now);

  } else if (command == "DOOR OPEN") {

    enterDoorOpen("PC SERIAL", now);

  } else if (command.length() > 0) {

    Serial.print("UNKNOWN COMMAND: ");
    Serial.println(command);

    Serial.println("VALID COMMANDS: LOCK, UNLOCK, DOOR OPEN");
  }
}

// ============================================================
// DOOR STATUS MONITORING
// ============================================================

void monitorLimitSwitch(unsigned long now) {

  bool newState = HIGH;

  if (!limitSwitch.stateChanged(now, newState)) {
    return;
  }

  if (newState == HIGH) {

    Serial.println("LIMIT SWITCH: DOOR OPEN");

    // Door opened during normal unlock
    if (currentState == UNLOCK_STATE) {

      doorOpenedDuringUnlock = true;

      Serial.println("AUTO-LOCK TIMER CANCELLED");
      Serial.println("DOOR OPENED DURING UNLOCK");
    }

    // Record that door has opened during DOOR OPEN alarm
    if (currentState == DOOR_OPEN_STATE) {

      doorOpenSeenInAlarm = true;
    }

  } else {

    Serial.println("LIMIT SWITCH: DOOR CLOSE");

    // If door opened during unlock and now closes,
    // automatically lock immediately.
    if (currentState == UNLOCK_STATE &&
        doorOpenedDuringUnlock) {

      enterLock("AUTO LOCK - DOOR CLOSED");

    }

    // If PC commanded DOOR OPEN and the door has
    // subsequently closed, automatically lock.
    else if (currentState == DOOR_OPEN_STATE &&
             doorOpenSeenInAlarm) {

      enterLock("AUTO LOCK - DOOR CLOSED AFTER ALARM");
    }
  }
}

// ============================================================
// CONTINUOUS DOOR STATUS REPORT
// ============================================================

void printDoorStatus(unsigned long now) {

  if (now - lastStatusPrint >= SERIAL_STATUS_MS) {

    lastStatusPrint = now;

    Serial.print("DOOR STATUS: ");

    if (limitSwitch.stableState == HIGH) {
      Serial.println("OPEN");
    } else {
      Serial.println("CLOSE");
    }
  }
}

// ============================================================
// SETUP
// ============================================================

void setup() {

  Serial.begin(115200);
  Serial.setTimeout(30);

  // Initialize relay outputs safely
  digitalWrite(RELAY_PIN, LOCK_SIGNAL);
  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, LOCK_SIGNAL);

  digitalWrite(LED_RELAY_PIN, LED_RED_SIGNAL);
  pinMode(LED_RELAY_PIN, OUTPUT);
  digitalWrite(LED_RELAY_PIN, LED_RED_SIGNAL);

  // Initialize buzzer
  digitalWrite(BUZZER_PIN, BUZZER_OFF);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, BUZZER_OFF);

  // Initialize inputs
  openButton.begin(OPEN_BUTTON_PIN);
  limitSwitch.begin(LIMIT_SWITCH_PIN);

  Serial.println();
  Serial.println("==========================================");
  Serial.println("     eSSL EM DOOR LOCK SYSTEM");
  Serial.println("     ESP32 STANDALONE CONTROLLER");
  Serial.println("==========================================");

  Serial.println("PC COMMANDS:");
  Serial.println("LOCK      - Enable EM Lock");
  Serial.println("UNLOCK    - Disable EM Lock for 10s");
  Serial.println("DOOR OPEN - Activate door-open alarm");

  Serial.println("------------------------------------------");

  Serial.println("GPIO CONFIGURATION:");
  Serial.println("EM LOCK RELAY : GPIO 25");
  Serial.println("OPEN BUTTON   : GPIO 27");
  Serial.println("LIMIT SWITCH  : GPIO 33");
  Serial.println("LED RELAY     : GPIO 26");
  Serial.println("BUZZER        : GPIO 23");

  Serial.println("------------------------------------------");

  Serial.print("INITIAL DOOR STATUS: ");

  Serial.println(limitSwitch.stableState == LOW ? "CLOSE" : "OPEN");

  Serial.println("INITIAL SYSTEM STATE: LOCK");
  Serial.println("==========================================");

  enterLock("SYSTEM STARTUP");
}

// ============================================================
// MAIN LOOP
// ============================================================

void loop() {

  unsigned long now = millis();

  // 1. Read PC commands
  processSerialCommand(now);

  // 2. Read physical push button
  if (openButton.wasPressed(now)) {

    enterUnlock("PHYSICAL PUSH BUTTON", now);
  }

  // 3. Monitor physical door status
  monitorLimitSwitch(now);

  // 4. Execute current state
  switch (currentState) {

    case LOCK_STATE:

      setBuzzer(false);

      break;

    case UNLOCK_STATE: {
      unsigned long elapsed = now - unlockStartTime;

      if (!doorOpenedDuringUnlock) {
        // Limit switch stayed CLOSED: beep 500ms at 8th, 9th, 10th s, then LOCK at 10s
        updateUnlockBuzzer(elapsed);

        if (elapsed >= UNLOCK_TIMEOUT_MS) {
          enterLock("AUTO LOCK - 10 SECOND TIMEOUT");
        }
      } else {
        // Door opened during UNLOCK: buzzer OFF; after 10s enable EM lock while LED stays GREEN
        setBuzzer(false);

        if (!emLockEnabledDuringOpenUnlock && elapsed >= UNLOCK_TIMEOUT_MS) {
          emLockEnabledDuringOpenUnlock = true;
          digitalWrite(RELAY_PIN, LOCK_SIGNAL);
          setGreenLED();

          Serial.println();
          Serial.println("================================");
          Serial.println("SYSTEM STATE: UNLOCK (DOOR OPEN > 10s)");
          Serial.println("EM LOCK: ENABLED");
          Serial.println("GREEN LED: ON");
          Serial.println("BUZZER: OFF");
          Serial.println("================================");
        }
      }

      break;
    }

    case DOOR_OPEN_STATE:

      updateDoorOpenAlarm(now);

      break;
  }

  // 5. Continuously report door position
  printDoorStatus(now);
}