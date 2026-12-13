// Automatic bathroom extractor
//
// Wakes from deep sleep periodically, checks light and humidity.
// Fan starts when: light is on AND (humidity rose by RISE_TRIGGER_RH within the window
//                  OR humidity >= ABS_TRIGGER_RH).
// Fan stops when:  humidity <= min(humidity before the rise + STOP_MARGIN_RH, STOP_MAX_RH) (after MIN_RUN),
//                  or MAX_RUN elapsed, or the light has been off for DARK_STOP_MS, or battery too low
//                  (BATT_RUN_LOW_COUNT readings in a row below BATT_RUN_CUTOFF_V).
// The ESP stays awake (WiFi off) while the fan runs: GPIOs are not held during deep sleep.
//
// Built-in LED (D4): solid while the fan runs. Battery low: blinks while the fan runs, and flashes
//                  briefly on every wake-up when idle (the LED is off during deep sleep).
//
// Wiring: see WIRING.md / wiring.html. D0 (GPIO16) MUST be wired to RST for deep sleep wake-up.

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <DHT.h>

// ---------------------------------------------------------------- Pins
constexpr uint8_t PIN_FAN        = D1;  // GPIO5  -> 1k -> 2N2222 base (HIGH = fan on)
constexpr uint8_t PIN_LIGHT      = D5;  // GPIO14 <- LDR / 100k divider (HIGH = light)
constexpr uint8_t PIN_SENSOR_PWR = D6;  // GPIO12 -> powers the LDR (and the DHT22 if not on 3V3)
constexpr uint8_t PIN_DHT        = D2;  // GPIO4  -> DHT22 data (existing soldered board)
constexpr uint8_t PIN_LED        = LED_BUILTIN;  // D4 / GPIO2, on-board blue LED (LOW = LED on)
// A0 <- battery through the existing 2-resistor divider (board also has 220k/100k)

// ---------------------------------------------------------------- Settings
constexpr bool     LIGHT_ACTIVE_LOW = false; // D6 -> LDR -> D5 -> 100k -> GND: HIGH when bright

constexpr uint32_t SLEEP_DARK_S     = 60;    // light off: only light is checked
constexpr uint32_t SLEEP_LIGHT_S    = 30;    // light on: humidity is sampled
constexpr uint32_t SLEEP_LOW_BATT_S = 3600;  // battery empty: check again every hour

constexpr uint8_t  RISE_WINDOW      = 10;    // samples kept (10 x 30 s = 5 min)
constexpr float    RISE_TRIGGER_RH  = 5.0f;  // %RH rise within the window -> start
// RH at or above this -> start, whatever the rise (room nearly saturated).
// Don't set it at or below the room's normal humidity: the fan would start on every light-on.
constexpr float    ABS_TRIGGER_RH   = 95.0f;
constexpr float    STOP_MARGIN_RH   = 10.0f; // stop when RH <= start RH + margin...
constexpr float    STOP_MAX_RH      = 75.0f; // ...capped at this, so a humid baseline still gets a real run

constexpr uint32_t MIN_RUN_MS            = 5UL * 60 * 1000;
constexpr uint32_t MAX_RUN_MS            = 45UL * 60 * 1000;
constexpr uint32_t RUN_CHECK_INTERVAL_MS = 10UL * 1000;
constexpr uint32_t DARK_STOP_MS          = 10UL * 60 * 1000; // light off this long -> fan stops
constexpr uint32_t COOLDOWN_AFTER_RUN_S     = 10UL * 60; // avoids restart on the post-run rebound
constexpr uint32_t COOLDOWN_AFTER_TIMEOUT_S = 30UL * 60;

