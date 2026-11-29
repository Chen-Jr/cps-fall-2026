#include <Arduino.h>
#include <esp_timer.h>
#include <driver/gpio.h>
#include <cstring>

// Separate USB commissioning sketch. DFR0643: NO mode; SEN0508: LOW means water.
constexpr uint8_t PUMP_PIN = 25, LEVEL_PIN = 26;
constexpr uint32_t MAX_PULSE_MS = 5000;
esp_timer_handle_t pumpTimer = nullptr;
portMUX_TYPE pumpMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool timerExpired = false;
bool timerReady = false, pumping = false, overflow = false;
uint32_t deadlineMs = 0;
char line[32]{};
size_t lineLength = 0;

bool waterPresent() { return digitalRead(LEVEL_PIN) == LOW; }

void timerOff(void*) {
  portENTER_CRITICAL(&pumpMux);
  gpio_set_level(static_cast<gpio_num_t>(PUMP_PIN), 0);
  timerExpired = true;
  portEXIT_CRITICAL(&pumpMux);
}

void outputOff(const char* reason) {
  portENTER_CRITICAL(&pumpMux);
  gpio_set_level(static_cast<gpio_num_t>(PUMP_PIN), 0);
  pumping = false;
  timerExpired = false;
  portEXIT_CRITICAL(&pumpMux);
  if (pumpTimer) esp_timer_stop(pumpTimer);
  Serial.print("OFF: "); Serial.println(reason);
}

// Strict decimal parser. Bound the value before multiplication to prevent overflow.
bool parsePulse(const char* input, uint32_t& duration) {
  if (std::strncmp(input, "pulse ", 6) != 0 || input[6] == '\0') return false;
  uint32_t value = 0;
  for (const char* digit = input + 6; *digit; ++digit) {
    if (*digit < '0' || *digit > '9') return false;
    const uint32_t n = uint32_t(*digit - '0');
    if (value > (MAX_PULSE_MS - n) / 10) return false;
    value = value * 10 + n;
  }
  if (value == 0 || value > MAX_PULSE_MS) return false;
  duration = value;
  return true;
}

void checkPump() {
  if (!pumping) return;
  if (!waterPresent()) outputOff("reservoir dry or level input disconnected");
  else if (timerExpired || int32_t(millis() - deadlineMs) >= 0) outputOff("pulse complete");
}

void command(const char* input) {
  if (std::strcmp(input, "stop") == 0) { outputOff("USB stop"); return; }
  uint32_t duration = 0;
  if (!parsePulse(input, duration)) {
    Serial.println("Use pulse N (1..5000 ms), or stop. End with newline."); return;
  }
  if (pumping) { Serial.println("Rejected: pump already ON"); return; }
  if (!timerReady) { Serial.println("Rejected: OFF timer unavailable"); return; }
  if (!waterPresent()) { Serial.println("Rejected: reservoir dry or level input disconnected"); return; }
  timerExpired = false;
  deadlineMs = millis() + duration;
  if (esp_timer_start_once(pumpTimer, uint64_t(duration) * 1000) != ESP_OK) {
    outputOff("OFF timer failed"); return;
  }
  if (!waterPresent()) { outputOff("reservoir dry before start"); return; }
  // Timer is armed before power is applied. A callback that already fired keeps OFF.
  portENTER_CRITICAL(&pumpMux);
  if (!timerExpired) {
    pumping = true;
    gpio_set_level(static_cast<gpio_num_t>(PUMP_PIN), 1);
  }
  portEXIT_CRITICAL(&pumpMux);
  if (!pumping) { outputOff("deadline passed before start"); return; }
  Serial.print("ON: "); Serial.print(duration);
  Serial.print(" ms; OFF deadline millis="); Serial.println(deadlineMs);
}

void setup() {
  digitalWrite(PUMP_PIN, LOW); pinMode(PUMP_PIN, OUTPUT);
  pinMode(LEVEL_PIN, INPUT_PULLUP);
  Serial.begin(115200);
  esp_timer_create_args_t args{};
  args.callback = timerOff; args.name = "pump_test_off";
  timerReady = esp_timer_create(&args, &pumpTimer) == ESP_OK;
  Serial.println("Pump calibration; boot OFF; USB Serial 115200.");
  Serial.println("Use pulse N (1..5000 ms), or stop. End with newline.");
  if (!timerReady) Serial.println("Inhibited: OFF timer unavailable");
}

void loop() {
  checkPump();
  // Bound input work so continuous USB traffic cannot starve water-level checks.
  for (uint8_t count = 0; count < 64 && Serial.available(); ++count) {
    const char input = char(Serial.read());
    if (input == '\n' || input == '\r') {
      if (overflow) Serial.println("Rejected: command exceeds 31 characters");
      else if (lineLength) { line[lineLength] = '\0'; command(line); }
      lineLength = 0; overflow = false;
    } else if (!overflow) {
      // Reject binary/control input rather than silently truncating at an embedded NUL.
      if (input < 32 || input > 126 || lineLength == sizeof(line) - 1) overflow = true;
      else line[lineLength++] = input;
    }
    checkPump();
  }
  delay(1);
}

