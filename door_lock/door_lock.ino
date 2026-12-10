#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>

// ==================== Wi-Fi Configuration (2.4 GHz Only) ====================
const char *WIFI_SSID = "YOUR_WIFI_NAME";
const char *WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
const char *MDNS_HOSTNAME = "doorlock";  // Accessible as http://doorlock.local

// ==================== Pin & Hardware Configuration ====================
#define RELAY_PIN 25         // GPIO25 -> 2-Ch Relay IN1 (EM Lock)
#define OPEN_BUTTON_PIN 27   // GPIO27 -> Open Push Button (other leg to GND)
#define LIMIT_SWITCH_PIN 33  // GPIO33 -> Limit Switch NO (COM to GND)
#define LED_RELAY_PIN 26     // GPIO26 -> 2-Ch Relay IN2 (NO2=Red, NC2=Green)
#define BUZZER_PIN 23        // GPIO23 -> Active Buzzer (+) (other leg to GND)

// EM Lock Signal Levels (2-Ch Relay Channel 1):
// LOW opens/unlocks the lock, HIGH locks/closes the lock
#define RELAY_OPEN_SIGNAL  LOW
#define RELAY_CLOSE_SIGNAL HIGH

// 12V Red/Green LEDs (2-Ch Relay Channel 2):
// Wired: COM2 = 12V, NO2 = Red, NC2 = Green (Active-LOW relay module).
// LOW energizes Ch2 -> NO2 (Red ON); HIGH turns Ch2 off -> NC2 (Green ON).
#define LED_RED_SIGNAL   LOW
#define LED_GREEN_SIGNAL HIGH

#define BUZZER_ON  HIGH
#define BUZZER_OFF LOW

#define AUTO_CLOSE_MS 15000UL
#define UNOPENED_DOOR_RELOCK_MS 10000UL
#define DOOR_OPEN_ALARM_MS 15000UL
#define LOCK_BEEP_MS 2000UL
#define DEBOUNCE_MS 20UL
#define WIFI_RETRY_INTERVAL_MS 10000UL

struct DebouncedInput {
  uint8_t pin;
  const char *name;
  bool lastReading;
  bool stableState;
  unsigned long lastChangeTime;

  void begin(uint8_t inputPin, const char *inputName) {
    pin = inputPin;
    name = inputName;
    pinMode(pin, INPUT_PULLUP);
    lastReading = digitalRead(pin);
    stableState = lastReading;
    lastChangeTime = 0;
  }

  /** Return true when the debounced input changes state; outputs new state. */
  bool stateChanged(unsigned long now, bool &newState) {
    bool reading = digitalRead(pin);
    if (reading != lastReading) {
      lastChangeTime = now;
      lastReading = reading;
    }

    if ((now - lastChangeTime) >= DEBOUNCE_MS && reading != stableState) {
      stableState = reading;
      newState = stableState;
      Serial.print("INPUT CHANGED: ");
      Serial.print(name);
      Serial.print(" (GPIO ");
      Serial.print(pin);
      Serial.print(") -> ");
      Serial.println(stableState == LOW ? "PRESSED (LOW)" : "RELEASED (HIGH)");
      return true;
    }
    return false;
  }

  /** Return true once per debounced press (transition to LOW). */
  bool wasPressed(unsigned long now) {
    bool newState = HIGH;
    return stateChanged(now, newState) && (newState == LOW);
  }
};

DebouncedInput openButton;
DebouncedInput limitSwitch;
WebServer server(80);

bool isLockOpen = true;
unsigned long openStartTime = 0;
unsigned long doorClosedUnlockStartTime = 0;
unsigned long doorOpenStartTime = 0;
unsigned long lockBeepStartTime = 0;
bool doorOpenAlarmActive = false;
bool lockBeepActive = false;
bool isBuzzerActive = false;
bool wifiWasConnected = false;
bool mdnsStarted = false;
unsigned long lastWifiRetryMs = 0;

/** Drive buzzer ON when either the 2s lock/unlock beep or door-open alarm is active. */
void updateBuzzerOutput() {
  bool shouldSound = doorOpenAlarmActive || lockBeepActive;
  if (isBuzzerActive == shouldSound) {
    return;
  }
  isBuzzerActive = shouldSound;
  digitalWrite(BUZZER_PIN, isBuzzerActive ? BUZZER_ON : BUZZER_OFF);
}