constexpr float    BATT_LOW_V       = 3.40f; // below: fan is not started
constexpr float    BATT_CUTOFF_V    = 3.20f; // fan off: below this -> long sleep
// Fan on: the cell sags ~0.1-0.3 V under the ~0.6 A load and the boost adds ADC noise,
// so use a lower threshold and require several low readings in a row (1 reading every 10 s).
constexpr float    BATT_RUN_CUTOFF_V  = 3.00f;
constexpr uint8_t  BATT_RUN_LOW_COUNT = 3;
// LED "battery low" warning. Fan off: below BATT_LOW_V (the fan won't start any more).
// Fan on: below BATT_RUN_LOW_V under load (~BATT_LOW_V at rest once the sag is added).
constexpr float    BATT_RUN_LOW_V   = 3.20f;
// Battery V = ADC/1024 * BATT_FULL_SCALE_V + BATT_OFFSET_V.
// Starting values taken from the old ESPHome config (multiply: 6.6, offset: 0.1).
// Calibrate: measure the battery with a multimeter and adjust these values.
constexpr float    BATT_FULL_SCALE_V = 6.60f;
constexpr float    BATT_OFFSET_V     = 0.10f;

constexpr uint32_t LIGHT_SETTLE_MS  = 5;
// true: DHT22 VCC wired to 3V3 (existing board), always powered -> no warm-up, ~50 uA more in sleep.
// false: DHT22 VCC wired to D6, powered only while awake -> needs DHT_WARMUP_MS after power-up.
constexpr bool     DHT_ALWAYS_POWERED = true;
constexpr uint32_t DHT_WARMUP_MS    = 2000;  // DHT22 needs ~2 s after power-up
constexpr uint32_t DHT_INTERVAL_MS  = 2100;  // DHT22: min. time between two reads

constexpr uint32_t LED_BLINK_MS     = 500;   // fan on + battery low: 500 ms on / 500 ms off
constexpr uint32_t LED_FLASH_MS     = 60;    // fan off + battery low: min. flash length per wake-up

// ---------------------------------------------------------------- Logging
#ifdef DEBUG_LOG
  #define LOG(...) Serial.printf(__VA_ARGS__)
#else
  #define LOG(...) do {} while (0)
#endif

// ---------------------------------------------------------------- State kept across deep sleep
constexpr uint32_t RTC_MAGIC = 0xE7A0C703;

struct RtcState {
  uint32_t magic;
  uint32_t lastSleepS;
  uint32_t cooldownS;
  uint32_t count;
  uint32_t head;
  float    history[RISE_WINDOW];
  uint32_t crc;
};
static_assert(sizeof(RtcState) % 4 == 0, "RTC memory is accessed in 32-bit words");

static RtcState state;
static DHT dht(PIN_DHT, DHT22);
static bool     ledFlash = false;   // low-battery flash on this wake-up
static uint32_t ledFlashStart = 0;  // millis() when it started

static uint32_t crc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xFFFFFFFF;
  while (len--) {
    crc ^= *data++;
    for (uint8_t i = 0; i < 8; i++) crc = (crc >> 1) ^ (0xEDB88320 & -(crc & 1));
  }
  return ~crc;
}

static uint32_t stateCrc() {
  return crc32(reinterpret_cast<const uint8_t*>(&state), offsetof(RtcState, crc));
}

static void loadState() {
  ESP.rtcUserMemoryRead(0, reinterpret_cast<uint32_t*>(&state), sizeof(state));
  if (state.magic != RTC_MAGIC || state.crc != stateCrc() || state.count > RISE_WINDOW ||
      state.head >= RISE_WINDOW) {
    memset(&state, 0, sizeof(state));
    state.magic = RTC_MAGIC;
    LOG("RTC state initialised\n");
  }
}

static void saveState() {
  state.crc = stateCrc();
  ESP.rtcUserMemoryWrite(0, reinterpret_cast<uint32_t*>(&state), sizeof(state));
}

// ---------------------------------------------------------------- Humidity history
static void historyClear() {
  state.count = 0;
  state.head = 0;
}

static void historyPush(float rh) {
  state.history[state.head] = rh;
  state.head = (state.head + 1) % RISE_WINDOW;
  if (state.count < RISE_WINDOW) state.count++;
}

// Lowest humidity in the window = the level before the rise. NAN if empty.
static float historyMin() {
  float m = NAN;
  for (uint32_t i = 0; i < state.count; i++) {
    if (isnan(m) || state.history[i] < m) m = state.history[i];
  }
  return m;
}

