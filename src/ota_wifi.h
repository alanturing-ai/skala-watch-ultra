#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <HTTPClient.h>
#include <Update.h>
#include <LittleFS.h>
#include <esp_ota_ops.h>

#define SKALA_FW_VERSION "1.2"
#define SKALA_OTA_VERSION_URL "https://raw.githubusercontent.com/alanturing-ai/skala-watch-ultra/main/version.txt"
#define SKALA_OTA_DEFAULT_URL "https://github.com/alanturing-ai/skala-watch-ultra/releases/latest/download/firmware.bin"

// ═══════════════════════════════════════════════════════════
// SKALA Watch Ultra — Wi-Fi + Captive Portal QR + HTTPS Cloud OTA
// ═══════════════════════════════════════════════════════════
static Preferences g_prefs;
static WebServer   g_web(80);
static DNSServer   g_dns;
static bool        g_web_started = false;
static bool        g_ap_mode     = false;
static String      g_wifi_ssid   = "";
static String      g_wifi_pass   = "";
static String      g_portal_ssid = "";
static String      g_ota_url     = SKALA_OTA_DEFAULT_URL;
static String      g_ota_status  = "Готово к обновлению";

static void (*g_ota_progress_cb)(int pct, const char *msg) = nullptr;
static void (*g_wifi_saved_cb)() = nullptr;
static void (*g_music_uploaded_cb)() = nullptr;
static File g_mp3_upload_file;

static void ota_save_config(const String &ssid, const String &pass, const String &url) {
    g_prefs.begin("skala_net", false);
    if (ssid.length()) { g_wifi_ssid = ssid; g_prefs.putString("ssid", ssid); }
    if (pass.length()) { g_wifi_pass = pass; g_prefs.putString("pass", pass); }
    if (url.length())  { g_ota_url   = url;  g_prefs.putString("url",  url);  }
    g_prefs.end();
}

static void ota_load_config() {
    g_prefs.begin("skala_net", true);
    g_wifi_ssid = g_prefs.getString("ssid", "");
    g_wifi_pass = g_prefs.getString("pass", "");
    String saved_url = g_prefs.getString("url", "");
    g_prefs.end();
    if (saved_url.length() && saved_url.indexOf("alanturing-ai") >= 0) {
        g_ota_url = saved_url;
    } else {
        g_ota_url = SKALA_OTA_DEFAULT_URL;
    }
}

static String build_portal_html() {
    String pre_ssid = g_portal_ssid.length() ? g_portal_ssid : g_wifi_ssid;
    String html = F("<!DOCTYPE html><html><head><meta charset='utf-8'>"
                    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                    "<title>SKALA Watch Ultra</title>"
                    "<style>body{background:#000;color:#fff;font-family:-apple-system,BlinkMacSystemFont,sans-serif;padding:20px;max-width:420px;margin:auto}"
                    "h2{color:#0A84FF;margin-bottom:4px}p{color:#8E8E93;margin-top:0}"
                    "input,button{width:100%;padding:14px;margin:8px 0;border-radius:14px;border:none;font-size:17px;box-sizing:border-box}"
                    "input{background:#2C2C2E;color:#fff}button{background:#0A84FF;color:#fff;font-weight:600}"
                    ".card{background:#1C1C1E;padding:18px;border-radius:22px;margin:16px 0}</style></head><body>"
                    "<h2>SKALA Watch Ultra v" SKALA_FW_VERSION "</h2><p>Подключение Wi-Fi и обновление по воздуху</p>");
    html += "<div class='card'><b>Подключить часы к Wi-Fi</b><form method='POST' action='/save'>"
            "<input name='ssid' placeholder='Имя сети Wi-Fi (SSID)' value='" + pre_ssid + "' required>"
            "<input name='pass' type='password' placeholder='Пароль Wi-Fi' autofocus>"
            "<button type='submit'>Подключить часы</button></form></div>";
    html += "<div class='card'><b>Загрузить музыку (.mp3) на часы</b>"
            "<form method='POST' action='/upload_mp3' enctype='multipart/form-data'>"
            "<input type='file' name='mp3' accept='.mp3,audio/mpeg'>"
            "<button type='submit' style='background:#FA243C'>Загрузить трек на часы</button></form></div>";
    html += "<div class='card'><b>Прошить .bin с телефона (OTA)</b>"
            "<form method='POST' action='/upload' enctype='multipart/form-data'>"
            "<input type='file' name='firmware' accept='.bin'>"
            "<button type='submit' style='background:#30D158'>Загрузить прошивку</button></form></div>";
    html += "</body></html>";
    return html;
}