/** Control the continuous door-open alarm state and log changes. */
void setDoorOpenAlarm(bool active, const char *reason) {
  if (doorOpenAlarmActive == active) {
    return;
  }
  doorOpenAlarmActive = active;
  updateBuzzerOutput();
  Serial.print("DOOR ALARM BUZZER ");
  Serial.print(doorOpenAlarmActive ? "ON (" : "OFF (");
  Serial.print(reason);
  Serial.println(")");
}

/** Trigger a non-blocking 2-second buzzer beep for EM lock open/close. */
void triggerLockBeep(unsigned long now) {
  lockBeepActive = true;
  lockBeepStartTime = now;
  updateBuzzerOutput();
}

/** Send CORS headers so browser or local server requests work cleanly. */
void sendCorsHeaders() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

/**
 * Drive 2-Ch Relay Ch2 for 12V Red (NO2) / Green (NC2) LEDs:
 * Red ON only when BOTH Limit Switch is closed AND EM Lock is closed;
 * Green ON whenever the door is open OR the EM Lock is unlocked.
 */
void updateStatusLeds() {
  bool isDoorClosed = (limitSwitch.stableState == LOW);
  bool isFullyLocked = isDoorClosed && !isLockOpen;
  digitalWrite(LED_RELAY_PIN, isFullyLocked ? LED_RED_SIGNAL : LED_GREEN_SIGNAL);
}

/** Update EM lock state, drive relay & LEDs, beep 2s, and arm 15s auto-close. */
void setLockState(bool open, const char *source, unsigned long now) {
  isLockOpen = open;
  if (isLockOpen) {
    openStartTime = now;
    doorClosedUnlockStartTime = now;
  }

  digitalWrite(RELAY_PIN, isLockOpen ? RELAY_OPEN_SIGNAL : RELAY_CLOSE_SIGNAL);
  updateStatusLeds();
  triggerLockBeep(now);

  Serial.print(">>> EM LOCK: ");
  Serial.print(isLockOpen ? "OFF / UNLOCKED (Auto-close 15s) [Source: " : "ON / LOCKED [Source: ");
  Serial.print(source);
  Serial.println("] <<<");
}

/** Build JSON payload describing current lock and Wi-Fi status. */
String buildStatusJson() {
  unsigned long remainingSeconds = 0;
  if (isLockOpen) {
    unsigned long elapsed = millis() - openStartTime;
    if (elapsed < AUTO_CLOSE_MS) {
      remainingSeconds = (AUTO_CLOSE_MS - elapsed + 999UL) / 1000UL;
    }
  }

  bool wifiConnected = (WiFi.status() == WL_CONNECTED);
  String ipStr = wifiConnected ? WiFi.localIP().toString() : "0.0.0.0";
  bool limitPressed = (digitalRead(LIMIT_SWITCH_PIN) == LOW);

  String json = "{";
  json += "\"isOpen\":" + String(isLockOpen ? "true" : "false") + ",";
  json += "\"state\":\"" + String(isLockOpen ? "OPEN" : "LOCKED") + "\",";
  json += "\"remainingSeconds\":" + String(remainingSeconds) + ",";
  json += "\"limitPressed\":" + String(limitPressed ? "true" : "false") + ",";
  json += "\"limitState\":\"" + String(limitPressed ? "PRESSED" : "RELEASED") + "\",";
  json += "\"buzzerActive\":" + String(isBuzzerActive ? "true" : "false") + ",";
  json += "\"wifiConnected\":" + String(wifiConnected ? "true" : "false") + ",";
  json += "\"ip\":\"" + ipStr + "\",";
  json += "\"rssi\":" + String(wifiConnected ? WiFi.RSSI() : 0);
  json += "}";
  return json;
}

void handleRoot() {
  sendCorsHeaders();
  String html = F(
    "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>eSSL Door Lock</title><style>"
    "body{font-family:sans-serif;background:#111827;color:#f3f4f6;text-align:center;padding:30px;}"
    "button{font-size:18px;padding:14px 28px;margin:10px;border:none;border-radius:8px;cursor:pointer;color:#fff;}"
    ".open{background:#10b981;} .close{background:#ef4444;}"
    "</style></head><body>"
    "<h2>ESP32 eSSL Door Lock</h2>"
    "<p id='st'>Loading...</p>"
    "<button class='open' onclick=\"cmd('/open')\">UNLOCK (15s)</button>"
    "<button class='close' onclick=\"cmd('/close')\">LOCK (ON)</button>"
    "<script>"
    "async function cmd(p){const r=await fetch(p,{method:'POST'});render(await r.json());}"
    "async function poll(){const r=await fetch('/status');render(await r.json());}"
    "function render(d){document.getElementById('st').innerText=d.state+(d.remainingSeconds>0?' ('+d.remainingSeconds+'s)':'');}"
    "poll(); setInterval(poll,1000);"
    "</script></body></html>"
  );
  server.send(200, "text/html", html);
}

