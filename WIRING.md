# Automatic bathroom extractor — plan & wiring

> **Reuses the soldered board from the old ESPHome humidity sensor**
> (https://github.com/kevinrigot/esphome_devices — `humidity-sensor`).
> Already on that board, keep as is: DHT22 on **D2** with VCC on **3V3** and its pull-up,
> the 2-resistor battery divider on **A0**, the **D0–RST** jumper, battery → switch → **5V**.
> To add: the fan switch on **D1**, the light sensor on **D6 / D5** and the status LED on **D7**.

## Parts

| Ref | Part | Notes |
|---|---|---|
| BAT | 18650 Li-ion cell | |
| CHG | TP4056 module **with protection** (DW01A + 8205A, 6 pads: IN+/IN−, B+/B−, OUT+/OUT−) | Replaces the separate PCM board. A TP4056 with only B+/B− pads has no protection: keep the PCM board then. |
| SW1 | Power switch (SPST, ≥ 1 A) | Between CHG OUT+ and the rail |
| C1 | 470 µF / 10 V electrolytic | Main rail, near the MOSFET |
| C2 | 100 µF / 10 V electrolytic | Across D1 mini 5V / G |
| MCU | Wemos D1 mini (ESP8266) | |
| Q1 | NDP6020P (P-MOSFET, TO-220: G-D-S) | Fan power switch, high side |
| Q2 | 2N2222 (NPN) | Gate driver for Q1. Check pinout (metal can ≠ PN2222A) |
| R1 | 1 kΩ | GPIO → Q2 base |
| R2 | 47 kΩ | Q2 base → GND (fan OFF at boot/sleep) |
| R3 | 10 kΩ | Q1 gate → rail (Q1 OFF by default) |
| R4 | (existing) | DHT22 data pull-up, already on the old board |
| R5a/R5b | (existing) | 2 equal resistors, battery divider on A0, already on the old board |
| BST | 12 V boost module (MT3608 / XL6009) | Set output to 12 V **before** connecting the fan |
| FAN | JMC 0925-12LMB 12 V 0.15 A | |
| DHT | DHT22 / AM2302 | |
| LDR | Photoresistor (e.g. GL5528) | Light detection, D6 → D5 |
| R6 | 100 kΩ | D5 pull-down (makes D5 LOW in the dark) |
| LED1 | 3 mm / 5 mm LED, any colour | Status: fan on / battery low |
| R7 | 470 Ω | LED current limit (~2–3 mA, only while the ESP is awake) |

## Wiring

### 1. Power

```
                     USB (charging)
                          │
                 ┌────────┴─────────┐
 18650 (+) ──────┤ B+     TP4056    │
 18650 (−) ──────┤ B−  (protected)  │
                 │             OUT+ ├──── SW1 ────┬───────────── RAIL (+3.0…4.2 V)
                 │             OUT− ├─────────────┼───────────── GND
                 └──────────────────┘             │
                                              C1 470µF (+ to RAIL)

 RAIL ──────────────── D1 mini "5V" pin        (NOT 3V3: 4.2 V would kill the ESP)
 GND  ──────────────── D1 mini "G"  pin
 C2 100µF across D1 mini 5V / G

 D1 mini D0 ────────── D1 mini RST           (deep-sleep wake-up, plain wire)
 RAIL ── existing 2-resistor divider ── D1 mini A0   (battery measurement, old board)
```

### 2. Fan switch

```
 RAIL ──────┬──────────────────────────── S ┐
            │                               │ Q1 NDP6020P (P-MOSFET)
          R3 10k                     ┌──── G ┘
            │                        │      D ─────────────── BST IN+
            └───────────┬────────────┘
                        │
                        C ┐
 D1 (GPIO5) ── R1 1k ─┬─ B │ Q2 2N2222
                      │  E ┘
                   R2 47k│
                      │  │
 GND ─────────────────┴──┴──────────────────────────────────── BST IN−


 BST OUT+ ─────────────── FAN red (+)
 BST OUT− ─────────────── FAN black (−)
```

D1 HIGH → Q2 on → Q1 gate at 0 V → fan ON.
D1 LOW / boot / deep sleep → R2 keeps Q2 off → R3 pulls gate to RAIL → fan OFF.

### 3. Light sensor (powered from D6 only while measuring)

```
 D6 (GPIO12) ── LDR ──┬──────── D5 (GPIO14)     HIGH = light on
                      │
                   R6 100k
                      │
 GND ─────────────────┘
```

- Light on: the LDR drops to ~10–20 kΩ, D5 sits at ~2.8–3.0 V and reads HIGH.
- Dark: the LDR is > 1 MΩ, R6 pulls D5 to < 0.3 V and it reads LOW.
- R6 is required: without it, D5 floats in the dark and reads at random (GPIO14 has no internal pull-down).
- Grey zone: with the LDR between ~33 kΩ and ~300 kΩ (dim light, daylight from a window), D5 sits between
  0.8 V and 2.5 V and the reading isn't guaranteed. Fine for a bathroom where the lamp is clearly on or off.
  If that's a problem, change R6: a higher value makes it more sensitive (triggers in dimmer light).
- Powered from D6, so it draws nothing during deep sleep.

### 4. Status LED

```
 D7 (GPIO13) ── R7 470Ω ─▶|── GND      LED1: long leg (anode) towards R7, short leg (cathode) to GND
```

Mount the LED in the box wall so it can be seen from outside.

- **Fan running:** solid; slow blink when the light is off; fast blink when the battery is low under load.
- **Fan off**, a code on each wake-up with the light on: 2 flashes = cooldown, 3 = battery low,
  1 long = battery too low, 5 fast = sensor error.
- Off during deep sleep, so it costs nothing on standby. See the README "Status LED" section for details.

### 5. DHT22 (existing, from the old board)

```
 3V3 ──────────┬────────────────────── DHT22 pin 1 (VCC)
               └── R4 pull-up ──┐
                                │
 D2 (GPIO4) ────────────────────┴───── DHT22 pin 2 (DATA)
                                       DHT22 pin 3 (not connected)
 GND ───────────────────────────────── DHT22 pin 4 (GND)
```

Always powered, so no 2 s warm-up on each wake (`DHT_ALWAYS_POWERED = true`).
Costs ~50 µA more in deep sleep. Optional: move the VCC wire from 3V3 to D6
and set `DHT_ALWAYS_POWERED = false` to cut that.

### Connection list (D1 mini)

| D1 mini pin | GPIO | Goes to |
|---|---|---|
| 5V | – | RAIL (after SW1), C2 + |
| G | – | GND |
| RST | – | D0 (wire) |
| D0 | 16 | RST (wire) |
| A0 | ADC | Existing battery divider (old board) |
| D1 | 5 | R1 1k → Q2 base |
| D2 | 4 | DHT22 DATA + pull-up (old board) |
| 3V3 | – | DHT22 VCC + pull-up (old board) |
| D5 | 14 | LDR, R6 100k → GND |
| D6 | 12 | LDR (sensor power) |
| D7 | 13 | R7 470 Ω → LED1 → GND |

D3, D4, D8 are deliberately unused: they affect boot.

## Behaviour (firmware `src/main.cpp`)

WiFi is never used: it's turned off at boot, and every wake from deep sleep keeps the radio off.

1. **Wake from deep sleep** (timer, D0 → RST): every 60 s when dark, every 30 s when the light is on.
2. **Battery** < 3.20 V → sleep 1 h (protects the cell; the DW01 would only cut at ~2.4 V).
3. **Light off** → history cleared, sleep 60 s. The DHT22 is not even read (~0.2 s awake).
4. **Light on** → read humidity (on the first light-on wake-up it is read twice, 2 s apart: the DHT22 returns
   its previous measurement, which could be hours old), store it in a 5-minute history kept in RTC memory.
5. **Start** when humidity is ≥ 5 %RH above the lowest value of the last 5 min, or ≥ 95 %RH,
   on 3 consecutive readings (and battery ≥ 3.40 V, not in cooldown). That lowest value = "start humidity".
6. **While running**, the ESP stays awake with WiFi off and checks every 10 s. It stops when:
   - humidity ≤ start humidity + 10 %RH, capped at 75 %RH (after at least 5 min), or
   - 45 min elapsed, or
   - the light has been off for 10 min, or
   - the light was switched on then off again in less than 2 min during the run, or
   - battery < 3.00 V for 3 readings in a row (the cell sags under the fan's load).
7. **Cooldown**: no restart for 10 min after a normal stop, or 30 min after a timeout.
8. **Light switched off during a run**: the fan keeps going until humidity is down, for at most 10 more min.
9. **LED (D7)**: fan running: solid, slow blink if the light is off, fast blink if the battery is low.
   Fan off and light on: 2 flashes = cooldown, 3 = battery low, 1 long = battery too low, 5 fast = sensor error.

All values are constants at the top of `main.cpp`.

### Expected consumption

| State | Current | Note |
|---|---|---|
| Deep sleep | ~0.2–0.3 mA | D1 mini regulator + CH340 leakage + A0 divider + DHT22 standby (~50 µA) |
| Dark wake (every 60 s) | ~0.05 mA avg | ~0.2 s awake |
| Light-on wake (every 30 s) | ~0.3 mA avg | ~0.4 s awake (DHT22 always powered, no warm-up) |
| Fan running | ~0.55–0.65 A | ~3 h of fan per charge |

→ roughly **2–4 months** standby on a 2500 mAh cell, minus the fan time (~6–10 showers per charge).

## Commissioning

1. **Boost**: power it alone from the battery and turn its potentiometer to **12 V** (or 8–10 V for a quieter fan that uses less battery) **before** connecting the fan.
2. **Light check**: measure the LDR alone with a multimeter. It needs < ~33 kΩ with the lamp on and > ~300 kΩ in the dark. Then check the serial log: it should print `Light on` with the lamp on and `Dark` with it off.
3. **Battery calibration**: compare the `Battery x.xx V` log line with a multimeter and adjust `BATT_FULL_SCALE_V` / `BATT_OFFSET_V` (start values 6.6 / 0.1 come from the old ESPHome config).
4. **Tuning**: watch the serial log (`pio device monitor`) during a shower and adjust `RISE_TRIGGER_RH` / `STOP_MARGIN_RH`. Then remove `-D DEBUG_LOG` from `platformio.ini`.

## ⚠️ Safety notes

- **Never plug USB into the D1 mini while SW1 is ON.** USB 5 V would flow through the D1 mini's diode into the rail and charge the battery with no charge control. Switch SW1 OFF to flash or debug over USB, or power the board from USB only.
- If uploads fail, temporarily remove the D0–RST wire.
- **Charging**: use the TP4056 USB port. Charging with SW1 ON is fine: the sleeping ESP draws far less than the TP4056's end-of-charge current.
- **Humidity**: put the electronics in a closed box, with the DHT22 and light sensor outside it (or behind a vent). A conformal coating on the boards helps. Keep it out of reach of direct water spray.
- **TP4056 version**: check yours has the DW01A + 8205A chips (6 solder pads). If not, keep your PCM protection board between the cell and the TP4056 B+/B−.