static void ota_setup_web_routes() {
    if (g_web_started) return;
    g_web_started = true;

    g_web.on("/", HTTP_GET, []() { g_web.send(200, "text/html", build_portal_html()); });
    g_web.on("/hotspot-detect.html", HTTP_GET, []() { g_web.send(200, "text/html", build_portal_html()); });
    g_web.on("/generate_204",        HTTP_GET, []() { g_web.send(200, "text/html", build_portal_html()); });
    g_web.onNotFound([]() {
        g_web.sendHeader("Location", "http://192.168.4.1/", true);
        g_web.send(302, "text/plain", "");
    });

    g_web.on("/save", HTTP_POST, []() {
        String s = g_web.arg("ssid");
        String p = g_web.arg("pass");
        ota_save_config(s, p, g_web.arg("url"));
        g_web.send(200, "text/html",
            "<meta charset='utf-8'><body style='background:#000;color:#30D158;font-family:-apple-system,sans-serif;padding:30px;text-align:center'>"
            "<h2>Готово!</h2><p style='color:#fff'>Часы подключаются к <b>" + s + "</b>...</p></body>");
        delay(500);
        g_dns.stop();
        g_ap_mode = false;
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
        WiFi.begin(g_wifi_ssid.c_str(), g_wifi_pass.c_str());
        if (g_wifi_saved_cb) g_wifi_saved_cb();
    });

    g_web.on("/upload_mp3", HTTP_POST, []() {
        g_web.send(200, "text/html",
            "<meta charset='utf-8'><body style='background:#000;color:#30D158;font-family:-apple-system,sans-serif;padding:30px;text-align:center'>"
            "<h2>Трек загружен на часы!</h2><p><a href='/' style='color:#0A84FF'>Назад</a></p></body>");
        if (g_music_uploaded_cb) g_music_uploaded_cb();
    }, []() {
        HTTPUpload &up = g_web.upload();
        if (up.status == UPLOAD_FILE_START) {
            String fname = up.filename;
            int slash = fname.lastIndexOf('/');
            if (slash >= 0) fname = fname.substring(slash + 1);
            if (!fname.startsWith("/")) fname = "/" + fname;
            g_mp3_upload_file = LittleFS.open(fname, "w");
        } else if (up.status == UPLOAD_FILE_WRITE) {
            if (g_mp3_upload_file) g_mp3_upload_file.write(up.buf, up.currentSize);
        } else if (up.status == UPLOAD_FILE_END) {
            if (g_mp3_upload_file) g_mp3_upload_file.close();
        }
    });

    g_web.on("/upload", HTTP_POST, []() {
        bool ok = !Update.hasError();
        g_web.send(200, "text/plain", ok ? "OK! Rebooting SKALA Watch..." : "OTA Failed");
        delay(400);
        if (ok) ESP.restart();
    }, []() {
        HTTPUpload &up = g_web.upload();
        if (up.status == UPLOAD_FILE_START) {
            if (g_ota_progress_cb) g_ota_progress_cb(5, "Приём прошивки...");
            Update.begin(UPDATE_SIZE_UNKNOWN);
        } else if (up.status == UPLOAD_FILE_WRITE) {
            Update.write(up.buf, up.currentSize);
            if (g_ota_progress_cb) g_ota_progress_cb(50, "Запись во Flash...");
        } else if (up.status == UPLOAD_FILE_END) {
            if (Update.end(true)) {
                if (g_ota_progress_cb) g_ota_progress_cb(100, "Готово! Перезагрузка...");
            }
        }
    });

    g_web.begin();
}

static void ota_start_ap_portal(const String &prefill_ssid = "") {
    g_portal_ssid = prefill_ssid;
    WiFi.disconnect(true);
    WiFi.mode(WIFI_AP);
    WiFi.softAP("SKALA-Watch");
    delay(100);
    g_dns.start(53, "*", WiFi.softAPIP());
    g_ap_mode = true;
    ota_setup_web_routes();
    g_ota_status = "Сканируй QR камерой\nили Wi-Fi: SKALA-Watch";
    Serial.println("[NET] Captive Portal QR started: SKALA-Watch (192.168.4.1)");
}

