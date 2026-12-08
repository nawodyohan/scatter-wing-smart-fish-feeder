# Scatter-Wing Smart Fish Feeder

An **ESP32 IoT fish feeder** that feeds fish on a timer, spreads the food across the tank with a
**scatter fan** so small fish get food too (not only the biggest ones), and can be controlled from
a phone through a built-in **web app**.

> Robotic Technology and Applications (ETE436TC3) · Department of Engineering Technology,
> Faculty of Technology, University of Jaffna · Team: T.M. Nawoda Yohan, H.M.T.D. Herath

## The problem

Normal automatic feeders drop all the food in one spot. Bigger, territorial fish take it and the
smaller fish go hungry and stressed. This feeder **spreads the pellets over the water** with a
spinning scatter wing, so every fish can eat calmly — and it keeps a reliable feeding schedule.

![Web dashboard](images/web_dashboard.png)

### ▶ Try the web app

The ESP32 serves this web app itself. **[▶ Open the live demo](https://nawodyohan.github.io/scatter-wing-smart-fish-feeder/docs/demo/)**: the same page with a pretend feeder (no hardware needed). Press **Feed Now** or change the settings.

| On a phone | On a computer |
|---|---|
| <img src="images/web_app_demo_phone.jpg" width="260" alt="Web app on a phone"> | <img src="images/web_app_demo_desktop.jpg" width="480" alt="Web app on a computer"> |

The page shows the countdown to the next feed, water temperature, water level, a **Feed Now** button,
interval / duration / fan settings, and a weekly **feeding timeline** (red marks = past feeds; tap one to see the time and whether the timer, button or app fed).

---

## Features

- **Automatic feeding** at a set interval (hours + minutes), with a live countdown
- **Servo gate** opens for a set time (default 1 s) to drop the food
- **Scatter fan** runs with the servo to spread the food over the water (on / off in the app)
- **Feed Now** from the web app or a physical push button
- **Web app** (dark mode, works on phones): countdown, Feed Now, interval, duration, fan on/off
- **Feeding history** saved in flash memory (survives power cuts), shown as a weekly timeline
- **Real time** from the internet (NTP); keeps feeding on its timer and button even without WiFi
- **16×2 I2C LCD** shows status on the device
- Water level switch and DS18B20 water temperature sensor
- Settings saved in flash; open the app at `http://feeder.local`

## How it works

![Block diagram](images/block_diagram.png)

## Hardware

| Part | ESP32 pin | Notes |
|---|---|---|
| 16×2 LCD (I2C) | D26 SDA / D25 SCL | address 0x27 |
| Servo (feed gate) | D13 | 180° open, 0° closed |
| Scatter fan motor | D32 | through a transistor |
| Status LED | D12 | 220 Ω resistor |
| Water level switch | D14 | other leg to GND |
| DS18B20 temperature | D27 | 4.7 kΩ pull-up to 3.3 V |
| Feed Now button | D34 | 10 kΩ pull-up to 3.3 V (D34 has no internal pull-up) |

## Build

| Design | Prototype | Scatter fan |
|---|---|---|
| ![Mechanism design](images/feeder_mechanism_design.png) | ![Prototype](images/prototype_servo_gate.jpeg) | ![Scatter fan](images/scatter_fan.jpeg) |

| Components | Wiring inside the feeder |
|---|---|
| ![Hardware components](images/hardware_components.png) | <img src="images/wiring_inside.jpeg" width="360" alt="Wiring inside"> |

### Feeding sequence (non-blocking state machine)

1. **Trigger:** interval timer, web app or push button
2. **Start:** save the time stamp to flash, open the servo gate, start the scatter fan
3. **Active:** timed with `millis()` (the web server keeps running); the LED blinks
4. **Stop:** after the set duration the gate closes, the fan stops and the countdown restarts

### Gate mechanism (slider-crank)

The servo opens the food gate through an inline slider-crank. For a 2 cm stroke with a 6 cm
connecting rod (L ≥ 3r so it does not bind):

S = r + L − √(L² − r²) → 2 = r + 6 − √(36 − r²) → r² + 4r − 10 = 0 → **r ≈ 1.74 cm** crank radius.

### Challenges solved

| Challenge | Fix |
|---|---|
| DC fan back-EMF could reset the ESP32 | Fan driven by a transistor with a 1N4007 flyback diode |
| Fast flash writes made the timer glitch | Take a fresh `millis()` only after the flash write finishes |
| No internet time when WiFi is down | Offline feeds saved with boot time and corrected when NTP comes back |

### Budget

About **5,320 LKR** in parts (ESP32, I2C LCD, SG90 servo, DC motor + fan blade, transistor, diode,
button, LED, wires, enclosure). Full list in the [report](docs/Smart_Fish_Feeder_Report.pdf).

## Getting started

1. Arduino IDE with the **ESP32** board package.
2. Install libraries: `LiquidCrystal_I2C`, `ESP32Servo`, `OneWire`, `DallasTemperature`.
3. Open `firmware/fish_feeder_web/fish_feeder_web.ino`, put your WiFi name and password in
   `ssid` / `password`, and upload.
4. Open `http://feeder.local` (or the IP shown on the LCD) on a phone on the same WiFi.
5. Time zone is set for Sri Lanka (UTC+5:30); change `GMT_OFFSET_SEC` for other countries.

## Files

| File | What it is |
|---|---|
| `firmware/fish_feeder_web/fish_feeder_web.ino` | ESP32 code (device + web app) |
| `docs/demo/index.html` | Web app demo (same page as the ESP32, with a pretend feeder) |
| [`docs/Smart_Fish_Feeder_Report.pdf`](docs/Smart_Fish_Feeder_Report.pdf) | Project report: problem, design, wiring, calculations, budget |
| [`docs/Smart_Fish_Feeder_Presentation.pdf`](docs/Smart_Fish_Feeder_Presentation.pdf) | Project presentation |
| `images/` | Photos, block diagram, web app |

## Tech stack

ESP32 · Arduino C++ · HTML / CSS / JavaScript (served by the ESP32) · NTP · mDNS

## Author

**Nawod Yohan** · Electronics & Automation
[LinkedIn](https://www.linkedin.com/in/nawod-yohan-mihiranga) · [Instagram](https://www.instagram.com/nawod.yohan/)