// ---------------------------------------------------------------- Hardware helpers
static float readBatteryV() {
  uint32_t sum = 0;
  for (uint8_t i = 0; i < 8; i++) {
    sum += analogRead(A0);
    delay(2);
  }
  return (sum / 8.0f) * BATT_FULL_SCALE_V / 1024.0f + BATT_OFFSET_V;
}

static void sensorsPower(bool on) {
  if (on) {
    pinMode(PIN_SENSOR_PWR, OUTPUT);
    digitalWrite(PIN_SENSOR_PWR, HIGH);
  } else {
    digitalWrite(PIN_SENSOR_PWR, LOW);
    if (!DHT_ALWAYS_POWERED) pinMode(PIN_DHT, INPUT);  // no internal pull-up feeding the unpowered sensor
  }
}

static bool isLightOn() {
  const bool level = digitalRead(PIN_LIGHT);
  return LIGHT_ACTIVE_LOW ? !level : level;
}

static float readHumidity() {
  float rh = dht.readHumidity(true);
  if (isnan(rh)) {
    delay(DHT_INTERVAL_MS);
    rh = dht.readHumidity(true);
  }
  return rh;
}

static void led(bool on) { digitalWrite(PIN_LED, on ? LOW : HIGH); }  // built-in LED is active LOW

// Waits ms milliseconds. LED solid on, or blinking when the battery is low.
static void waitWithLed(uint32_t ms, bool battLow) {
  const uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    led(!battLow || ((millis() / LED_BLINK_MS) % 2 == 0));
    delay(20);
  }
}

[[noreturn]] static void goToSleep(uint32_t seconds) {
  digitalWrite(PIN_FAN, LOW);
  if (ledFlash) {  // make the low-battery flash long enough to be seen
    const uint32_t lit = millis() - ledFlashStart;
    if (lit < LED_FLASH_MS) delay(LED_FLASH_MS - lit);
  }
  led(false);
  sensorsPower(false);
  state.lastSleepS = seconds;
  saveState();
  LOG("Sleeping %u s\n", seconds);
#ifdef DEBUG_LOG
  Serial.flush();
#endif
  ESP.deepSleep(static_cast<uint64_t>(seconds) * 1000000ULL, WAKE_RF_DISABLED);
  for (;;) delay(1000);
}

// ---------------------------------------------------------------- Fan control
enum class StopReason { Humidity, Timeout, Dark, LowBattery };

static StopReason runFan(float startRh) {
  const float stopRh = min(startRh + STOP_MARGIN_RH, STOP_MAX_RH);
  const uint32_t t0 = millis();
  uint32_t darkSince = 0;
  bool dark = false;
  uint8_t battLowCount = 0;
  bool battLow = false;
  StopReason reason;

  digitalWrite(PIN_FAN, HIGH);
  led(true);
  LOG("Fan ON  (start %.1f%%, stop at <= %.1f%%)\n", startRh, stopRh);

  for (;;) {
    waitWithLed(RUN_CHECK_INTERVAL_MS, battLow);
    const uint32_t elapsed = millis() - t0;

    if (elapsed >= MAX_RUN_MS) { reason = StopReason::Timeout; break; }

    const float vbat = readBatteryV();
    battLow = vbat < BATT_RUN_LOW_V;
    if (vbat < BATT_RUN_CUTOFF_V) {
      battLowCount++;
      LOG("  battery low under load: %.2fV (%u/%u)\n", vbat, battLowCount, BATT_RUN_LOW_COUNT);
      if (battLowCount >= BATT_RUN_LOW_COUNT) { reason = StopReason::LowBattery; break; }
    } else {
      battLowCount = 0;
    }

    // Light off continuously for DARK_STOP_MS -> stop. Light back on resets the timer.
    if (isLightOn()) {
      if (dark) LOG("  light back on\n");
      dark = false;
    } else if (!dark) {
      dark = true;
      darkSince = millis();
      LOG("  light off, fan stops in %u s if it stays dark\n", DARK_STOP_MS / 1000);
    } else if (millis() - darkSince >= DARK_STOP_MS) {
      reason = StopReason::Dark;
      break;
    }

    const float rh = readHumidity();
    LOG("  %4us  RH %.1f%%  batt %.2fV\n", elapsed / 1000, rh, vbat);
    if (!isnan(rh) && elapsed >= MIN_RUN_MS && rh <= stopRh) {
      reason = StopReason::Humidity;
      break;
    }
  }

  digitalWrite(PIN_FAN, LOW);
  led(false);
  LOG("Fan OFF (%s) after %u s\n",
      reason == StopReason::Humidity ? "humidity" :
      reason == StopReason::Timeout  ? "max runtime" :
      reason == StopReason::Dark     ? "dark" : "low battery",
      (millis() - t0) / 1000);
  return reason;
}