void handleStatus() {
  sendCorsHeaders();
  if (server.method() == HTTP_OPTIONS) {
    server.send(204);
    return;
  }
  server.send(200, "application/json", buildStatusJson());
}

void handleOpen() {
  sendCorsHeaders();
  if (server.method() == HTTP_OPTIONS) {
    server.send(204);
    return;
  }
  setLockState(true, "WIFI", millis());
  server.send(200, "application/json", buildStatusJson());
}

void handleClose() {
  sendCorsHeaders();
  if (server.method() == HTTP_OPTIONS) {
    server.send(204);
    return;
  }
  setLockState(false, "WIFI", millis());
  server.send(200, "application/json", buildStatusJson());
}

void handleNotFound() {
  sendCorsHeaders();
  if (server.method() == HTTP_OPTIONS) {
    server.send(204);
    return;
  }
  server.send(404, "application/json", "{\"error\":\"Not found\"}");
}

/** Print Wi-Fi IP and mDNS address to Serial Monitor. */
void printNetworkInfo() {
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Wi-Fi Connected | IP: ");
    Serial.print(WiFi.localIP());
    Serial.print(" | URL: http://");
    Serial.print(WiFi.localIP());
    Serial.print("/  (or http://");
    Serial.print(MDNS_HOSTNAME);
    Serial.println(".local/)");
  } else {
    Serial.println("Wi-Fi Status: NOT CONNECTED (buttons & Serial still active)");
  }
}

/** Monitor Wi-Fi state without blocking push buttons or auto-close timer. */
void handleWifi(unsigned long now) {
  if (strcmp(WIFI_SSID, "YOUR_WIFI_NAME") == 0) {
    return;
  }

  bool connected = (WiFi.status() == WL_CONNECTED);
  if (connected && !wifiWasConnected) {
    wifiWasConnected = true;
    if (!mdnsStarted && MDNS.begin(MDNS_HOSTNAME)) {
      mdnsStarted = true;
      MDNS.addService("http", "tcp", 80);
    }
    printNetworkInfo();
  } else if (!connected) {
    if (wifiWasConnected) {
      wifiWasConnected = false;
      Serial.println("Wi-Fi disconnected. Reconnecting in background...");
    }
    if ((now - lastWifiRetryMs) >= WIFI_RETRY_INTERVAL_MS) {
      lastWifiRetryMs = now;
      WiFi.reconnect();
    }
  }
}

