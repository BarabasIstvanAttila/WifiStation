# WifiStation

Ultra-low power ESP32-CAM camera station: captures a flash-lit photo on the
last day of each month and uploads it to a network server. Ideal for
time-lapse photography, monitoring and documentation.

## Features

- Captures a photo on the last day of each month, uploads over WiFi
- Deep-sleep design for battery operation (months per charge)
- Flash LED with 2.5 s continuous fill for dim rooms
- Auto-exposure / auto-gain / auto-white-balance tuned for flash lighting
- Test upload mode (uploads every N seconds on the bench)
- Bench HTTP server mode: `/capture` (JPEG), `/stream` (MJPEG), `/status` (JSON)
- Docker-based upload server with basic authentication and NTP time sync

## Hardware

Verified bench hardware:

| Part | Detail |
|---|---|
| MCU | ESP32-D0WDQ6 rev 1.1, dual core, 240 MHz (Wi-Fi + BT) |
| Chip ID | MAC address `8c:4f:00:d0:54:6c` (no separate chip ID on ESP32) |
| Board | AI-Thinker ESP32-CAM |
| Camera | OV2640, VGA 640×480 JPEG, quality 12, 2 PSRAM frame buffers |
| Flash LED | GPIO 4 (active high) |
| PSRAM | 4 MB quad, 40 MHz |
| Flash | 4 MB chip; firmware configured for 2 MB with the `SINGLE_APP_LARGE` partition |
| Programmer | USB-UART bridge (CP210x-style), appears as `/dev/cu.usbserial-*` on macOS |

Other ESP32-CAM boards are supported through the board presets in
`esp_app/main/camera_hal.c` (WROVER-KIT, ESP-EYE, M5Stack-PSRAM, custom pins).

## Development setup

Toolchain: ESP-IDF v6 (installed at `~/Install/esp/esp-idf` on this machine).

```bash
. ~/Install/esp/esp-idf/export.sh   # load idf.py
cd esp_app
idf.py menuconfig                 # set WiFi, board, frame size, test/bench mode
idf.py build
idf.py -p /dev/cu.usbserial-… flash monitor
```

### WiFi and secrets

Credentials are compiled in from `esp_app/sdkconfig` (Kconfig →
`CONFIG_APP_WIFI_SSID` / `CONFIG_APP_WIFI_PASSWORD`). `sdkconfig` is
git-ignored, so credentials are never committed or published.

## Operating modes

### Production (default)
Wakes on a timer, checks whether today is inside the upload window
(`APP_UPLOAD_WINDOW_DAYS`), captures one flash-lit frame, uploads it, then
deep-sleeps until the next daily check.

### Test upload mode
`CONFIG_APP_TEST_UPLOAD_MODE=y` ignores the schedule and uploads every
`APP_TEST_UPLOAD_INTERVAL_S` seconds. Development only.

### Bench server mode (image verification)
`CONFIG_APP_BENCH_SERVER_MODE=y` starts an HTTP server after WiFi connects and
never sleeps (WiFi power save and ESP-IDF power management are disabled):

| Route | Returns |
|---|---|
| `/capture` | one flash-lit JPEG |
| `/stream` | MJPEG stream |
| `/status` | JSON: `camera_ready`, `frames_captured`, `server_running` |

The device IP is printed on the serial monitor (`Network ready — IP: …`).

Verify a capture from the repo root (the image always replaces the previous one):

```bash
bash scripts/capture-check.sh <device-ip> "WIFI 123"
```

The script fetches one frame to `.agent/verify/capture.jpg` and validates it
(JPEG, minimum size, dimensions). An agent then reads the image with its vision
tool and confirms the expected text is legible. Dim-room tips: matte paper,
~30–50 cm from the lens inside the flash cone, large bold text.

### Deploy scripts

Each script rewrites `esp_app/sdkconfig`, builds and flashes in one command.
They are mutually exclusive: every script forces the other modes off.

| Script | Command | Deploys |
|---|---|---|
| `deploy-bench.sh` | `bash scripts/deploy-bench.sh` | **Bench server mode** — device stays awake and serves `/capture`, `/stream`, `/status` on port 80 for image verification |
| `deploy-test.sh` | `bash scripts/deploy-test.sh http://<nas-ip>:13379 [user] [pass]` | **Test upload mode** against the Docker server — capture + POST every 60 s, 10 successful uploads (RTC counter), then 1-hour idle sleeps |
| `deploy-prod.sh` | `bash scripts/deploy-prod.sh` | **Production mode** — daily wake, upload only in the last `APP_UPLOAD_WINDOW_DAYS` days of the month, then deep sleep; warns if the upload endpoint/SSID are placeholders |

The serial port is auto-detected (`/dev/cu.usbserial-*`); override with
`PORT=/dev/cu.usbserial-…`. Credentials written by the scripts stay in the
git-ignored `sdkconfig`.

## Board status

