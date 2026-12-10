/*
 =====================================================================================
  ESP32 Wi-Fi Robot Car - Ultra-Low Speed & Low-Power Anti-Reset Edition
  -----------------------------------------------------------------------------------
  Pin Mapping (Contiguous Pin Bus D14 to D32):
    - ENA -> GPIO 14 (D14) : Left Motor Speed PWM (Remove factory jumper)
    - IN1 -> GPIO 27 (D27) : Left Motor Direction 1
    - IN2 -> GPIO 26 (D26) : Left Motor Direction 2
    - IN3 -> GPIO 25 (D25) : Right Motor Direction 1
    - IN4 -> GPIO 33 (D33) : Right Motor Direction 2
    - ENB -> GPIO 32 (D32) : Right Motor Speed PWM (Remove factory jumper)
    - Headlight / Built-in LED -> GPIO 2

  Anti-Reset & Low-Power Fixes:
   1. Ultra-Low Speed Default: Set to 85 PWM (33% power). Motors crawl gently
      without pulling stall current surges.
   2. Maximum Speed Capped: Slider capped to 150 PWM to protect weak batteries.
   3. Ultra-Gentle Slew-Rate Ramp: Ramps speed by only 6 units every 20ms.
      Eliminates sharp inrush current spikes so battery voltage remains flat.
   4. CPU Clock Downclocked to 160MHz: Slashes ESP32 internal power draw by ~40%.
   5. Wi-Fi RF TX Power at 7dBm: Lowers Wi-Fi transmit current from 500mA to ~110mA.
   6. Hardware Brownout Detector Disabled via RTC register.
   7. Continuous Driving Mode: Tap once to drive continuously, tap STOP to halt.
 =====================================================================================
*/

#if defined(ESP8266)
  #include <ESP8266WiFi.h>
  #include <ESP8266WebServer.h>
  #include <DNSServer.h>
  typedef ESP8266WebServer WebServerType;
  #define BOARD_IDENTIFIER "ESP8266 NodeMCU"

  const int PIN_ENA = 14; // D5
  const int PIN_IN1 = 5;  // D1
  const int PIN_IN2 = 4;  // D2
  const int PIN_IN3 = 0;  // D3
  const int PIN_IN4 = 2;  // D4
  const int PIN_ENB = 12; // D6
  const int PIN_HEADLIGHT = 16; // D0

#elif defined(ESP32)
  #include <WiFi.h>
  #include <WebServer.h>
  #include <DNSServer.h>
  #if __has_include(<esp_arduino_version.h>)
    #include <esp_arduino_version.h>
  #endif
  #include "soc/soc.h"
  #include "soc/rtc_cntl_reg.h"

  typedef WebServer WebServerType;
  #define BOARD_IDENTIFIER "ESP32 DevKit"

  // ESP32 Contiguous Pin Mapping (D14 to D32)
  const int PIN_ENA = 14; // PWM Speed Motor A (Left)  -> D14
  const int PIN_IN1 = 27; // Left Motor Dir 1           -> D27
  const int PIN_IN2 = 26; // Left Motor Dir 2           -> D26
  const int PIN_IN3 = 25; // Right Motor Dir 1          -> D25
  const int PIN_IN4 = 33; // Right Motor Dir 2          -> D33
  const int PIN_ENB = 32; // PWM Speed Motor B (Right) -> D32
  const int PIN_HEADLIGHT = 2; // Onboard Blue LED

#else
  #error "Unsupported architecture. Please select ESP32 in Arduino IDE."
#endif

// ======================= WI-FI CONFIGURATION =======================
const char* AP_SSID = "ESP32-Car";
const char* AP_PASS = "12345678";

// IP Configuration
const IPAddress apIP(192, 168, 4, 1);
const IPAddress apNetmask(255, 255, 255, 0);

const bool CONNECT_TO_STATION = false;
const char* STA_SSID = "YOUR_WIFI_SSID";
const char* STA_PASS = "YOUR_WIFI_PASSWORD";

// ======================= DRIVING & LOW SPEED SETTINGS ==============
bool continuousMode = true; // DEFAULT: Continuous driving
const unsigned long WATCHDOG_TIMEOUT_MS = 650; // Only active in momentary mode

// ULTRA-LOW SPEED DEFAULT: 85 PWM (~33% power) to prevent battery voltage collapse
int currentSpeed = 85; 
const int MAX_SAFE_SPEED = 150; // Safety cap to protect batteries
int targetPwmA = 0;
int targetPwmB = 0;
int actualPwmA = 0;
int actualPwmB = 0;
unsigned long lastRampTime = 0;

bool headlightState = false;
unsigned long lastCommandTime = 0;
bool isMoving = false;
String lastAction = "STOP";