void setup() {
  // Start normally OFF / UNLOCKED at boot (auto-closes after 15s)
  digitalWrite(RELAY_PIN, RELAY_OPEN_SIGNAL);
  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, RELAY_OPEN_SIGNAL);
  openStartTime = millis();
  doorClosedUnlockStartTime = openStartTime;

  openButton.begin(OPEN_BUTTON_PIN, "OPEN BUTTON");
  limitSwitch.begin(LIMIT_SWITCH_PIN, "LIMIT SWITCH");

  digitalWrite(LED_RELAY_PIN, LED_GREEN_SIGNAL);
  pinMode(LED_RELAY_PIN, OUTPUT);
  updateStatusLeds();

  digitalWrite(BUZZER_PIN, BUZZER_OFF);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, BUZZER_OFF);
  if (limitSwitch.stableState == HIGH) {
    doorOpenStartTime = millis();
  }

  Serial.begin(115200);
  delay(100);
  Serial.setTimeout(50);

  Serial.println("==================================================");
  Serial.println("     eSSL EM LOCK SYSTEM READY (ESP32 + Wi-Fi)    ");
  Serial.println("==================================================");
  Serial.println("Default: EM Lock is normally OFF (UNLOCKED)");
  Serial.println("Controls:");
  Serial.println("  1. Type 'lock' / 'close' or 'unlock' / 'open' or 'ip' in Serial (open auto-closes in 15s)");
  Serial.println("  2. Press GPIO27 to GND -> Opens/Unlocks EM lock for 15s");
  Serial.println("  3. Limit Switch GPIO33: Press -> Red LED + 'door is closed', Release -> Green LED + 'door is open' + 15s Buzzer & Lock");
  Serial.println("  4. 12V LEDs GPIO26: Red = Door & EM Lock Closed, Green = Door Open or EM Lock Unlocked");
  Serial.println("  5. Wi-Fi HTTP API: /open, /close, /status");
  Serial.print("Initial Limit Switch (GPIO33): ");
  Serial.println(limitSwitch.stableState == LOW ? "door is closed" : "door is open");
  Serial.println("==================================================");

  WiFi.mode(WIFI_STA);
  if (strcmp(WIFI_SSID, "YOUR_WIFI_NAME") != 0) {
    Serial.print("Connecting to Wi-Fi: ");
    Serial.println(WIFI_SSID);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    // Wait briefly for initial IP while still keeping setup responsive
    unsigned long startAttempt = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - startAttempt) < 8000UL) {
      delay(200);
      Serial.print(".");
    }
    Serial.println();
    handleWifi(millis());
  } else {
    Serial.println("Set WIFI_SSID & WIFI_PASSWORD in door_lock.ino to enable Wi-Fi.");
  }

  server.on("/", HTTP_GET, handleRoot);
  server.on("/status", HTTP_ANY, handleStatus);
  server.on("/open", HTTP_ANY, handleOpen);
  server.on("/close", HTTP_ANY, handleClose);
  server.onNotFound(handleNotFound);
  server.begin();
  Serial.println("HTTP WebServer started on port 80.");
}

void loop() {
  unsigned long now = millis();

  server.handleClient();
  handleWifi(now);

  // 1. Serial Monitor Control
  if (Serial.available()) {
    String command = Serial.readStringUntil('\n');
    command.trim();
    command.toLowerCase();

    if (command == "unlock" || command == "open") {
      setLockState(true, "SERIAL", now);
    } else if (command == "lock" || command == "close") {
      setLockState(false, "SERIAL", now);
    } else if (command == "ip" || command == "status") {
      printNetworkInfo();
      Serial.println(buildStatusJson());
    } else if (command.length() > 0) {
      Serial.println("UNKNOWN COMMAND. Type 'lock', 'unlock', or 'ip'");
    }
  }

  // 2. Open Push Button Control (always opens/unlocks for 15s)
  if (openButton.wasPressed(now)) {
    setLockState(true, "BUTTON", now);
  }

  // 3. Limit Switch -> Red/Green LEDs + Door Status + 15s Open Buzzer & Auto-Lock
  bool limitState = HIGH;
  if (limitSwitch.stateChanged(now, limitState)) {
    updateStatusLeds();
    if (limitState == LOW) {
      Serial.println("door is closed");
      setDoorOpenAlarm(false, "Door closed");
      if (isLockOpen) {
        doorClosedUnlockStartTime = now;
      }
    } else {
      Serial.println("door is open");
      doorOpenStartTime = now;
    }
  }

  if (limitSwitch.stableState == HIGH &&
      !doorOpenAlarmActive &&
      (now - doorOpenStartTime) >= DOOR_OPEN_ALARM_MS) {
    setDoorOpenAlarm(true, "Limit switch not closed for 15s");
    if (isLockOpen) {
      setLockState(false, "DOOR OPEN 15s", now);
    }
  }

  // 4. Stop 2-second EM lock open/close beep when elapsed
  if (lockBeepActive && (now - lockBeepStartTime) >= LOCK_BEEP_MS) {
    lockBeepActive = false;
    updateBuzzerOutput();
  }

  // 5. Re-lock in 10s if EM Lock is open while door stays closed (not opened)
  if (isLockOpen &&
      limitSwitch.stableState == LOW &&
      (now - doorClosedUnlockStartTime) >= UNOPENED_DOOR_RELOCK_MS) {
    setLockState(false, "AUTO 10s (DOOR NOT OPENED)", now);
  }

  // 6. Auto-Close Timer (15 seconds whenever EM Lock is open)
  if (isLockOpen && (now - openStartTime) >= AUTO_CLOSE_MS) {
    setLockState(false, "AUTO 15s", now);
  }
}