Current flashed state: **bench server mode**, WiFi configured, reachable at the
DHCP address printed on the serial monitor. Next steps:

1. **Connect** the board over USB (`/dev/cu.usbserial-*`) and open the monitor:
   `cd esp_app && idf.py -p /dev/cu.usbserial-8340 monitor`
2. **Verify the image**: `bash scripts/capture-check.sh <device-ip> "WIFI 123"`
   and check that the text is legible.
3. **Configure the real upload endpoint** in `esp_app/sdkconfig` (it is still the
   `your-bucket.s3.amazonaws.com` template) or via `idf.py menuconfig`.
4. **Test uploads to the NAS**: start the Docker server there, then
   `bash scripts/deploy-test.sh http://<nas-ip>:13379 admin <password>` and watch
   `TEST MODE: upload N/10` in the monitor.
5. **Ship production**: `bash scripts/deploy-prod.sh`.

## Architecture

```mermaid
flowchart LR
    subgraph host["Mac (development)"]
        deploy["scripts/deploy-*.sh<br/>bench · test · prod"]
        check["scripts/capture-check.sh"]
        img[".agent/verify/capture.jpg<br/>(overwritten each run)"]
        check --> img
    end

    subgraph esp["ESP32-CAM (ESP32-D0WDQ6 + OV2640)"]
        main["app_main<br/>boot orchestration"]
        hal["camera_hal<br/>pin map · flash LED"]
        cap["image_capture<br/>flash fill + AE warmup"]
        http["http_server<br/>/capture /stream /status"]
        up["image_uploader<br/>HTTP POST/PUT"]
        sched["upload_scheduler<br/>window · RTC guard · deep sleep"]
        wifi["wifi_manager"]
        ntp["ntp_sync"]
        main --> hal
        hal --> cap
        main --> wifi
        main --> ntp
        main --> sched
        main --> up
        up --> cap
        http --> cap
    end

    subgraph net["LAN"]
        router["WiFi router"]
    end

    subgraph nas["Upload server (Docker)"]
        flask["Backend/app.py<br/>/upload /health /list"]
        photos["/data/photos"]
        flask --> photos
    end

    deploy --"USB flash<br/>/dev/cu.usbserial-*"--> esp
    check --"GET /capture<br/>(bench mode)"--> http
    esp --"WiFi"--> router
    router --> flask
```

| Mode | Flow | Power |
|---|---|---|
| Bench | `http_server` → `image_capture` → JPEG over HTTP | never sleeps |
| Test | `image_capture` → `image_uploader` → Docker server, 10× | 60 s deep sleeps |
| Production | `upload_scheduler` gate → capture → upload → deep sleep | daily wake |

## Upload server

```bash
docker-compose up -d     # serves on :13379 (maps to 8080)
curl http://localhost:13379/health
```

Uploaded photos are stored under the mounted `/data/photos` volume.

## Project layout

```
Backend/            Flask upload server (Docker)
esp_app/
  main/
    app_main.c      boot orchestration: NVS → camera → WiFi → NTP → upload/sleep
    camera_hal.c    board pin maps, camera driver, flash LED
    image_capture.c thread-safe capture with flash fill and AE warmup
    http_server.c   /capture /stream /status route table
    image_uploader.c HTTP(S) upload of a captured frame
    upload_scheduler.c upload window, per-day guard, deep sleep
    wifi_manager.c  station mode connect/retry
    ntp_sync.c      SNTP time sync
    app_config.h    Kconfig → app constants
scripts/
  capture-check.sh  bench capture verification (fixed-path image)
  deploy-lib.sh      shared helpers (sdkconfig edit, port detect, build+flash)
  deploy-bench.sh    flash bench server mode
  deploy-test.sh     flash test upload mode (NAS, 60 s × 10)
  deploy-prod.sh     flash production mode
docker-compose.yml  upload server deployment
```

## Troubleshooting

- **Captures return HTTP 500 / `Failed to get frame: timeout`** → ESP-IDF
  automatic light sleep gated the camera clocks. PM/DFS is intentionally not
  configured in any mode (bench, test, production); make sure you flashed the
  latest build.
- **Image washed out / white** → exposure tuning regressed; expected settings
  are ae_level 0, brightness 0, gain ceiling 2×, AE+AGC+AWB on
  (`image_capture_tune_exposure()`).
- **Image dim, text unreadable** → text likely outside the flash cone; re-aim
  the target, or raise the warmup delay / one AE notch at a time.
- **No serial port** → charge-only cable or missing bridge driver;
  `/dev/cu.usbserial-*` must appear.
- **WiFi never connects** → check SSID/password in `sdkconfig`.

## Power consumption

- Deep sleep: ~10–150 µA
- Active (WiFi + camera + flash): ~200–300 mA for 30–60 s per cycle
- With a 3000 mAh battery: roughly one month of cycles per ~76 mAh,
  i.e. multiple years of expected life