// Web Server & Captive Portal DNS
WebServerType server(80);
DNSServer dnsServer;

// ======================= HARDWARE PWM SETUP ========================
#if defined(ESP32)
  #if defined(ESP_ARDUINO_VERSION) && defined(ESP_ARDUINO_VERSION_VAL) && (ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0))
    void initMotorPWM() {
      ledcAttach(PIN_ENA, 1000, 8);
      ledcAttach(PIN_ENB, 1000, 8);
    }
    void writeHardwarePWM(int speedA, int speedB) {
      ledcWrite(PIN_ENA, constrain(speedA, 0, MAX_SAFE_SPEED));
      ledcWrite(PIN_ENB, constrain(speedB, 0, MAX_SAFE_SPEED));
    }
  #else
    const int PWM_CHANNEL_A = 0;
    const int PWM_CHANNEL_B = 1;
    void initMotorPWM() {
      ledcSetup(PWM_CHANNEL_A, 1000, 8);
      ledcAttachPin(PIN_ENA, PWM_CHANNEL_A);
      ledcSetup(PWM_CHANNEL_B, 1000, 8);
      ledcAttachPin(PIN_ENB, PWM_CHANNEL_B);
    }
    void writeHardwarePWM(int speedA, int speedB) {
      ledcWrite(PWM_CHANNEL_A, constrain(speedA, 0, MAX_SAFE_SPEED));
      ledcWrite(PWM_CHANNEL_B, constrain(speedB, 0, MAX_SAFE_SPEED));
    }
  #endif
#elif defined(ESP8266)
  void initMotorPWM() {
    pinMode(PIN_ENA, OUTPUT);
    pinMode(PIN_ENB, OUTPUT);
    analogWriteRange(255);
    analogWriteFreq(1000);
  }
  void writeHardwarePWM(int speedA, int speedB) {
    analogWrite(PIN_ENA, constrain(speedA, 0, MAX_SAFE_SPEED));
    analogWrite(PIN_ENB, constrain(speedB, 0, MAX_SAFE_SPEED));
  }
#endif

// ======================= ULTRA-GENTLE PWM RAMP =====================
void setTargetPWM(int spdA, int spdB) {
  targetPwmA = constrain(spdA, 0, MAX_SAFE_SPEED);
  targetPwmB = constrain(spdB, 0, MAX_SAFE_SPEED);
}

// Executes in loop() every 20ms to ramp gently without voltage drops
void updatePwmRamp() {
  unsigned long now = millis();
  if (now - lastRampTime < 20) return;
  lastRampTime = now;

  bool changed = false;
  const int STEP = 6; // Very slow increment (6 units per 20ms): 0 to 85 takes ~280ms

  if (actualPwmA < targetPwmA) {
    actualPwmA = min(actualPwmA + STEP, targetPwmA);
    changed = true;
  } else if (actualPwmA > targetPwmA) {
    actualPwmA = max(actualPwmA - STEP, targetPwmA);
    changed = true;
  }

  if (actualPwmB < targetPwmB) {
    actualPwmB = min(actualPwmB + STEP, targetPwmB);
    changed = true;
  } else if (actualPwmB > targetPwmB) {
    actualPwmB = max(actualPwmB - STEP, targetPwmB);
    changed = true;
  }

  if (changed) {
    writeHardwarePWM(actualPwmA, actualPwmB);
  }
}

// ======================= MOTOR LOW-LEVEL FUNCTIONS =================
void stopMotors() {
  digitalWrite(PIN_IN1, LOW);
  digitalWrite(PIN_IN2, LOW);
  digitalWrite(PIN_IN3, LOW);
  digitalWrite(PIN_IN4, LOW);
  targetPwmA = 0;
  targetPwmB = 0;
  actualPwmA = 0;
  actualPwmB = 0;
  writeHardwarePWM(0, 0);
  isMoving = false;
  lastAction = "STOP";
}

void driveForward(int speed) {
  digitalWrite(PIN_IN1, HIGH);
  digitalWrite(PIN_IN2, LOW);
  digitalWrite(PIN_IN3, HIGH);
  digitalWrite(PIN_IN4, LOW);
  setTargetPWM(speed, speed);
  isMoving = true;
  lastAction = "FORWARD";
}

void driveBackward(int speed) {
  digitalWrite(PIN_IN1, LOW);
  digitalWrite(PIN_IN2, HIGH);
  digitalWrite(PIN_IN3, LOW);
  digitalWrite(PIN_IN4, HIGH);
  setTargetPWM(speed, speed);
  isMoving = true;
  lastAction = "BACKWARD";
}

void driveSpinLeft(int speed) {
  digitalWrite(PIN_IN1, LOW);
  digitalWrite(PIN_IN2, HIGH);
  digitalWrite(PIN_IN3, HIGH);
  digitalWrite(PIN_IN4, LOW);
  setTargetPWM(speed, speed);
  isMoving = true;
  lastAction = "SPIN LEFT";
}