static void ota_stop_ap_portal() {
    if (!g_ap_mode) return;
    g_dns.stop();
    WiFi.softAPdisconnect(true);
    g_ap_mode = false;
    if (g_wifi_ssid.length()) {
        WiFi.mode(WIFI_STA);
        WiFi.begin(g_wifi_ssid.c_str(), g_wifi_pass.c_str());
    }
}

static void ota_handle() {
    if (g_ap_mode) g_dns.processNextRequest();
    if (g_web_started) g_web.handleClient();
}

static void ota_init() {
    esp_ota_mark_app_valid_cancel_rollback();
    ota_load_config();
    Serial.printf("[NET] Saved SSID='%s' OTA='%s'\n", g_wifi_ssid.c_str(), g_ota_url.c_str());
    if (g_wifi_ssid.length() > 0) {
        WiFi.mode(WIFI_STA);
        WiFi.begin(g_wifi_ssid.c_str(), g_wifi_pass.c_str());
        ota_setup_web_routes();
        g_ota_status = "Подключение к " + g_wifi_ssid + "...";
    }
}

static bool ota_run_cloud_update() {
    if (WiFi.status() != WL_CONNECTED) {
        g_ota_status = "Нет Wi-Fi!\nНажми «Выбрать Wi-Fi»";
        if (g_ota_progress_cb) g_ota_progress_cb(0, g_ota_status.c_str());
        return false;
    }
    if (g_ota_progress_cb) g_ota_progress_cb(5, "Проверяю новую версию...");

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
    http.setTimeout(15000);
    http.setUserAgent("SKALA-Watch-Ultra/" SKALA_FW_VERSION);

    // Smart version check: skip download if already up-to-date!
    if (http.begin(client, SKALA_OTA_VERSION_URL)) {
        int vc = http.GET();
        if (vc == 200) {
            String remote_ver = http.getString();
            remote_ver.trim();
            Serial.printf("[OTA] Local=%s Remote=%s\n", SKALA_FW_VERSION, remote_ver.c_str());
            if (remote_ver == SKALA_FW_VERSION) {
                http.end();
                g_ota_status = "У вас последняя\nверсия v" SKALA_FW_VERSION "!";
                if (g_ota_progress_cb) g_ota_progress_cb(100, g_ota_status.c_str());
                return true;
            }
            String found = "Найдена v" + remote_ver + "! Качаю...";
            if (g_ota_progress_cb) g_ota_progress_cb(10, found.c_str());
        }
        http.end();
    }

    if (!http.begin(client, g_ota_url)) {
        g_ota_status = "Ошибка соединения HTTPS";
        if (g_ota_progress_cb) g_ota_progress_cb(0, g_ota_status.c_str());
        return false;
    }

    int code = http.GET();
    Serial.printf("[OTA] GET %s -> HTTP %d\n", g_ota_url.c_str(), code);
    if (code != 200) {
        g_ota_status = "Ошибка HTTP " + String(code);
        if (g_ota_progress_cb) g_ota_progress_cb(0, g_ota_status.c_str());
        http.end();
        return false;
    }

    int total = http.getSize();
    if (!Update.begin(total > 0 ? total : UPDATE_SIZE_UNKNOWN)) {
        g_ota_status = "Недостаточно места OTA";
        if (g_ota_progress_cb) g_ota_progress_cb(0, g_ota_status.c_str());
        http.end();
        return false;
    }

    WiFiClient *stream = http.getStreamPtr();
    uint8_t buf[2048];
    int written = 0;
    uint32_t last_ui = 0;

    while (http.connected() && (total <= 0 || written < total)) {
        size_t avail = stream->available();
        if (avail) {
            int n = stream->readBytes(buf, min(avail, sizeof(buf)));
            if (n > 0) {
                Update.write(buf, n);
                written += n;
                if (millis() - last_ui > 150) {
                    last_ui = millis();
                    int pct = (total > 0) ? (written * 100 / total) : 50;
                    char msg[48];
                    snprintf(msg, sizeof(msg), "Загрузка: %d%% (%d КБ)", pct, written / 1024);
                    if (g_ota_progress_cb) g_ota_progress_cb(pct, msg);
                }
            }
        }
        delay(1);
    }
    http.end();

    if (Update.end(true)) {
        if (g_ota_progress_cb) g_ota_progress_cb(100, "Готово! Перезагрузка...");
        delay(600);
        ESP.restart();
        return true;
    }
    g_ota_status = "Ошибка проверки Flash";
    if (g_ota_progress_cb) g_ota_progress_cb(0, g_ota_status.c_str());
    return false;
}
