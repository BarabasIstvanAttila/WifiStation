/**
 * @file app_main.c
 * @brief Application entry point — orchestration only.
 *
 * Normal wake cycle (production)
 * ──────────────────────────────
 * Runs from scratch on every timer wake from deep sleep.
 *
 *  0. NVS init         — required by the WiFi driver.
 *  1. Power management — PM/DFS intentionally not configured (camera-safe:
 *                        light sleep gates the camera clocks; deep sleep
 *                        provides the power saving instead).
 *  2. Camera init      — hardware only, no network needed.
 *  3. WiFi connect     — block until IP obtained or retries exhausted.
 *  4. SNTP sync        — set wall-clock time; skip upload if sync fails.
 *  5. Schedule check   — is today within the last N days of the month?
 *                        Has today's upload already been done (RTC guard)?
 *       IN WINDOW + not yet done → capture (with flash) → upload → mark done.
 *       Otherwise                → skip.
 *  6. Teardown         — stop SNTP, disconnect WiFi, deinit camera.
 *  7. Deep sleep       — until tomorrow at APP_DAILY_CHECK_HOUR:MINUTE.
 *
 * Test mode (CONFIG_APP_TEST_UPLOAD_MODE=y)
 * ─────────────────────────────────────────
 * Steps 0–4 are identical.  Step 5 bypasses all scheduling: an upload is
 * attempted until APP_TEST_UPLOAD_MAX_COUNT uploads have succeeded, counted
 * in RTC memory across deep sleeps.  mark_uploaded() is never called.
 * Step 7 sleeps for APP_TEST_UPLOAD_INTERVAL_S seconds (default 60) between
 * attempts, then 3600 s per wake once the max count is reached.
 * A WARNING is printed at every boot when test mode is active.
 */

#include "app_config.h"
#include "camera_hal.h"
#include "image_capture.h"
#include "wifi_manager.h"
#include "ntp_sync.h"
#include "image_uploader.h"
#include "upload_scheduler.h"
#include "http_server.h"

#include <string.h>
#include <inttypes.h>
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "app_main";

#ifdef CONFIG_APP_TEST_UPLOAD_MODE
/* Survives deep sleep; resets on power cycle or re-flash. */
static RTC_DATA_ATTR uint32_t s_test_uploads = 0;
#endif

/* ── WiFi state callback ──────────────────────────────────────────────────── */

static void on_wifi_state_change(bool connected, const char *ip, void *ctx)
{
    (void)ctx;
    if (connected) {
        ESP_LOGI(TAG, "Network ready — IP: %s", ip);
    } else {
        ESP_LOGW(TAG, "Network lost");
    }
}

/* ── Upload pipeline ──────────────────────────────────────────────────────── */

/*
 * Capture one frame (with flash if the board supports it) and stream it to
 * the configured endpoint.  Called once per qualifying wake cycle.
 */
static esp_err_t run_daily_upload(void)
{
    ESP_LOGI(TAG, "=== Daily upload starting ===");

    /* Step 1: Acquire frame.  image_capture handles flash on/warmup/off. */
    capture_frame_t frame;
    esp_err_t err = image_capture_acquire_frame(&frame);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Frame capture failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Frame #%"PRIu32" captured: %zu bytes",
             frame.sequence, frame.fb->len);

    /* Step 2: Configure the uploader from Kconfig values. */
    image_uploader_config_t up_cfg = {
        .method          = APP_UPLOAD_METHOD,
        .chunk_size      = APP_UPLOAD_CHUNK_SIZE,
        .timeout_ms      = APP_UPLOAD_TIMEOUT_MS,
        .retry_count     = APP_UPLOAD_RETRY_COUNT,
        .skip_tls_verify = APP_UPLOAD_SKIP_TLS_VERIFY,
    };
    strncpy(up_cfg.endpoint_url, APP_UPLOAD_ENDPOINT_URL,
            sizeof(up_cfg.endpoint_url) - 1);
    strncpy(up_cfg.username, APP_UPLOAD_USERNAME,
            sizeof(up_cfg.username) - 1);
    strncpy(up_cfg.password, APP_UPLOAD_PASSWORD,
            sizeof(up_cfg.password) - 1);

    err = image_uploader_init(&up_cfg);
    if (err != ESP_OK) {
        image_capture_return_frame(&frame);
        ESP_LOGE(TAG, "Uploader init failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Step 3: Stream the frame to the endpoint. */
    upload_result_t result;
    err = image_uploader_send(&frame, &result);

    /* Always return the frame buffer — even on upload failure. */
    image_capture_return_frame(&frame);
    image_uploader_deinit();

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Upload succeeded: HTTP %d, %"PRIu32" bytes, %d attempt(s)",
                 result.http_status, result.bytes_sent, result.attempts);
        upload_scheduler_mark_uploaded();
    } else {
        ESP_LOGE(TAG, "Upload failed after %d attempt(s) — will retry next wake",
                 result.attempts);
        /*
         * Do NOT mark_uploaded() — the RTC flag stays clear so the next daily
         * wake (within the same window day) can try again after a reboot,
         * or tomorrow's wake will try again on the next window day.
         */
    }

    return err;
}

