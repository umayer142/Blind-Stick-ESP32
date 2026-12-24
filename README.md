# Blind Stick

ESP32 smart stick for blind users, with its own live dashboard for the family. No Blynk.

| Folder | Contents |
|---|---|
| `1_Code/firmware/Blind_Stick` | ESP32 program (Arduino) |
| `1_Code/web_dashboard` | Server and dashboard (PHP + SQLite, no installation of a database) |
| `1_Code/simulator.py` | Sends demo data, to test the dashboard without the stick |
| `2_Photos` | Prototype on a white background, and with the parts labelled |
| `3_Circuit` | Circuit diagram and schematic |
| `4_Flowcharts` | System, start, safety task, network task, server and family alert |
| `5_Dashboard_Screenshots` | Every page and state, desktop and phone |
| `6_Budget` | Parts list with prices |

## What it does

**For the user**

| Situation | Buzzer and vibration |
|---|---|
| Fire | Very fast, non-stop |
| Hole or step down | Long pulses |
| Obstacle | Beeps get faster as it gets nearer |
| Water | Two short beeps, pause |
| SOS pressed / delivered / family answered | 1 long / 3 short / 2 short and 1 long |
| Stick is ready / hole sensor not working | 1 short / 3 long |

The time button speaks the time. Warnings, SOS button and time work without internet; events wait in memory (up to 24, lost if the power goes off) and are sent when the connection returns.

**For the family (dashboard in English and Bangla)**

- Live map with the values the GPS module reports: position, speed, altitude, satellites, HDOP, GPS time. Without a fix it says so and shows the last known position with its age.
- SOS: red banner, alarm sound, directions, and an answer button that beeps the stick.
- Safe zone, stick offline and fire alerts. Telegram messages to family phones, also when the dashboard is closed.
- Make the stick beep to find it. Change the warning limits without uploading the program again.
- History: route, distance, warnings per hour, all events, CSV download.

## Set up the server

Needs a web host with PHP 8.1 or newer (`pdo_sqlite`, `curl`) and HTTPS. Shared cPanel hosting is enough.

1. In `config.php` set `DASH_PASSWORD`, `DEVICE_KEY` and, for phone alerts, the Telegram values (steps are in the file).
2. Upload the contents of `web_dashboard` to a folder such as `public_html/stick`. The `data` folder must be writable.
3. Open `https://your-domain/stick/` and sign in.
4. cPanel > Cron Jobs, every minute: `php /home/USER/public_html/stick/cron.php`. Without it, "stick offline" alerts are sent only while someone has the dashboard open.

Test on a PC: `cd web_dashboard`, then `php -S 0.0.0.0:8000`, open `http://localhost:8000`, and run
`python3 simulator.py http://localhost:8000/push.php YOUR_DEVICE_KEY --state sos`

Never push `config.php` with your real password, key or Telegram token to GitHub.

Delete the `.sqlite` files in `data` after testing, so that demo data does not mix with real measurements.

## Upload the firmware

1. Arduino IDE with the ESP32 board package, board **ESP32 Dev Module**.
2. Libraries: ArduinoJson, TinyGPSPlus, Adafruit_VL53L0X, RTClib, DFRobotDFPlayerMini.
3. Fill in `secrets.h` (from GitHub: first copy `secrets.example.h` to `secrets.h`): server address, the same `DEVICE_KEY`, home Wi-Fi and phone hotspot. Outside the home the stick needs the hotspot.
4. Upload. Switch the stick on with a dry tip: that is when it learns the dry value.

Compiled with ESP32 core 4.0.0 (96 % of the default app space; if a later change does not fit, choose Partition Scheme "Huge APP").

## Voice files on the microSD card

The player uses the order in which files were copied, so copy them one by one in this order.

| Track | Audio | Track | Audio |
|---|---|---|---|
| 1 | "It is" | 75 / 76 | "AM" / "PM" |
| 2-13 | Hours 1-12 | 77 | Water on the ground |
| 14 | "o'clock" | 78 | Obstacle ahead |
| 15 | not used | 79 | Hole or step ahead |
| 16-74 | Minutes 1-59 | 80 / 81 | Fire / Help is coming |

Tracks 77-81 are optional and can be in Bangla. Spoken warnings start by themselves when all 81 files are present.

## Check on the real stick

- The flame module in the photos has only a digital output (DO). Set its limit with the blue knob.
- Parts marked * in the circuit protect the ESP32. Add them if they are missing.
- Hole limit: hold the stick normally, read "Ground distance" on the dashboard and set the limit about 80 mm higher.

## For the paper

Screenshots with a "Demo data" mark show simulated data; the others contain no measurements. Take new ones from the real stick for results. The CSV files hold time, distances, position, satellites, HDOP, signal strength and network delay (`rtt`, ms) for each measurement; rows with `demo = 1` are not real.