// ---------------------------------------------------------------- Main
void setup() {
  pinMode(PIN_FAN, OUTPUT);
  digitalWrite(PIN_FAN, LOW);
  pinMode(PIN_LIGHT, INPUT);
  pinMode(PIN_LED, OUTPUT);
  led(false);

  WiFi.persistent(false);
  WiFi.mode(WIFI_OFF);
  WiFi.forceSleepBegin();
  delay(1);

#ifdef DEBUG_LOG
  Serial.begin(115200);
  Serial.println();
#endif

  loadState();
  state.cooldownS = state.cooldownS > state.lastSleepS ? state.cooldownS - state.lastSleepS : 0;
  state.lastSleepS = 0;

  const float vbat = readBatteryV();
  LOG("Battery %.2f V, cooldown %u s\n", vbat, state.cooldownS);
  if (vbat < BATT_LOW_V) {  // flash: on now, off in goToSleep(). The fan can't start at this voltage.
    led(true);
    ledFlash = true;
    ledFlashStart = millis();
  }
  if (vbat < BATT_CUTOFF_V) {
    historyClear();
    goToSleep(SLEEP_LOW_BATT_S);
  }

  sensorsPower(true);
  delay(LIGHT_SETTLE_MS);
  if (!isLightOn()) {
    LOG("Dark\n");
    historyClear();  // baseline is rebuilt once the light is switched on
    goToSleep(SLEEP_DARK_S);
  }

  if (!DHT_ALWAYS_POWERED) delay(DHT_WARMUP_MS);
  dht.begin();
  // The DHT22 answers a read with the result of the PREVIOUS measurement, then starts a new one.
  // It isn't read in the dark, so on the first reading after the light comes on that value can be
  // hours old (often from the end of the last shower). Used as is, it gave a false baseline (fan
  // started on the next reading) or a false high reading (absolute trigger). Read twice instead:
  // the first read only starts a fresh measurement.
  if (state.count == 0) {
    const float stale = readHumidity();
    LOG("DHT22 stale value %.1f%% discarded\n", stale);
    delay(DHT_INTERVAL_MS);
  }
  const float rh = readHumidity();
  if (isnan(rh)) {
    LOG("DHT22 read failed\n");
    goToSleep(SLEEP_LIGHT_S);
  }

  const float baseline = historyMin();
  historyPush(rh);
  const float rise = isnan(baseline) ? 0.0f : rh - baseline;
  LOG("Light on, RH %.1f%%, baseline %.1f%%, rise %.1f\n", rh, baseline, rise);

  if (rise >= RISE_TRIGGER_RH || rh >= ABS_TRIGGER_RH) {
    if (state.cooldownS > 0) {
      LOG("Start condition met but in cooldown\n");
    } else if (vbat < BATT_LOW_V) {
      LOG("Start condition met but battery too low\n");
    } else {
      // No history yet (first reading, absolute trigger): use the current reading as start humidity.
      const StopReason reason = runFan(isnan(baseline) ? rh : baseline);
      historyClear();
      if (reason == StopReason::LowBattery) goToSleep(SLEEP_LOW_BATT_S);
      state.cooldownS = reason == StopReason::Timeout ? COOLDOWN_AFTER_TIMEOUT_S
                                                      : COOLDOWN_AFTER_RUN_S;
    }
  }

  goToSleep(SLEEP_LIGHT_S);
}

void loop() {}