void driveSpinRight(int speed) {
  digitalWrite(PIN_IN1, HIGH);
  digitalWrite(PIN_IN2, LOW);
  digitalWrite(PIN_IN3, LOW);
  digitalWrite(PIN_IN4, HIGH);
  setTargetPWM(speed, speed);
  isMoving = true;
  lastAction = "SPIN RIGHT";
}

void driveForwardLeft(int speed) {
  digitalWrite(PIN_IN1, HIGH);
  digitalWrite(PIN_IN2, LOW);
  digitalWrite(PIN_IN3, HIGH);
  digitalWrite(PIN_IN4, LOW);
  setTargetPWM(speed / 2, speed);
  isMoving = true;
  lastAction = "FWD LEFT";
}

void driveForwardRight(int speed) {
  digitalWrite(PIN_IN1, HIGH);
  digitalWrite(PIN_IN2, LOW);
  digitalWrite(PIN_IN3, HIGH);
  digitalWrite(PIN_IN4, LOW);
  setTargetPWM(speed, speed / 2);
  isMoving = true;
  lastAction = "FWD RIGHT";
}

void driveBackwardLeft(int speed) {
  digitalWrite(PIN_IN1, LOW);
  digitalWrite(PIN_IN2, HIGH);
  digitalWrite(PIN_IN3, LOW);
  digitalWrite(PIN_IN4, HIGH);
  setTargetPWM(speed / 2, speed);
  isMoving = true;
  lastAction = "REV LEFT";
}

void driveBackwardRight(int speed) {
  digitalWrite(PIN_IN1, LOW);
  digitalWrite(PIN_IN2, HIGH);
  digitalWrite(PIN_IN3, LOW);
  digitalWrite(PIN_IN4, HIGH);
  setTargetPWM(speed, speed / 2);
  isMoving = true;
  lastAction = "REV RIGHT";
}

void liveAdjustSpeed(int newSpeed) {
  currentSpeed = constrain(newSpeed, 50, MAX_SAFE_SPEED);
  if (!isMoving) return;

  if (lastAction == "FORWARD" || lastAction == "BACKWARD" ||
      lastAction == "SPIN LEFT" || lastAction == "SPIN RIGHT") {
    setTargetPWM(currentSpeed, currentSpeed);
  } else if (lastAction == "FWD LEFT" || lastAction == "REV LEFT") {
    setTargetPWM(currentSpeed / 2, currentSpeed);
  } else if (lastAction == "FWD RIGHT" || lastAction == "REV RIGHT") {
    setTargetPWM(currentSpeed, currentSpeed / 2);
  }
}

void toggleHeadlight() {
  headlightState = !headlightState;
  digitalWrite(PIN_HEADLIGHT, headlightState ? HIGH : LOW);
}