/* ── Entry point ──────────────────────────────────────────────────────────── */

void app_main(void)
{
    /* ── 0. NVS ─────────────────────────────────────────────────────────── */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

/*
 * Test mode banner — printed at every boot so it is impossible to forget
 * that a development build is running.  Compiles away completely in
 * production builds (CONFIG_APP_TEST_UPLOAD_MODE not set).
 */
#ifdef CONFIG_APP_TEST_UPLOAD_MODE
    ESP_LOGW(TAG, "╔══════════════════════════════════════╗");
    ESP_LOGW(TAG, "║   *** TEST UPLOAD MODE ENABLED ***   ║");
    ESP_LOGW(TAG, "║  Uploading every %3ds — NOT for     ║",
             APP_TEST_UPLOAD_INTERVAL_S);
    ESP_LOGW(TAG, "║  production use.  Disable in        ║");
    ESP_LOGW(TAG, "║  menuconfig → Test Mode.            ║");
    ESP_LOGW(TAG, "╚══════════════════════════════════════╝");
#endif

/*
 * Bench server mode banner — same impossible-to-miss convention as the
 * test upload banner.  Compiles away completely in production builds.
 */
#ifdef CONFIG_APP_BENCH_SERVER_MODE
    ESP_LOGW(TAG, "╔══════════════════════════════════════╗");
    ESP_LOGW(TAG, "║  *** BENCH SERVER MODE ENABLED ***   ║");
    ESP_LOGW(TAG, "║  Device stays awake, serves HTTP.    ║");
    ESP_LOGW(TAG, "║  NEVER ship this build.              ║");
    ESP_LOGW(TAG, "╚══════════════════════════════════════╝");
#endif

    /* ── 1. Power management ─────────────────────────────────────────────── */
    /*
     * ESP-IDF power management is intentionally NOT configured, in any mode.
     *
     * Automatic light sleep gates the camera's XCLK/I2S clock domain: the
     * driver then stops producing frames and esp_camera_fb_get() times out.
     * Bench mode hit this between HTTP requests; test mode hit it during the
     * WiFi/SNTP idle gap before its very first capture.  Production goes
     * through the same idle gap before the monthly capture, so it is disabled
     * there too — deep sleep is the real power saving, and the active window
     * is only a few seconds.
     */
#ifdef CONFIG_PM_ENABLE
    ESP_LOGW(TAG, "PM: disabled — camera needs uninterrupted clocks (deep sleep handles power)");
#endif

    /* ── 2. Camera ───────────────────────────────────────────────────────── */
    camera_hal_config_t cam_cfg = {
        .pixel_format = APP_CAMERA_FORMAT,
        .frame_size   = APP_CAMERA_FRAMESIZE,
        .jpeg_quality = APP_CAMERA_QUALITY,
        .fb_count     = APP_CAMERA_FB_COUNT,
    };
    ESP_ERROR_CHECK(camera_hal_config_for_board(&cam_cfg, APP_CAMERA_BOARD));
    ESP_ERROR_CHECK(camera_hal_init(&cam_cfg));

    ESP_ERROR_CHECK(image_capture_init());
    ESP_ERROR_CHECK(image_capture_tune_exposure());

    /* ── 3. WiFi ─────────────────────────────────────────────────────────── */
    wifi_manager_register_state_cb(on_wifi_state_change, NULL);

    wifi_manager_config_t wifi_cfg = { .max_retry = APP_WIFI_MAX_RETRY };
    strncpy(wifi_cfg.ssid,     APP_WIFI_SSID,     sizeof(wifi_cfg.ssid)     - 1);
    strncpy(wifi_cfg.password, APP_WIFI_PASSWORD, sizeof(wifi_cfg.password) - 1);

    bool wifi_ok = (wifi_manager_init(&wifi_cfg) == ESP_OK);
    if (wifi_ok) {
#ifdef CONFIG_APP_BENCH_SERVER_MODE
        /* Bench mode: latency over power — disable WiFi power save so HTTP
         * requests are served without beacon-interval stalls. */
        ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
#else
        ESP_ERROR_CHECK(esp_wifi_set_ps(APP_WIFI_PS_MODE));
#endif
    } else {
        ESP_LOGE(TAG, "WiFi failed — upload skipped this cycle");
    }

#ifdef CONFIG_APP_BENCH_SERVER_MODE
    /*
     * BENCH SERVER MODE — development-only verification flow.
     *
     * Start the HTTP server with the capture/stream/status routes and
     * stay awake forever.  No SNTP, no schedule check, no upload, no
     * teardown, no deep sleep.  The on_wifi_state_change callback has
     * already printed the device IP on the serial monitor.
     */
    if (wifi_ok) {
        static const http_route_t bench_routes[] = {
            { .uri = "/capture", .method = HTTP_GET, .handler = http_handler_capture },
            { .uri = "/stream",  .method = HTTP_GET, .handler = http_handler_stream  },
            { .uri = "/status",  .method = HTTP_GET, .handler = http_handler_status  },
        };
        ESP_ERROR_CHECK(http_server_start(NULL, bench_routes,
                              sizeof(bench_routes) / sizeof(bench_routes[0])));
        ESP_LOGW(TAG, "BENCH MODE: fetch http://<device-ip>/capture — never sleeping");
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(60000));   /* yield; never deep sleep */
        }
    }

    ESP_LOGE(TAG, "BENCH MODE: WiFi failed — nothing to serve. Idling forever.");
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(60000));
    }
    /* unreachable */

