# Automatic bathroom extractor

A battery-powered bathroom fan that switches itself on when someone showers and off once the air has dried.

A Wemos D1 mini (ESP8266) spends most of its time in deep sleep. It wakes up regularly, checks whether the
bathroom light is on and, if it is, measures the humidity. When the humidity rises quickly while the light is on,
it powers a 12 V fan through a boost converter. When the humidity has come back down, it stops the fan.

- **No WiFi.** The radio stays off on every boot, which saves battery.
- **Runs on one 18650 cell**, charged over USB through a TP4056 module. A charge lasts about 2–4 months on standby,
  or about 6–10 showers.
- **Reuses the board** from an earlier ESPHome humidity sensor: the DHT22, the battery divider on A0, and the D0–RST wire.

## Hardware

| Part | Role |
|---|---|
| Wemos D1 mini (ESP8266) | Controller, deep sleep between checks |
| DHT22 / AM2302 | Humidity sensor (D2) |
| LDR (GL5528) + 100 kΩ | Light detector (powered from D6, read on D5) |
| LED + 470 Ω | Status LED (D7): fan state, cooldown, battery, sensor error |
| 2N2222 + NDP6020P P-MOSFET | Fan switch (driven from D1) |
| MT3608 / XL6009 boost | Battery voltage → 12 V for the fan |
| JMC 0925-12LMB | 12 V 0.15 A fan |
| 18650 + TP4056 (with protection) | Power and USB charging |

### Wiring

![Wiring schematic](docs/wiring.png)

The schematic comes from [wiring.html](wiring.html). Open that file in a browser for the interactive version:
click a net to highlight it. [WIRING.md](WIRING.md) has the same wiring as text, the full parts list, power
consumption figures, commissioning steps and safety notes.

> ⚠️ **Never plug USB into the D1 mini while the power switch (SW1) is ON.** USB 5 V would charge the battery
> with no charge control. Switch SW1 off before flashing or debugging over USB.

## How the timing works

The ESP8266 cannot hold a GPIO pin during deep sleep, so the firmware has two modes:

- **Idle:** wake up, take a quick measurement, go back to deep sleep. A few humidity readings are kept in RTC
  memory, which survives deep sleep.
- **Fan running:** stay awake (WiFi still off), keep D1 HIGH, and check the sensors every 10 s
  (the light is watched continuously).

### 1. Wake-up interval

What happens on each wake-up depends on the battery and the light:

| Condition on wake-up | What the firmware does | Next wake-up |
|---|---|---|
| Battery < 3.20 V | Nothing. The humidity history is cleared. | **1 h** |
| Light **off** | Only the light is checked. The DHT22 is not read. The humidity history is cleared. | **60 s** |
| Light **on** | The humidity is read and added to the history. The firmware checks whether to start the fan. | **30 s** |

When the light is off, the board is awake for only ~0.2 s. Humidity is not tracked in the dark, so the fan
never starts while the light is off.

### 2. When the fan starts (light on)

While the light is on, the last **10 humidity readings** are kept. At one reading every 30 s, that covers
about **5 minutes**. The fan starts when **all** of these are true:

1. The light is on.
2. **Either** the current humidity is **at least 5 %RH above the lowest reading in that window** (that lowest
   reading is the "baseline", the humidity before the shower started), **or** it is **95 %RH or more**
   (room nearly saturated). The second rule only covers a room so humid that there is no room left for a 5 %RH rise.
   Don't lower it to the room's normal humidity: the fan would start every time the light is switched on.
3. Rule 2 holds on **3 readings in a row** (~1 min). A single spike or glitch doesn't start the fan: a reading
   that doesn't meet the rule resets the count.
4. The fan is not in a cooldown period (see below).
5. The battery is at **3.40 V** or more.

Notes:

- The DHT22 always answers with the result of its *previous* measurement. On the first wake-up with the light on,
  that value dates from the last time it was read (possibly hours ago), so the firmware reads it twice, 2 s
  apart, and drops the first value. This keeps the board awake ~2 s longer once per light-on.
- The first reading after the light comes on only sets the baseline. A start from a rise therefore needs the
  baseline plus 3 readings, i.e. the light has to be on for at least ~1.5 min.
- During a cooldown or with a low battery the count keeps going: if the rule still holds when the cooldown
  ends, the fan starts on that reading.
- The window slides. A slow humidity change spread over more than ~5 min (weather, an open window) does not
  start the fan. A shower, which raises humidity quickly, does.