// ======================= WEB CONTROLLER UI =========================
const char PAGE_INDEX[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0, maximum-scale=1.0, user-scalable=no, viewport-fit=cover">
  <title>ESP32 Robot (Low-Power)</title>
  <style>
    * {
      box-sizing: border-box;
      user-select: none;
      -webkit-user-select: none;
      -webkit-touch-callout: none;
      touch-action: manipulation;
      margin: 0;
      padding: 0;
    }
    body {
      background: #0b0f19;
      color: #f1f5f9;
      font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
      min-height: 100vh;
      display: flex;
      flex-direction: column;
      align-items: center;
      justify-content: space-between;
      padding: 10px 14px 18px 14px;
      overflow-x: hidden;
    }
    header {
      width: 100%;
      max-width: 360px;
      display: flex;
      justify-content: space-between;
      align-items: center;
      padding: 4px 0 8px 0;
      border-bottom: 1px solid rgba(255, 255, 255, 0.08);
    }
    .brand {
      display: flex;
      align-items: center;
      gap: 8px;
      font-weight: 800;
      font-size: 1.0rem;
    }
    .brand span {
      color: #38bdf8;
    }
    .badge-status {
      font-size: 0.70rem;
      font-weight: 700;
      padding: 3px 9px;
      border-radius: 9999px;
      background: #064e3b;
      color: #34d399;
      letter-spacing: 0.5px;
    }

    /* TELEMETRY BAR */
    .status-bar {
      width: 100%;
      max-width: 360px;
      display: grid;
      grid-template-columns: 1fr 1fr;
      gap: 8px;
      margin: 6px 0;
    }
    .tele-card {
      background: rgba(30, 41, 59, 0.6);
      border: 1px solid rgba(255, 255, 255, 0.05);
      border-radius: 10px;
      padding: 6px 10px;
      display: flex;
      flex-direction: column;
      align-items: center;
    }
    .tele-card span {
      font-size: 0.65rem;
      color: #94a3b8;
      font-weight: 600;
    }
    .tele-val {
      font-size: 1.0rem;
      font-weight: 800;
      color: #38bdf8;
    }

    /* MODE TOGGLE */
    .mode-toggle-bar {
      display: flex;
      gap: 6px;
      width: 100%;
      max-width: 360px;
      margin-bottom: 6px;
      background: rgba(15, 23, 42, 0.85);
      padding: 4px;
      border-radius: 10px;
      border: 1px solid rgba(255, 255, 255, 0.08);
    }
    .mode-pill {
      flex: 1;
      display: flex;
      align-items: center;
      justify-content: center;
      gap: 6px;
      padding: 8px 4px;
      border: none;
      border-radius: 8px;
      font-size: 0.70rem;
      font-weight: 700;
      background: transparent;
      color: #94a3b8;
      cursor: pointer;
    }
    .mode-pill.active {
      background: #0284c7;
      color: #ffffff;
      box-shadow: 0 0 10px rgba(2, 132, 199, 0.5);
    }

    /* D-PAD GRID */
    .controller-area {
      width: 100%;
      max-width: 360px;
      display: flex;
      justify-content: center;
      align-items: center;
      margin: 6px 0;
    }
    .dpad-grid {
      display: grid;
      grid-template-columns: repeat(3, 72px);
      grid-template-rows: repeat(3, 72px);
      gap: 10px;
    }
    .pad-btn {
      background: #1e293b;
      border: 1px solid rgba(255, 255, 255, 0.1);
      border-radius: 16px;
      color: #f8fafc;
      font-size: 1.35rem;
      font-weight: bold;
      display: flex;
      flex-direction: column;
      align-items: center;
      justify-content: center;
      cursor: pointer;
      box-shadow: 0 4px 10px rgba(0, 0, 0, 0.4);
      transition: all 0.1s ease;
      touch-action: none;
    }
    .pad-btn span {
      font-size: 0.60rem;
      font-weight: 700;
      margin-top: 2px;
      color: #94a3b8;
    }
    .pad-btn:active {
      transform: scale(0.94);
      background: #38bdf8;
      color: #0b0f19;
    }
    .diag-btn {
      background: #151e2e;
      border-color: rgba(255, 255, 255, 0.05);
      font-size: 1.1rem;
    }
    .diag-btn span {
      font-size: 0.52rem;
    }
    .btn-stop {
      background: linear-gradient(135deg, #ef4444, #b91c1c);
      border-color: #f87171;
      color: #ffffff;
      box-shadow: 0 0 14px rgba(239, 68, 68, 0.5);
    }
    .btn-stop span {
      color: #fee2e2;
    }
    .pad-btn.driving-continuous {
      background: linear-gradient(135deg, #059669, #10b981) !important;
      border-color: #34d399 !important;
      color: #ffffff !important;
      box-shadow: 0 0 16px rgba(16, 185, 129, 0.7) !important;
      transform: scale(0.96);
    }

    /* SPEED SLIDER & ACTIONS */
    .bottom-controls {
      width: 100%;
      max-width: 360px;
      background: rgba(30, 41, 59, 0.5);
      border: 1px solid rgba(255, 255, 255, 0.06);
      border-radius: 14px;
      padding: 10px 12px;
    }
    .slider-row {
      display: flex;
      flex-direction: column;
      gap: 4px;
      margin-bottom: 10px;
    }
    .slider-header {
      display: flex;
      justify-content: space-between;
      font-size: 0.72rem;
      font-weight: 700;
      color: #cbd5e1;
    }
    .speed-slider {
      -webkit-appearance: none;
      width: 100%;
      height: 8px;
      border-radius: 4px;
      background: #0f172a;
      outline: none;
      cursor: pointer;
    }
    .speed-slider::-webkit-slider-thumb {
      -webkit-appearance: none;
      width: 24px;
      height: 24px;
      border-radius: 50%;
      background: #38bdf8;
      box-shadow: 0 0 10px rgba(56, 189, 248, 0.8);
      cursor: pointer;
      border: 2px solid #ffffff;
    }
    .actions-row {
      display: grid;
      grid-template-columns: 1fr 1fr;
      gap: 8px;
    }
    .act-btn {
      background: #1e293b;
      border: 1px solid rgba(255, 255, 255, 0.1);
      color: #cbd5e1;
      padding: 8px;
      border-radius: 8px;
      font-size: 0.80rem;
      font-weight: 700;
      cursor: pointer;
      display: flex;
      align-items: center;
      justify-content: center;
      gap: 6px;
    }
    .act-btn.active-light {
      background: #ca8a04;
      color: #fef08a;
      border-color: #facc15;
    }
    .shortcut-hint {
      font-size: 0.64rem;
      color: #64748b;
      text-align: center;
      margin-top: 6px;
    }
  </style>
</head>
<body>

  <!-- HEADER -->
  <header>
    <div class="brand">
      <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="#38bdf8" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">
        <rect x="2" y="7" width="20" height="13" rx="3"></rect>
        <path d="M12 7V3"></path>
        <circle cx="12" cy="3" r="1.5"></circle>
        <circle cx="6" cy="18" r="2"></circle>
        <circle cx="18" cy="18" r="2"></circle>
      </svg>
      <div><span>ESP32</span> LOW-POWER RC</div>
    </div>
    <div class="badge-status" id="connStatus">ONLINE</div>
  </header>

  <!-- TELEMETRY -->
  <div class="status-bar">
    <div class="tele-card">
      <span>ACTION</span>
      <span class="tele-val" id="teleAction">STOP</span>
    </div>
    <div class="tele-card">
      <span>SPEED (LOW CRAWL)</span>
      <span class="tele-val" id="teleSpeed">33%</span>
    </div>
  </div>

  <!-- DRIVE MODE SWITCHER -->
  <div class="mode-toggle-bar">
    <button class="mode-pill active" id="btnContinuous" onclick="switchMode(true)">
      CONTINUOUS RUN
    </button>
    <button class="mode-pill" id="btnMomentary" onclick="switchMode(false)">
      MOMENTARY (HOLD)
    </button>
  </div>

  <!-- D-PAD CONTROLLER -->
  <div class="controller-area">
    <div class="dpad-grid">
      <button class="pad-btn diag-btn" data-cmd="FL">↖<span>F-L</span></button>
      <button class="pad-btn" data-cmd="F">▲<span>FWD</span></button>
      <button class="pad-btn diag-btn" data-cmd="FR">↗<span>F-R</span></button>

      <button class="pad-btn" data-cmd="L">◀<span>LEFT</span></button>
      <button class="pad-btn btn-stop" data-cmd="S">⏹<span>STOP</span></button>
      <button class="pad-btn" data-cmd="R">▶<span>RIGHT</span></button>

      <button class="pad-btn diag-btn" data-cmd="BL">↙<span>B-L</span></button>
      <button class="pad-btn" data-cmd="B">▼<span>REV</span></button>
      <button class="pad-btn diag-btn" data-cmd="BR">↘<span>B-R</span></button>
    </div>
  </div>

  <!-- SPEED SLIDER & ACTIONS -->
  <div class="bottom-controls">
    <div class="slider-row">
      <div class="slider-header">
        <span>GENTLE SPEED (MAX 150)</span>
        <span id="sliderValDisplay">85 (33%)</span>
      </div>
      <input type="range" min="50" max="150" value="85" class="speed-slider" id="speedRange">
    </div>

    <div class="actions-row">
      <button class="act-btn" id="lightToggleBtn">
        <svg width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
          <circle cx="12" cy="12" r="5"></circle>
          <line x1="12" y1="1" x2="12" y2="3"></line>
          <line x1="12" y1="21" x2="12" y2="23"></line>
          <line x1="4.22" y1="4.22" x2="5.64" y2="5.64"></line>
          <line x1="18.36" y1="18.36" x2="19.78" y2="19.78"></line>
          <line x1="1" y1="12" x2="3" y2="12"></line>
          <line x1="21" y1="12" x2="23" y2="12"></line>
        </svg>
        Headlight
      </button>

      <button class="act-btn" id="emergencyBrakeBtn" style="color: #fca5a5;">
        <svg width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
          <polygon points="7.86 2 16.14 2 22 7.86 22 16.14 16.14 22 7.86 22 2 16.14 2 7.86 7.86 2"></polygon>
          <line x1="12" y1="8" x2="12" y2="12"></line>
          <line x1="12" y1="16" x2="12.01" y2="16"></line>
        </svg>
        Brake All
      </button>
    </div>

    <div class="shortcut-hint" id="modeHintText">
      Continuous Mode: Tap direction to drive continuously &bull; Tap STOP to halt
    </div>
  </div>

  <script>
    let isContinuous = true;
    let activeCommand = 'S';
    let heartbeatTimer = null;
    let currentSpeed = 85; // Low safe default

    const teleAction = document.getElementById('teleAction');
    const teleSpeed = document.getElementById('teleSpeed');
    const speedRange = document.getElementById('speedRange');
    const sliderValDisplay = document.getElementById('sliderValDisplay');
    const connStatus = document.getElementById('connStatus');
    const lightBtn = document.getElementById('lightToggleBtn');
    const btnContinuous = document.getElementById('btnContinuous');
    const btnMomentary = document.getElementById('btnMomentary');
    const modeHintText = document.getElementById('modeHintText');

    function switchMode(continuous) {
      isContinuous = continuous;
      btnContinuous.classList.toggle('active', isContinuous);
      btnMomentary.classList.toggle('active', !isContinuous);

      if (isContinuous) {
        modeHintText.innerHTML = "Continuous Mode: Tap direction to drive continuously &bull; Tap STOP to halt";
      } else {
        modeHintText.innerHTML = "Momentary Mode: Hold button to drive &bull; Release to brake immediately";
      }

      fetch(`/set_mode?continuous=${isContinuous ? 1 : 0}`).catch(() => {});

      if (!isContinuous && activeCommand !== 'S') {
        stopDrive();
      }
    }

    let abortController = null;
    function sendCommand(cmd, speedOverride) {
      const spd = speedOverride !== undefined ? speedOverride : currentSpeed;
      if (abortController) {
        abortController.abort();
      }
      abortController = new AbortController();

      fetch(`/cmd?dir=${cmd}&speed=${spd}&continuous=${isContinuous ? 1 : 0}`, {
        method: 'GET',
        cache: 'no-store',
        signal: abortController.signal
      })
      .then(res => res.json())
      .then(data => {
        connStatus.textContent = "ONLINE";
        connStatus.style.background = "#064e3b";
        connStatus.style.color = "#34d399";
        if (data.action) teleAction.textContent = data.action;
        if (data.speed !== undefined) {
          teleSpeed.textContent = Math.round((data.speed / 255) * 100) + '%';
        }
      })
      .catch(err => {
        if (err.name !== 'AbortError') {
          connStatus.textContent = "RECONNECTING";
          connStatus.style.background = "#7f1d1d";
          connStatus.style.color = "#fca5a5";
        }
      });
    }

    let speedThrottleTimer = null;
    let pendingSpeedValue = null;

    function dispatchLiveSpeed(val) {
      fetch(`/set_speed?val=${val}`, { method: 'GET', cache: 'no-store' })
        .then(res => res.json())
        .then(data => {
          if (data.speed !== undefined) {
            teleSpeed.textContent = Math.round((data.speed / 255) * 100) + '%';
          }
        })
        .catch(() => {});
    }

    function handleSpeedSliderChange(val) {
      currentSpeed = val;
      const pct = Math.round((currentSpeed / 255) * 100);
      sliderValDisplay.textContent = `${currentSpeed} (${pct}%)`;
      teleSpeed.textContent = `${pct}%`;

      pendingSpeedValue = currentSpeed;
      if (!speedThrottleTimer) {
        dispatchLiveSpeed(pendingSpeedValue);
        pendingSpeedValue = null;
        speedThrottleTimer = setTimeout(() => {
          speedThrottleTimer = null;
          if (pendingSpeedValue !== null) {
            dispatchLiveSpeed(pendingSpeedValue);
            pendingSpeedValue = null;
          }
        }, 150);
      }
    }

    speedRange.addEventListener('input', (e) => {
      handleSpeedSliderChange(parseInt(e.target.value));
    });

    speedRange.addEventListener('change', (e) => {
      dispatchLiveSpeed(parseInt(e.target.value));
    });

    function updateActiveButtonUI(cmd) {
      document.querySelectorAll('.pad-btn').forEach(b => {
        if (b.getAttribute('data-cmd') === cmd && cmd !== 'S' && isContinuous) {
          b.classList.add('driving-continuous');
        } else {
          b.classList.remove('driving-continuous');
        }
      });
    }

    function handleButtonPress(cmd) {
      if (cmd === 'S') {
        stopDrive();
        return;
      }

      if (isContinuous) {
        activeCommand = cmd;
        updateActiveButtonUI(cmd);
        sendCommand(cmd);
      } else {
        activeCommand = cmd;
        sendCommand(cmd);
        if (heartbeatTimer) clearInterval(heartbeatTimer);
        heartbeatTimer = setInterval(() => {
          if (activeCommand !== 'S') {
            sendCommand(activeCommand);
          }
        }, 250);
      }
    }

    function handleButtonRelease(cmd) {
      if (!isContinuous) {
        if (cmd !== 'S' && activeCommand === cmd) {
          stopDrive();
        }
      }
    }

    function stopDrive() {
      activeCommand = 'S';
      updateActiveButtonUI('S');
      if (heartbeatTimer) {
        clearInterval(heartbeatTimer);
        heartbeatTimer = null;
      }
      sendCommand('S');
    }

    const buttons = document.querySelectorAll('.pad-btn');
    buttons.forEach(btn => {
      const cmd = btn.getAttribute('data-cmd');

      btn.addEventListener('mousedown', (e) => {
        e.preventDefault();
        handleButtonPress(cmd);
      });

      const releaseMouse = () => {
        handleButtonRelease(cmd);
      };
      btn.addEventListener('mouseup', releaseMouse);
      btn.addEventListener('mouseleave', releaseMouse);

      btn.addEventListener('touchstart', (e) => {
        e.preventDefault();
        handleButtonPress(cmd);
      }, { passive: false });

      const releaseTouch = (e) => {
        handleButtonRelease(cmd);
      };
      btn.addEventListener('touchend', releaseTouch, { passive: false });
      btn.addEventListener('touchcancel', releaseTouch, { passive: false });
    });

    lightBtn.addEventListener('click', () => {
      fetch('/toggle_light')
        .then(res => res.json())
        .then(data => {
          if (data.light) {
            lightBtn.classList.add('active-light');
          } else {
            lightBtn.classList.remove('active-light');
          }
        });
    });

    document.getElementById('emergencyBrakeBtn').addEventListener('click', () => {
      stopDrive();
    });

    const keyMap = {
      'KeyW': 'F', 'ArrowUp': 'F',
      'KeyS': 'B', 'ArrowDown': 'B',
      'KeyA': 'L', 'ArrowLeft': 'L',
      'KeyD': 'R', 'ArrowRight': 'R',
      'KeyQ': 'FL', 'KeyE': 'FR',
      'KeyZ': 'BL', 'KeyC': 'BR',
      'Space': 'S'
    };

    window.addEventListener('keydown', (e) => {
      if (keyMap[e.code]) {
        e.preventDefault();
        handleButtonPress(keyMap[e.code]);
      }
    });

    window.addEventListener('keyup', (e) => {
      if (keyMap[e.code] && keyMap[e.code] !== 'S') {
        e.preventDefault();
        handleButtonRelease(keyMap[e.code]);
      }
    });

    // Polite keep-alive every 5 seconds to reduce RF activity
    setInterval(() => {
      fetch('/status', { cache: 'no-store' })
        .then(res => res.json())
        .then(data => {
          connStatus.textContent = "ONLINE";
          connStatus.style.background = "#064e3b";
          connStatus.style.color = "#34d399";
        })
        .catch(() => {
          connStatus.textContent = "OFFLINE";
          connStatus.style.background = "#7f1d1d";
          connStatus.style.color = "#fca5a5";
        });
    }, 5000);

    window.addEventListener('contextmenu', e => e.preventDefault());
  </script>
</body>
</html>
)rawliteral";

// ======================= HTTP REQUEST HANDLERS =====================
void handleRoot() {
  server.send(200, "text/html", PAGE_INDEX);
}

void handleSetMode() {
  if (server.hasArg("continuous")) {
    continuousMode = (server.arg("continuous") == "1" || server.arg("continuous") == "true");
    if (!continuousMode) {
      stopMotors();
    }
  }
  String json = "{\"status\":\"ok\",\"continuous\":" + String(continuousMode ? "true" : "false") + "}";
  server.send(200, "application/json", json);
}

void handleSetSpeed() {
  if (server.hasArg("val")) {
    liveAdjustSpeed(server.arg("val").toInt());
  }
  String json = "{\"status\":\"ok\",\"speed\":" + String(currentSpeed) + "}";
  server.send(200, "application/json", json);
}

void handleControl() {
  if (server.hasArg("continuous")) {
    continuousMode = (server.arg("continuous") == "1" || server.arg("continuous") == "true");
  }

  if (server.hasArg("speed")) {
    currentSpeed = constrain(server.arg("speed").toInt(), 50, MAX_SAFE_SPEED);
  }

  if (server.hasArg("dir")) {
    String dir = server.arg("dir");
    lastCommandTime = millis();

    if (dir == "F") {
      driveForward(currentSpeed);
    } else if (dir == "B") {
      driveBackward(currentSpeed);
    } else if (dir == "L") {
      driveSpinLeft(currentSpeed);
    } else if (dir == "R") {
      driveSpinRight(currentSpeed);
    } else if (dir == "FL") {
      driveForwardLeft(currentSpeed);
    } else if (dir == "FR") {
      driveForwardRight(currentSpeed);
    } else if (dir == "BL") {
      driveBackwardLeft(currentSpeed);
    } else if (dir == "BR") {
      driveBackwardRight(currentSpeed);
    } else {
      stopMotors();
    }
  }

  String json = "{\"status\":\"ok\",\"action\":\"" + lastAction + "\",\"speed\":" + String(currentSpeed) + ",\"continuous\":" + String(continuousMode ? "true" : "false") + "}";
  server.send(200, "application/json", json);
}

void handleToggleLight() {
  toggleHeadlight();
  String json = "{\"status\":\"ok\",\"light\":" + String(headlightState ? "true" : "false") + "}";
  server.send(200, "application/json", json);
}

void handleStatus() {
  String json = "{\"board\":\"" + String(BOARD_IDENTIFIER) +
                "\",\"action\":\"" + lastAction +
                "\",\"speed\":" + String(currentSpeed) +
                ",\"continuous\":" + String(continuousMode ? "true" : "false") +
                ",\"light\":" + String(headlightState ? "true" : "false") +
                ",\"uptime\":" + String(millis() / 1000) + "}";
  server.send(200, "application/json", json);
}

void handleNotFound() {
  if (server.uri() == "/favicon.ico") {
    server.send(204, "text/plain", "");
    return;
  }
  String host = server.hostHeader();
  if (host.length() > 0 && host.indexOf("192.168.4.1") < 0) {
    server.sendHeader("Location", "http://192.168.4.1/", true);
    server.send(302, "text/plain", "");
    return;
  }
  server.send(404, "text/plain", "404 Not Found");
}

// ======================= ARDUINO SETUP & LOOP ======================
void setup() {
  #if defined(ESP32)
    // 1. Slash CPU power consumption by ~40% (Drop from 240MHz to 160MHz)
    setCpuFrequencyMhz(160);

    // 2. Disable RTC hardware brownout detector
    WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0);
  #endif

  Serial.begin(115200);
  delay(200);
  Serial.println("\n\n==========================================");
  Serial.println(" ESP32 Robot Car - Low Speed & Anti-Reset ");
  Serial.println("==========================================");
  Serial.print("Target Hardware: ");
  Serial.println(BOARD_IDENTIFIER);
  Serial.print("Default Safe Crawl Speed: ");
  Serial.println(currentSpeed);

  // Initialize motor pins safely to LOW first
  digitalWrite(PIN_IN1, LOW);
  pinMode(PIN_IN1, OUTPUT);
  digitalWrite(PIN_IN2, LOW);
  pinMode(PIN_IN2, OUTPUT);
  digitalWrite(PIN_IN3, LOW);
  pinMode(PIN_IN3, OUTPUT);
  digitalWrite(PIN_IN4, LOW);
  pinMode(PIN_IN4, OUTPUT);

  pinMode(PIN_HEADLIGHT, OUTPUT);
  digitalWrite(PIN_HEADLIGHT, LOW);

  // Initialize PWM on D14 (ENA) and D32 (ENB)
  initMotorPWM();
  stopMotors();

  // Setup Wi-Fi Access Point without wiping or resetting Wi-Fi subsystem
  Serial.println("[*] Initializing Wi-Fi Access Point...");
  WiFi.persistent(false);
  delay(50);

  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(apIP, apIP, apNetmask);
  WiFi.softAP(AP_SSID, AP_PASS, 1, 0, 4);

  #if defined(ESP32)
    WiFi.setSleep(false);
    // Lower RF power to 7dBm to cut Wi-Fi current draw from 500mA down to ~110mA
    WiFi.setTxPower(WIFI_POWER_7dBm);
  #elif defined(ESP8266)
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
    WiFi.setOutputPower(10.0);
  #endif

  // Start Captive Portal DNS
  dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
  dnsServer.start(53, "*", apIP);
  Serial.println("[OK] Captive Portal DNS active on port 53");

  // Immediate 204 response to captive portal probes (avoids redirect floods)
  server.on("/generate_204", HTTP_GET, [](){ server.send(204, "text/plain", ""); });
  server.on("/gen_204", HTTP_GET, [](){ server.send(204, "text/plain", ""); });
  server.on("/hotspot-detect.html", HTTP_GET, handleRoot);
  server.on("/ncsi.txt", HTTP_GET, [](){ server.send(200, "text/plain", "Microsoft NCSI"); });

  // Standard endpoints
  server.on("/", HTTP_GET, handleRoot);
  server.on("/cmd", HTTP_GET, handleControl);
  server.on("/set_speed", HTTP_GET, handleSetSpeed);
  server.on("/set_mode", HTTP_GET, handleSetMode);
  server.on("/toggle_light", HTTP_GET, handleToggleLight);
  server.on("/status", HTTP_GET, handleStatus);
  server.onNotFound(handleNotFound);

  server.begin();
  Serial.println("[OK] Web Server listening on port 80");
  Serial.print(">> Connect phone to SSID: ");
  Serial.println(AP_SSID);
  Serial.print(">> Open URL: http://");
  Serial.println(WiFi.softAPIP());
}

void loop() {
  dnsServer.processNextRequest();
  server.handleClient();

  // Ultra-gentle speed ramping (No current spikes)
  updatePwmRamp();

  if (!continuousMode && isMoving && (millis() - lastCommandTime > WATCHDOG_TIMEOUT_MS)) {
    Serial.println("[WATCHDOG] Touch released in momentary mode. Braking.");
    stopMotors();
  }
}