#else   /* production / test-upload path */

    /* ── 4. SNTP ─────────────────────────────────────────────────────────── */
    bool time_ok = false;
    if (wifi_ok) {
        ntp_sync_config_t sntp_cfg = { .sync_timeout_ms = APP_SNTP_TIMEOUT_MS };
        strncpy(sntp_cfg.server,   APP_SNTP_SERVER, sizeof(sntp_cfg.server)   - 1);
        strncpy(sntp_cfg.tz_posix, APP_TIMEZONE,    sizeof(sntp_cfg.tz_posix) - 1);

        ESP_ERROR_CHECK(ntp_sync_init(&sntp_cfg));
        time_ok = (ntp_sync_wait(APP_SNTP_TIMEOUT_MS) == ESP_OK);

        if (!time_ok) {
            ESP_LOGE(TAG, "SNTP sync failed — upload skipped this cycle");
        }
    }

    /* ── 5. Schedule check and upload ────────────────────────────────────── */
    if (wifi_ok && time_ok) {

#ifdef CONFIG_APP_TEST_UPLOAD_MODE
        /*
         * TEST MODE: ignore the upload window and the per-day deduplication
         * guard entirely.  Attempt an upload until APP_TEST_UPLOAD_MAX_COUNT
         * uploads have succeeded (counter lives in RTC memory across deep
         * sleeps).  Never call mark_uploaded().
         */
        if (s_test_uploads < APP_TEST_UPLOAD_MAX_COUNT) {
            ESP_LOGW(TAG, "TEST MODE: upload %"PRIu32"/%d — skipping schedule check",
                     s_test_uploads + 1, APP_TEST_UPLOAD_MAX_COUNT);
            if (run_daily_upload() == ESP_OK) {
                s_test_uploads++;
            }
        } else {
            ESP_LOGI(TAG, "TEST MODE: %"PRIu32"/%d uploads done — idling",
                     s_test_uploads, APP_TEST_UPLOAD_MAX_COUNT);
        }

#else   /* production */

        bool in_window    = upload_scheduler_is_within_upload_window(
                                APP_UPLOAD_WINDOW_DAYS);
        bool already_done = upload_scheduler_already_uploaded_today();

        if (in_window && !already_done) {
            run_daily_upload();
        } else if (already_done) {
            ESP_LOGI(TAG, "Already uploaded today — standby until tomorrow");
        } else {
            ESP_LOGI(TAG, "Not within upload window — standby");
        }

#endif  /* CONFIG_APP_TEST_UPLOAD_MODE */
    }

    /* ── 6. Teardown ─────────────────────────────────────────────────────── */
    if (wifi_ok) {
        ntp_sync_deinit();
        wifi_manager_deinit();
    }
    camera_hal_deinit();

    ESP_LOGI(TAG, "Free heap before sleep: %"PRIu32" bytes",
             esp_get_free_heap_size());

    /* ── 7. Deep sleep ───────────────────────────────────────────────────── */
#ifdef CONFIG_APP_TEST_UPLOAD_MODE
    if (s_test_uploads >= APP_TEST_UPLOAD_MAX_COUNT) {
        ESP_LOGW(TAG, "TEST MODE: %"PRIu32"/%d uploads done — idling 3600 s",
                 s_test_uploads, APP_TEST_UPLOAD_MAX_COUNT);
        upload_scheduler_deep_sleep(3600);
    }
    /*
     * TEST MODE: sleep for a fixed short interval then wake and upload again.
     * No scheduler config needed — just a raw second count.
     */
    ESP_LOGW(TAG, "TEST MODE: sleeping %d s before next upload",
             APP_TEST_UPLOAD_INTERVAL_S);
    upload_scheduler_deep_sleep((uint64_t)APP_TEST_UPLOAD_INTERVAL_S);

#else   /* production */

    const upload_scheduler_config_t sched_cfg = {
        .check_hour         = APP_DAILY_CHECK_HOUR,
        .check_minute       = APP_DAILY_CHECK_MINUTE,
        .upload_window_days = APP_UPLOAD_WINDOW_DAYS,
    };

    uint64_t sleep_secs = time_ok
        ? upload_scheduler_seconds_until_next_check(&sched_cfg)
        : 86400; /* fallback: 24 hours when time is unknown */

    upload_scheduler_deep_sleep(sleep_secs);

#endif  /* CONFIG_APP_TEST_UPLOAD_MODE */
    /* upload_scheduler_deep_sleep() never returns. */

#endif  /* CONFIG_APP_BENCH_SERVER_MODE */
}