- Switching the light off clears the history and the count. When the light comes back on, a new baseline is built from scratch.
- Because readings are taken every 30 s, the fan starts ~1–1.5 min after the rise first reaches 5 %RH.

### 3. When the fan stops

While the fan runs, the firmware checks the sensors every **10 s**. It stops the fan on the **first** of these:

| Stop rule | Condition | Cooldown afterwards |
|---|---|---|
| **Air is dry** | Humidity ≤ the stop target, and the fan has run for at least **5 min**. The stop target is baseline + **10 %RH**, capped at **75 %RH**. | 10 min |
| **Light off** | The light has been off **continuously for 10 min**. If the light comes back on, this timer resets. | 10 min |
| **Light on then off** | While the fan runs, the light is switched on and then off again in **less than 2 min**. The fan stops at once. | 10 min |
| **Maximum runtime** | The fan has run for **45 min** | **30 min** |
| **Battery empty** | **3 readings in a row** (30 s) below **3.00 V** | None. The firmware sleeps for 1 h instead. |

The fan always runs for at least 5 min, unless one of the light rules, the maximum-runtime rule or the battery rule stops it first.

The cap on the stop target matters when the baseline is already high: with a 90 % baseline, baseline + 10 would
be 100 %, and the fan would stop as soon as the 5 minutes were up. The battery rule uses a lower threshold than at
rest (3.00 V instead of 3.20 V) and needs 3 readings in a row, because the cell's voltage drops under the fan's
~0.6 A load and the boost converter adds noise to the A0 reading.

The light-off rule handles the common case: someone showers, leaves, and switches the light off. The fan keeps
drying the room for up to 10 more minutes, then stops even if the humidity is still above the target. This saves
battery.

The light on-then-off rule is a way to stop the fan by hand: with the light off and the fan still running, switch
the light on for at least 2 s, then off. A short visit to the bathroom has the same effect. Only a switch-on during the
run counts: switching off the light that was already on when the fan started begins the normal 10 min timer.
Changes shorter than 1.5 s are ignored, so that flicker or the status LED's slow blink can't stop the fan.

### 4. Cooldown

After the fan stops, the humidity history is cleared and the fan cannot start again during a cooldown period.
This prevents a restart from the humidity "rebound" that often follows a run.

- **10 min** after a normal stop (air dry, light off, or light on then off).
- **30 min** after the 45-minute maximum. If the humidity never came down, running again straight away would
  only drain the battery.

The cooldown keeps counting down across deep sleeps, whether the light is on or off.

### 5. Status LED

An external LED on D7 (through a 470 Ω resistor to GND). Mount it on the box so it can be seen from outside.

The ESP8266 can't drive the LED during deep sleep. So the LED shows a continuous pattern only while the fan
runs (the board stays awake then). When the fan is off, it can only flash a short code each time the board wakes
up, and it does so **only when the light is on**: in the dark nobody sees it, and each code keeps the board awake
a little longer.

**Fan running** (continuous):

| LED | Meaning |
|---|---|
| Solid | The fan is running |
| Slow blink (1 s on, 1 s off) | The fan is running, the light is off: it stops after 10 min if the light stays off |
| Fast blink (4 per second) | The fan is running and the battery is low under load (< **3.40 V**). Takes priority over the slow blink. |

**Fan off** (a code on each wake-up with the light on, i.e. every 30 s):

| LED | Meaning |
|---|---|
| Off | Waiting, all OK |
| 2 short flashes | Cooldown: the fan can't restart yet |
| 3 short flashes | Battery low (< **3.60 V**): charge soon. The fan still starts down to **3.40 V**; below that it won't. |
| 1 long flash (1 s) | Battery too low (< **3.20 V**): the board only wakes once an hour, so this is rarely seen. Charge now. |
| 5 fast flashes | Humidity sensor (DHT22) read failed: check the sensor and its wiring |

When several apply, the most important one is shown: sensor error, then battery too low, then battery low, then
cooldown.

Short flashes are 100 ms on, 200 ms off, so they are easy to count. A 3-flash code keeps the board awake ~0.9 s
longer, only while the light is on, so it costs almost nothing.

### Example: a typical shower

```
t = 0:00   Light on. RH 55 %  → baseline 55 %, sleep 30 s
t = 0:30   RH 56 %            → rise +1, sleep 30 s
t = 3:00   RH 61 %            → rise +6 ≥ 5  (1/3)
t = 3:30   RH 63 %            → rise +8 ≥ 5  (2/3)
t = 4:00   RH 66 %            → rise +11 ≥ 5 (3/3) → FAN ON  (stop target: 55 + 10 = 65 %)
t = 4:10…  RH climbs to ~85 % during the shower, then falls
t = 15:00  Light switched off → light-off timer starts
t = 22:40  RH 65 %            → air dry (run > 5 min)  → FAN OFF, 10 min cooldown
           (if RH had still been above 65 % at t = 25:00, the light-off rule would have stopped it then)
```

### Tuning

All thresholds are constants at the top of [src/main.cpp](src/main.cpp):

| Constant | Default | Meaning |
|---|---|---|
| `SLEEP_DARK_S` | 60 s | Wake-up interval with the light off |
| `SLEEP_LIGHT_S` | 30 s | Wake-up interval with the light on (also the humidity sample rate) |
| `SLEEP_LOW_BATT_S` | 3600 s | Wake-up interval when the battery is empty |
| `RISE_WINDOW` | 10 samples | Size of the humidity window (× `SLEEP_LIGHT_S` ≈ 5 min) |
| `RISE_TRIGGER_RH` | 5 %RH | Rise above the baseline that starts the fan |
| `ABS_TRIGGER_RH` | 95 %RH | Humidity that starts the fan whatever the rise |
| `START_CONFIRM_COUNT` | 3 | Readings in a row that must meet the start rule before the fan starts |
| `STOP_MARGIN_RH` | 10 %RH | The fan stops once humidity ≤ baseline + this value… |
| `STOP_MAX_RH` | 75 %RH | …with the stop target capped at this value |
| `MIN_RUN_MS` | 5 min | Minimum run time before the humidity rule can stop the fan |
| `MAX_RUN_MS` | 45 min | Maximum run time |
| `RUN_CHECK_INTERVAL_MS` | 10 s | Sensor check interval while the fan runs |
| `DARK_STOP_MS` | 10 min | How long the light must stay off to stop the fan |
| `SHORT_LIGHT_MS` | 2 min | Light switched on then off within this time during a run: the fan stops |
| `LIGHT_DEBOUNCE_MS` | 1.5 s | How long a light change must last to count during a run (keep it above `LED_SLOW_BLINK_MS`) |
| `COOLDOWN_AFTER_RUN_S` | 10 min | Cooldown after a normal stop |
| `COOLDOWN_AFTER_TIMEOUT_S` | 30 min | Cooldown after the maximum run time |
| `BATT_WARN_V` | 3.60 V | Fan off: below this voltage the LED gives the battery-low code (3 flashes) |
| `BATT_LOW_V` | 3.40 V | Below this voltage the fan is not started |
| `BATT_CUTOFF_V` | 3.20 V | Fan off: below this voltage the board sleeps for 1 h |
| `BATT_RUN_CUTOFF_V` | 3.00 V | Fan on: below this voltage a reading counts as low |
| `BATT_RUN_LOW_COUNT` | 3 | Low readings in a row (one every 10 s) that stop the fan |
| `BATT_RUN_LOW_V` | 3.40 V | Fan on: below this voltage the LED blinks fast |
| `LED_SLOW_BLINK_MS` | 1000 ms | LED on/off time of the slow blink (fan on, light off) |
| `LED_FAST_BLINK_MS` | 125 ms | LED on/off time of the fast blink (fan on, battery low) |
| `LED_CODE_ON_MS` / `LED_CODE_OFF_MS` | 100 / 200 ms | Short flashes of the idle codes |

To tune the values, watch the serial log during a shower and adjust `RISE_TRIGGER_RH` and `STOP_MARGIN_RH`.

## Build and flash

This is a [PlatformIO](https://platformio.org/) project.

```sh
pio run -t upload        # main firmware (env d1_mini_lite)
pio device monitor       # serial log at 115200 baud
pio run -e fan_test -t upload   # wiring test: holds D1 HIGH so the fan circuit can be checked
```

- `board = d1_mini_lite` is for the 1 MB "lite" D1 mini. Change it to `d1_mini` for the regular 4 MB board.
- `-D DEBUG_LOG` in `platformio.ini` turns on serial logging. Remove it once tuning is done.
- If uploads fail, temporarily disconnect the D0–RST wire.

## Project layout

```
src/main.cpp       Firmware: sleep/wake logic, fan control
src/fan_test.cpp   Wiring test firmware (env fan_test)
wiring.html        Interactive schematic
WIRING.md          Wiring as text, parts list, power consumption, commissioning, safety
docs/wiring.png    Schematic screenshot used in this README
platformio.ini     Build environments
```
