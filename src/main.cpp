#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <time.h>
#include <esp_heap_caps.h>
#include <esp_sleep.h>
#include <Arduino_GFX_Library.h>
#include <lvgl.h>

#include "ultra_hw.h"
#include "ota_wifi.h"
#include "skala_messenger.h"
#include "es8311_audio.h"
#include "music_player.h"
#include "sf_icons.h"

// ── Apple SF Compact Rounded Fonts (Latin + Cyrillic, 4-bit AA) ──
LV_FONT_DECLARE(sf_compact_16);
LV_FONT_DECLARE(sf_compact_22);
LV_FONT_DECLARE(sf_compact_30);
LV_FONT_DECLARE(sf_compact_72);
LV_FONT_DECLARE(sf_compact_116);

// ── Display Hardware: CO5300 410x502 QSPI AMOLED (col_offset = 22) ──
Arduino_DataBus *bus = new Arduino_ESP32QSPI(
    PIN_LCD_CS, PIN_LCD_SCLK, PIN_LCD_D0, PIN_LCD_D1, PIN_LCD_D2, PIN_LCD_D3);
Arduino_CO5300 *gfx = new Arduino_CO5300(
    bus, PIN_LCD_RST, 0, LCD_W, LCD_H, LCD_COL_OFFSET, 0, 0, 0);

static ImuState  g_imu;
static WatchTime g_time = {2026, 12, 1, 2, 21, 52, 0};
static int       g_bat_pct = 100;
static bool      g_bat_chg = false;
static bool      g_ntp_synced = false;

// Radio / Control Center toggles
static bool      g_wifi_enabled     = true;
static bool      g_lte_enabled      = false;
static bool      g_airplane_enabled = false;
static bool      g_wifi_long_fired  = false;

// Wi-Fi Scanner & Password State
static bool      g_wifi_scanning    = false;
static String    g_sel_ssid         = "";
static bool      g_sel_open         = false;

// ── LVGL Internal DMA Draw Buffer ──
static lv_disp_draw_buf_t g_draw_buf;
static lv_color_t *g_buf1 = nullptr;

// ── Screens ──
static lv_obj_t *scr_main       = nullptr;
static lv_obj_t *tv_main        = nullptr;
static lv_obj_t *scr_cc         = nullptr; // watchOS 11 Control Center (1x PWR)
static lv_obj_t *scr_wifi       = nullptr; // Apple Watch Choose Network (Hold Wi-Fi)
static lv_obj_t *scr_wifi_pass  = nullptr; // On-watch Password Keyboard
static lv_obj_t *scr_wifi_qr    = nullptr; // QR Phone-Connect Captive Portal!
static lv_obj_t *scr_power      = nullptr; // Power Menu (Hold PWR)
static lv_obj_t *scr_chat       = nullptr; // SKALA Messenger Thread
static lv_obj_t *scr_voice      = nullptr; // ES7210 Mic Voice Recorder!
static lv_obj_t *scr_music      = nullptr; // Apple Watch Music (MP3 Player!)
static lv_obj_t *scr_ota        = nullptr; // Cloud OTA
static lv_obj_t *scr_flashlight = nullptr;

// Music Player UI widgets
static lv_obj_t *lbl_mus_title  = nullptr;
static lv_obj_t *lbl_mus_sub    = nullptr;
static lv_obj_t *bar_mus_prog   = nullptr;
static lv_obj_t *img_mus_play   = nullptr;

// Always-On Display (AOD) state
static bool      g_aod_active       = false;
static uint32_t  g_last_touch_ms    = 0;
static bool      g_voice_rec_req    = false;
static bool      g_voice_play_req   = false;
static bool      g_voice_send_req   = false;

// Face 2: Analog California
static lv_obj_t *line_h = nullptr, *line_m = nullptr, *line_s = nullptr;
static lv_point_t pts_h[2], pts_m[2], pts_s[2];
static lv_obj_t *lbl_f2_date = nullptr;

// Voice Screen widgets
static lv_obj_t *lbl_voice_st  = nullptr;
static lv_obj_t *bar_voice_lvl = nullptr;

// Face 0: Apple Watch Ultra Flux (Integrated Modular Window)
static lv_obj_t *f0_card        = nullptr;
static lv_obj_t *f0_bat_pill    = nullptr;
static lv_obj_t *dot_f0_wifi    = nullptr;
static lv_obj_t *lbl_f0_h       = nullptr;
static lv_obj_t *lbl_f0_m       = nullptr;
static lv_obj_t *lbl_f0_date    = nullptr;
static lv_obj_t *lbl_f0_bat     = nullptr;
static lv_obj_t *lbl_f0_steps   = nullptr;
static lv_obj_t *bar_f0_sec     = nullptr;
static int       g_theme_idx    = 0;

struct UltraTheme {
    uint32_t hour_col;
    uint32_t min_col;
    uint32_t accent;
    uint32_t card_border;
};
static const UltraTheme kThemes[2] = {
    {0xFF9F0A, 0xFFFFFF, 0xFF9F0A, 0x3D2605}, // 0: Apple Watch Ultra Orange (рыжий)
    {0x0A84FF, 0xFFFFFF, 0x64D2FF, 0x0A2A4A}, // 1: SKALA Cobalt (синий)
};

// Face 1: Activity
static lv_obj_t *lbl_f1_time    = nullptr;
static lv_obj_t *lbl_f1_steps   = nullptr;
static lv_obj_t *bar_f1_steps   = nullptr;
static lv_obj_t *bar_f1_bat     = nullptr;
static lv_obj_t *lbl_f1_imu     = nullptr;

// Control Center widgets
static lv_obj_t *lbl_cc_time    = nullptr;
static lv_obj_t *lbl_cc_status  = nullptr;
static lv_obj_t *btn_cc_wifi    = nullptr;
static lv_obj_t *btn_cc_lte     = nullptr;
static lv_obj_t *btn_cc_air     = nullptr;
static lv_obj_t *btn_cc_bat     = nullptr;

// Wi-Fi Choose Network widgets
static lv_obj_t *wifi_list_box  = nullptr;
static lv_obj_t *lbl_wifi_hdr   = nullptr;
static lv_obj_t *lbl_pass_ssid  = nullptr;
static lv_obj_t *ta_wifi_pass   = nullptr;
static lv_obj_t *kb_wifi_pass   = nullptr;
static lv_obj_t *lbl_qr_sub     = nullptr;

// SKALA Messenger & OTA widgets
static lv_obj_t *lbl_msg_status = nullptr;
static lv_obj_t *msg_list_box   = nullptr;
static lv_obj_t *lbl_chat_title = nullptr;
static lv_obj_t *chat_msgs_box  = nullptr;
static int       g_cur_chat_idx = 0;
static lv_obj_t *lbl_ota_info   = nullptr;
static lv_obj_t *bar_ota_prog   = nullptr;
static bool      g_ota_requested = false;

// ── Display Power & Hardware OLED Brightness ──
static void set_screen_power(bool on) {
    g_screen_on = on;
    g_aod_active = false;
    if (on) {
        g_last_touch_ms = millis();
        gfx->displayOn();
        gfx->setBrightness(g_oled_bright);
        if (bar_f0_sec) lv_obj_clear_flag(bar_f0_sec, LV_OBJ_FLAG_HIDDEN);
    } else {
        gfx->setBrightness(0);
        gfx->displayOff();
    }
}

static void enter_aod_mode() {
    if (!g_screen_on || g_aod_active) return;
    g_aod_active = true;
    gfx->setBrightness(22); // Ultra low-power AMOLED AOD!
    if (bar_f0_sec) lv_obj_add_flag(bar_f0_sec, LV_OBJ_FLAG_HIDDEN);
}

static void wake_from_aod() {
    g_last_touch_ms = millis();
    if (!g_screen_on) {
        set_screen_power(true);
    } else if (g_aod_active) {
        g_aod_active = false;
        gfx->setBrightness(g_oled_bright);
        if (bar_f0_sec) lv_obj_clear_flag(bar_f0_sec, LV_OBJ_FLAG_HIDDEN);
    }
}

// ── CO5300 2-pixel Alignment Rounder ──
static void disp_rounder_cb(lv_disp_drv_t *drv, lv_area_t *area) {
    (void)drv;
    area->x1 = area->x1 & ~1;
    area->y1 = area->y1 & ~1;
    area->x2 = (area->x2 | 1);
    area->y2 = (area->y2 | 1);
    if (area->x2 >= LCD_W) area->x2 = LCD_W - 1;
    if (area->y2 >= LCD_H) area->y2 = LCD_H - 1;
}

static void disp_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p) {
    uint32_t w = (uint32_t)(area->x2 - area->x1 + 1);
    uint32_t h = (uint32_t)(area->y2 - area->y1 + 1);
    gfx->draw16bitBeRGBBitmap(area->x1, area->y1, (uint16_t *)&color_p->full, w, h);
    lv_disp_flush_ready(drv);
}

// ── FT3168 IRQ-Gated Fast Touch Callback ──
static void touch_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    (void)drv;
    static bool     s_pressed = false;
    static uint16_t s_x = LCD_W / 2;
    static uint16_t s_y = LCD_H / 2;

    if (g_tp_irq || digitalRead(PIN_TP_INT) == LOW) {
        g_tp_irq = false;
        uint16_t tx = 0, ty = 0;
        if (ft3168_read(tx, ty)) {
            s_pressed = true;
            s_x = tx;
            s_y = ty;
            wake_from_aod();
        } else {
            s_pressed = false;
        }
    } else if (s_pressed) {
        uint16_t tx = 0, ty = 0;
        if (ft3168_read(tx, ty)) {
            s_x = tx;
            s_y = ty;
        } else {
            s_pressed = false;
        }
    }

    data->state   = s_pressed ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
    data->point.x = (lv_coord_t)s_x;
    data->point.y = (lv_coord_t)s_y;
}

// ── UI Helpers ──
static void show_screen(lv_obj_t *s) {
    if (s && lv_scr_act() != s) lv_scr_load(s);
}

static void go_home() {
    show_screen(scr_main);
    lv_obj_set_tile_id(tv_main, 0, 1, LV_ANIM_OFF);
}

static void go_messenger_list() {
    show_screen(scr_main);
    lv_obj_set_tile_id(tv_main, 0, 0, LV_ANIM_ON);
}

static lv_obj_t *make_sf_icon(lv_obj_t *parent, const lv_img_dsc_t *dsc, uint32_t tint_hex) {
    lv_obj_t *img = lv_img_create(parent);
    lv_img_set_src(img, dsc);
    lv_obj_set_style_img_recolor(img, lv_color_hex(tint_hex), 0);
    lv_obj_set_style_img_recolor_opa(img, LV_OPA_COVER, 0);
    return img;
}

static lv_obj_t *make_pill(lv_obj_t *parent, const char *txt, uint32_t bg,
                           lv_coord_t w, lv_coord_t h, lv_event_cb_t cb,
                           const lv_font_t *font = &sf_compact_22) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x48484A), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_GESTURE_BUBBLE);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_center(l);
    return b;
}

// Authentic Apple Watch Control Center Stadium Capsule (pure SF Symbol, zero text clutter!)
static lv_obj_t *make_cc_capsule(lv_obj_t *parent, const lv_img_dsc_t *ico, uint32_t bg, uint32_t tint = 0xFFFFFF) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_size(b, 180, 102);
    lv_obj_set_style_radius(b, 51, 0); // true watchOS stadium capsule!
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_border_width(b, 0, 0);

    if (ico) {
        lv_obj_t *im = make_sf_icon(b, ico, tint);
        lv_obj_center(im);
    }
    return b;
}

static void refresh_cc_tiles() {
    if (!btn_cc_wifi) return;
    bool connected = (WiFi.status() == WL_CONNECTED);
    bool wifi_on   = g_wifi_enabled && !g_airplane_enabled;
    bool lte_on    = g_lte_enabled && !g_airplane_enabled;

    lv_obj_set_style_bg_color(btn_cc_wifi, lv_color_hex(connected ? 0x0A84FF : (wifi_on ? 0x1E3A5F : 0x2C2C2E)), 0);
    lv_obj_set_style_bg_color(btn_cc_lte,  lv_color_hex(lte_on ? 0x30D158 : 0x2C2C2E), 0);
    lv_obj_set_style_bg_color(btn_cc_air,  lv_color_hex(g_airplane_enabled ? 0xFF9F0A : 0x2C2C2E), 0);
    lv_obj_set_style_bg_color(btn_cc_bat,  lv_color_hex(g_bat_pct > 20 ? 0x1C3B24 : 0x4A121C), 0);

    if (g_airplane_enabled) {
        lv_label_set_text(lbl_cc_status, "Авиарежим");
        lv_obj_set_style_text_color(lbl_cc_status, lv_color_hex(0xFF9F0A), 0);
    } else if (connected) {
        String s = "Wi-Fi: " + WiFi.SSID();
        lv_label_set_text(lbl_cc_status, s.c_str());
        lv_obj_set_style_text_color(lbl_cc_status, lv_color_hex(0x0A84FF), 0);
    } else if (wifi_on) {
        lv_label_set_text(lbl_cc_status, "Disconnected (удерж. Wi-Fi)");
        lv_obj_set_style_text_color(lbl_cc_status, lv_color_hex(0x8E8E93), 0);
    } else {
        lv_label_set_text(lbl_cc_status, "Wi-Fi выключен");
        lv_obj_set_style_text_color(lbl_cc_status, lv_color_hex(0x636366), 0);
    }
}

static void toggle_control_center() {
    if (lv_scr_act() == scr_cc) {
        go_home();
    } else {
        if (lbl_mus_title) {
        String title = music_current_title();
        lv_label_set_text(lbl_mus_title, title.c_str());
        if (img_mus_play) lv_img_set_src(img_mus_play, g_music_playing ? &sf_ico_pause : &sf_ico_play);
        if (bar_mus_prog) lv_bar_set_value(bar_mus_prog, g_music_pct, LV_ANIM_OFF);
        if (lbl_mus_sub) {
            if (WiFi.status() == WL_CONNECTED) {
                char sb[64];
                snprintf(sb, sizeof(sb), "%d трек(ов) • http://%s", g_track_count, WiFi.localIP().toString().c_str());
                lv_label_set_text(lbl_mus_sub, sb);
            } else {
                char sb[48];
                snprintf(sb, sizeof(sb), "%d трек(ов) в памяти", g_track_count);
                lv_label_set_text(lbl_mus_sub, sb);
            }
        }
    }

    if (dot_f0_wifi) {
        lv_obj_set_style_bg_color(dot_f0_wifi,
            lv_color_hex(WiFi.status() == WL_CONNECTED ? 0x0A84FF : 0x3A3A3C), 0);
    }

    refresh_cc_tiles();
        show_screen(scr_cc);
    }
}

// ══════════════════════════════════════════════════════════════
// REAL APPLE WATCH Wi-Fi SCANNER ("Choose Network") + KEYBOARD
// ══════════════════════════════════════════════════════════════
static void start_wifi_scan_screen() {
    g_airplane_enabled = false;
    g_wifi_enabled = true;
    show_screen(scr_wifi);
    lv_obj_clean(wifi_list_box);
    lv_label_set_text(lbl_wifi_hdr, "Поиск сетей...");

    lv_obj_t *l = lv_label_create(wifi_list_box);
    lv_label_set_text(l, "Сканирую Wi-Fi 2.4 ГГц...");
    lv_obj_set_style_text_color(l, lv_color_hex(0x8E8E93), 0);
    lv_obj_set_style_text_font(l, &sf_compact_22, 0);

    WiFi.mode(WIFI_STA);
    WiFi.scanDelete();
    WiFi.scanNetworks(true); // async non-blocking scan!
    g_wifi_scanning = true;
}

static void connect_to_wifi(const String &ssid, const String &pass) {
    ota_save_config(ssid, pass, "");
    g_wifi_enabled = true;
    g_airplane_enabled = false;
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    delay(50);
    WiFi.begin(ssid.c_str(), pass.c_str());
    ota_setup_web_routes();
    g_ntp_synced = false;
    if (lbl_mus_title) {
        String title = music_current_title();
        lv_label_set_text(lbl_mus_title, title.c_str());
        if (img_mus_play) lv_img_set_src(img_mus_play, g_music_playing ? &sf_ico_pause : &sf_ico_play);
        if (bar_mus_prog) lv_bar_set_value(bar_mus_prog, g_music_pct, LV_ANIM_OFF);
        if (lbl_mus_sub) {
            if (WiFi.status() == WL_CONNECTED) {
                char sb[64];
                snprintf(sb, sizeof(sb), "%d трек(ов) • http://%s", g_track_count, WiFi.localIP().toString().c_str());
                lv_label_set_text(lbl_mus_sub, sb);
            } else {
                char sb[48];
                snprintf(sb, sizeof(sb), "%d трек(ов) в памяти", g_track_count);
                lv_label_set_text(lbl_mus_sub, sb);
            }
        }
    }

    if (dot_f0_wifi) {
        lv_obj_set_style_bg_color(dot_f0_wifi,
            lv_color_hex(WiFi.status() == WL_CONNECTED ? 0x0A84FF : 0x3A3A3C), 0);
    }

    refresh_cc_tiles();
    show_screen(scr_cc);
}

static void open_wifi_qr_screen(const String &prefill_ssid = "") {
    ota_start_ap_portal(prefill_ssid);
    if (lbl_qr_sub) {
        String s = prefill_ssid.length()
            ? ("Сеть: " + prefill_ssid + "\nНаведи камеру телефона")
            : "Наведи камеру телефона\nWi-Fi: SKALA-Watch";
        lv_label_set_text(lbl_qr_sub, s.c_str());
    }
    show_screen(scr_wifi_qr);
}

static void open_wifi_password_screen(const String &ssid, bool is_open) {
    g_sel_ssid = ssid;
    g_sel_open = is_open;
    if (is_open) {
        connect_to_wifi(ssid, "");
        return;
    }
    lv_label_set_text(lbl_pass_ssid, ssid.c_str());
    lv_textarea_set_text(ta_wifi_pass, (ssid == g_wifi_ssid) ? g_wifi_pass.c_str() : "");
    show_screen(scr_wifi_pass);
}

static void populate_wifi_scan_results(int n) {
    lv_obj_clean(wifi_list_box);
    if (n <= 0) {
        lv_label_set_text(lbl_wifi_hdr, "Сети не найдены");
        lv_obj_t *l = lv_label_create(wifi_list_box);
        lv_label_set_text(l, "Нет сетей 2.4 ГГц рядом");
        lv_obj_set_style_text_color(l, lv_color_hex(0x8E8E93), 0);
        lv_obj_set_style_text_font(l, &sf_compact_22, 0);
        return;
    }

    lv_label_set_text(lbl_wifi_hdr, "Choose Network");
    String cur_ssid = (WiFi.status() == WL_CONNECTED) ? WiFi.SSID() : "";
    int shown = 0;

    for (int i = 0; i < n && shown < 12; i++) {
        String ssid = WiFi.SSID(i);
        if (ssid.length() == 0) continue;
        bool is_open = (WiFi.encryptionType(i) == WIFI_AUTH_OPEN);
        int  rssi    = WiFi.RSSI(i);
        bool is_cur  = (ssid == cur_ssid);

        lv_obj_t *row = lv_btn_create(wifi_list_box);
        lv_obj_set_size(row, 370, 68);
        lv_obj_set_style_radius(row, 22, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(is_cur ? 0x0A325C : 0x1C1C1E), 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x3A3A3C), LV_STATE_PRESSED);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_hor(row, 16, 0);

        lv_obj_t *ln = lv_label_create(row);
        lv_label_set_text(ln, ssid.c_str());
        lv_obj_set_width(ln, 240);
        lv_label_set_long_mode(ln, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(ln, is_cur ? lv_color_hex(0x64D2FF) : lv_color_white(), 0);
        lv_obj_set_style_text_font(ln, &sf_compact_22, 0);
        lv_obj_align(ln, LV_ALIGN_LEFT_MID, 0, 0);

        // RSSI + lock indicator
        char sig[20];
        snprintf(sig, sizeof(sig), "%s%ddB", is_open ? "" : "L ", rssi);
        lv_obj_t *lr = lv_label_create(row);
        lv_label_set_text(lr, is_cur ? "OK" : sig);
        lv_obj_set_style_text_color(lr, is_cur ? lv_color_hex(0x30D158) : lv_color_hex(0x8E8E93), 0);
        lv_obj_set_style_text_font(lr, &sf_compact_16, 0);
        lv_obj_align(lr, LV_ALIGN_RIGHT_MID, 0, 0);

        // Store scan index in user_data
        lv_obj_add_event_cb(row, [](lv_event_t *e) {
            int idx = (int)(intptr_t)lv_event_get_user_data(e);
            String s = WiFi.SSID(idx);
            bool open = (WiFi.encryptionType(idx) == WIFI_AUTH_OPEN);
            open_wifi_password_screen(s, open);
        }, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        shown++;
    }
}

static void apply_ultra_theme(int idx) {
    g_theme_idx = idx % 2;
    const UltraTheme &t = kThemes[g_theme_idx];
    lv_obj_set_style_text_color(lbl_f0_h, lv_color_hex(t.hour_col), 0);
    lv_obj_set_style_text_color(lbl_f0_m, lv_color_hex(t.min_col), 0);
    lv_obj_set_style_text_color(lbl_f0_date, lv_color_hex(t.accent), 0);
    lv_obj_set_style_bg_color(bar_f0_sec, lv_color_hex(t.accent), LV_PART_INDICATOR);
    if (f0_card) lv_obj_set_style_border_color(f0_card, lv_color_hex(t.card_border), 0);
}

// ── SKALA Messenger Chat Helpers ──
static const char *kChatNames[3] = {"Офис SKALA", "Команда Dev", "Серверная 23/23"};
static const char *kChatInitMsg[3] = {
    "Привет! Часы SKALA Ultra онлайн?",
    "Сборка Watch OS готова к OTA",
    "Все 23/23 станций SKALA OS в сети"
};

static void append_chat_bubble(const char *txt, bool outgoing) {
    if (!chat_msgs_box) return;
    lv_obj_t *wrap = lv_obj_create(chat_msgs_box);
    lv_obj_set_width(wrap, 366);
    lv_obj_set_height(wrap, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(wrap, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(wrap, 0, 0);
    lv_obj_set_style_pad_all(wrap, 0, 0);
    lv_obj_clear_flag(wrap, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *bub = lv_obj_create(wrap);
    lv_obj_set_width(bub, 290);
    lv_obj_set_height(bub, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(bub, 20, 0);
    lv_obj_set_style_bg_color(bub, lv_color_hex(outgoing ? 0x0A84FF : 0x262629), 0);
    lv_obj_set_style_bg_opa(bub, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bub, 0, 0);
    lv_obj_set_style_pad_all(bub, 12, 0);
    lv_obj_align(bub, outgoing ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *l = lv_label_create(bub);
    lv_label_set_text(l, txt);
    lv_obj_set_width(l, 264);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_set_style_text_font(l, &sf_compact_22, 0);

    lv_obj_scroll_to_y(chat_msgs_box, LV_COORD_MAX, LV_ANIM_OFF);
}

static void open_chat_thread(int idx) {
    if (idx < 0 || idx >= g_chat_count) idx = 0;
    g_cur_chat_idx = idx;
    lv_label_set_text(lbl_chat_title, g_chats[idx].name.c_str());
    lv_obj_clean(chat_msgs_box);
    if (WiFi.status() == WL_CONNECTED && skala_fetch_chat(g_chats[idx].id)) {
        for (int i = 0; i < g_msg_count; i++) {
            append_chat_bubble(g_msgs[i].text.c_str(), g_msgs[i].outgoing);
        }
    } else {
        append_chat_bubble(g_chats[idx].preview.c_str(), false);
    }
    show_screen(scr_chat);
}

static void rebuild_messenger_list() {
    if (!msg_list_box) return;
    lv_obj_clean(msg_list_box);
    if (lbl_msg_status) {
        lv_label_set_text(lbl_msg_status, g_skala_online ? "SKALA ONLINE" : "SKALA ЧАТЫ");
        lv_obj_set_style_text_color(lbl_msg_status,
            lv_color_hex(g_skala_online ? 0x30D158 : 0x0A84FF), 0);
    }
    for (int i = 0; i < g_chat_count; i++) {
        lv_obj_t *card = lv_btn_create(msg_list_box);
        lv_obj_set_size(card, 370, 96);
        lv_obj_set_style_radius(card, 24, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x1C1C1E), 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x3A3A3C), LV_STATE_PRESSED);
        lv_obj_set_style_shadow_width(card, 0, 0);
        lv_obj_set_style_border_width(card, 0, 0);
        lv_obj_set_style_pad_all(card, 14, 0);
        lv_obj_add_event_cb(card, [](lv_event_t *e) {
            open_chat_thread((int)(intptr_t)lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *ln = lv_label_create(card);
        lv_label_set_text(ln, g_chats[i].name.c_str());
        lv_obj_set_style_text_color(ln, lv_color_white(), 0);
        lv_obj_set_style_text_font(ln, &sf_compact_22, 0);
        lv_obj_align(ln, LV_ALIGN_TOP_LEFT, 4, 0);

        lv_obj_t *lp = lv_label_create(card);
        lv_label_set_text(lp, g_chats[i].preview.c_str());
        lv_obj_set_style_text_color(lp, lv_color_hex(0x8E8E93), 0);
        lv_obj_set_style_text_font(lp, &sf_compact_16, 0);
        lv_obj_set_width(lp, 330);
        lv_label_set_long_mode(lp, LV_LABEL_LONG_DOT);
        lv_obj_align(lp, LV_ALIGN_BOTTOM_LEFT, 4, 0);
    }
}

static void send_watch_reply(const char *txt) {
    append_chat_bubble(txt, true);
    audio_play_chime();
    if (g_cur_chat_idx >= 0 && g_cur_chat_idx < g_chat_count) {
        g_chats[g_cur_chat_idx].preview = String("Вы: ") + txt;
        skala_send_message(g_chats[g_cur_chat_idx].id, String(txt));
    }
}

static void on_ota_progress(int pct, const char *msg) {
    if (lbl_ota_info) lv_label_set_text(lbl_ota_info, msg);
    if (bar_ota_prog) lv_bar_set_value(bar_ota_prog, pct, LV_ANIM_OFF);
    lv_refr_now(nullptr);
}

// ══════════════════════════════════════════════════════════════
// BUILD MAIN WATCH FACES (Clean watchOS 11 Circular Complications!)
// ══════════════════════════════════════════════════════════════
static void build_main_screen() {
    scr_main = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_main, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_main, LV_OPA_COVER, 0);

    tv_main = lv_tileview_create(scr_main);
    lv_obj_set_size(tv_main, LCD_W, LCD_H);
    lv_obj_set_style_bg_color(tv_main, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(tv_main, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(tv_main, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *t_msg = lv_tileview_add_tile(tv_main, 0, 0, LV_DIR_BOTTOM);
    lv_obj_t *t_f0  = lv_tileview_add_tile(tv_main, 0, 1, (lv_dir_t)(LV_DIR_TOP | LV_DIR_RIGHT));
    lv_obj_t *t_f1  = lv_tileview_add_tile(tv_main, 1, 1, (lv_dir_t)(LV_DIR_LEFT | LV_DIR_RIGHT));
    lv_obj_t *t_f2  = lv_tileview_add_tile(tv_main, 2, 1, LV_DIR_LEFT);

    // ── FACE 0: Integrated watchOS Ultra Modular Window (Orange / Blue) ──
    // Clean top status bar: Date (left) + Wi-Fi dot + Battery pill (right)
    lbl_f0_date = lv_label_create(t_f0);
    lv_label_set_text(lbl_f0_date, "СР 2 ДЕК");
    lv_obj_set_style_text_font(lbl_f0_date, &sf_compact_22, 0);
    lv_obj_align(lbl_f0_date, LV_ALIGN_TOP_LEFT, 24, 22);

    f0_bat_pill = lv_obj_create(t_f0);
    lv_obj_set_size(f0_bat_pill, 84, 34);
    lv_obj_align(f0_bat_pill, LV_ALIGN_TOP_RIGHT, -20, 16);
    lv_obj_set_style_radius(f0_bat_pill, 17, 0);
    lv_obj_set_style_bg_color(f0_bat_pill, lv_color_hex(0x16291A), 0);
    lv_obj_set_style_bg_opa(f0_bat_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(f0_bat_pill, 1, 0);
    lv_obj_set_style_border_color(f0_bat_pill, lv_color_hex(0x284D2F), 0);
    lv_obj_set_style_pad_all(f0_bat_pill, 0, 0);
    lv_obj_clear_flag(f0_bat_pill, LV_OBJ_FLAG_SCROLLABLE);

    lbl_f0_bat = lv_label_create(f0_bat_pill);
    lv_label_set_text(lbl_f0_bat, "100%");
    lv_obj_set_style_text_color(lbl_f0_bat, lv_color_hex(0x30D158), 0);
    lv_obj_set_style_text_font(lbl_f0_bat, &sf_compact_16, 0);
    lv_obj_center(lbl_f0_bat);

    dot_f0_wifi = lv_obj_create(t_f0);
    lv_obj_set_size(dot_f0_wifi, 12, 12);
    lv_obj_align(dot_f0_wifi, LV_ALIGN_TOP_RIGHT, -114, 27);
    lv_obj_set_style_radius(dot_f0_wifi, 6, 0);
    lv_obj_set_style_bg_color(dot_f0_wifi, lv_color_hex(0x3A3A3C), 0);
    lv_obj_set_style_bg_opa(dot_f0_wifi, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(dot_f0_wifi, 0, 0);
    lv_obj_clear_flag(dot_f0_wifi, LV_OBJ_FLAG_SCROLLABLE);

    // Sleek framed time window card (Apple Watch Ultra Modular style!)
    f0_card = lv_obj_create(t_f0);
    lv_obj_set_size(f0_card, 376, 296);
    lv_obj_align(f0_card, LV_ALIGN_CENTER, 0, -24);
    lv_obj_set_style_radius(f0_card, 40, 0);
    lv_obj_set_style_bg_color(f0_card, lv_color_hex(0x0D0D0F), 0);
    lv_obj_set_style_bg_opa(f0_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(f0_card, 2, 0);
    lv_obj_set_style_border_color(f0_card, lv_color_hex(0x3D2605), 0);
    lv_obj_set_style_pad_all(f0_card, 0, 0);
    lv_obj_clear_flag(f0_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(f0_card, LV_OBJ_FLAG_EVENT_BUBBLE);

    lbl_f0_h = lv_label_create(f0_card);
    lv_label_set_text(lbl_f0_h, "12");
    lv_obj_set_style_text_font(lbl_f0_h, &sf_compact_116, 0);
    lv_obj_align(lbl_f0_h, LV_ALIGN_CENTER, 0, -68);

    lbl_f0_m = lv_label_create(f0_card);
    lv_label_set_text(lbl_f0_m, "55");
    lv_obj_set_style_text_font(lbl_f0_m, &sf_compact_116, 0);
    lv_obj_align(lbl_f0_m, LV_ALIGN_CENTER, 0, 48);

    // Smooth seconds hairline integrated into the bottom of the time card
    bar_f0_sec = lv_bar_create(f0_card);
    lv_obj_set_size(bar_f0_sec, 300, 5);
    lv_obj_align(bar_f0_sec, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_bar_set_range(bar_f0_sec, 0, 59);
    lv_bar_set_value(bar_f0_sec, 0, LV_ANIM_OFF);
    lv_obj_set_style_radius(bar_f0_sec, 3, LV_PART_MAIN);
    lv_obj_set_style_radius(bar_f0_sec, 3, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar_f0_sec, lv_color_hex(0x242426), LV_PART_MAIN);

    // 3 Authentic Circular Apple Watch Complications with subtle tinted rings
    auto make_circle_comp = [&](lv_align_t al, int dx, const lv_img_dsc_t *ico, uint32_t tint, uint32_t ring, lv_event_cb_t cb) {
        lv_obj_t *c = lv_btn_create(t_f0);
        lv_obj_set_size(c, 88, 88);
        lv_obj_align(c, al, dx, -18);
        lv_obj_set_style_radius(c, 44, 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(0x161618), 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(0x2C2C2E), LV_STATE_PRESSED);
        lv_obj_set_style_shadow_width(c, 0, 0);
        lv_obj_set_style_border_width(c, 2, 0);
        lv_obj_set_style_border_color(c, lv_color_hex(ring), 0);
        if (cb) lv_obj_add_event_cb(c, cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *im = make_sf_icon(c, ico, tint);
        lv_obj_center(im);
        return c;
    };

    make_circle_comp(LV_ALIGN_BOTTOM_LEFT,  32, &sf_ico_msg,   0x0A84FF, 0x163459, [](lv_event_t*){ go_messenger_list(); });
    make_circle_comp(LV_ALIGN_BOTTOM_MID,    0, &sf_ico_music, 0xFF9F0A, 0x3D2605, [](lv_event_t*){ show_screen(scr_music); });
    make_circle_comp(LV_ALIGN_BOTTOM_RIGHT,-32, &sf_ico_wifi,  0x64D2FF, 0x163459, [](lv_event_t*){ toggle_control_center(); });

    lv_obj_add_event_cb(t_f0, [](lv_event_t*){ apply_ultra_theme(g_theme_idx + 1); }, LV_EVENT_SHORT_CLICKED, nullptr);
    apply_ultra_theme(0);

    // ── FACE 1: Activity ──
    lv_obj_t *f1t = lv_label_create(t_f1);
    lv_label_set_text(f1t, "АКТИВНОСТЬ");
    lv_obj_set_style_text_color(f1t, lv_color_hex(0xFA114F), 0);
    lv_obj_set_style_text_font(f1t, &sf_compact_22, 0);
    lv_obj_align(f1t, LV_ALIGN_TOP_LEFT, 24, 24);

    lbl_f1_time = lv_label_create(t_f1);
    lv_label_set_text(lbl_f1_time, "21:52");
    lv_obj_set_style_text_color(lbl_f1_time, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl_f1_time, &sf_compact_72, 0);
    lv_obj_align(lbl_f1_time, LV_ALIGN_TOP_MID, 0, 74);

    lbl_f1_steps = lv_label_create(t_f1);
    lv_label_set_text(lbl_f1_steps, "1240 / 6000 шагов");
    lv_obj_set_style_text_color(lbl_f1_steps, lv_color_hex(0x92E82A), 0);
    lv_obj_set_style_text_font(lbl_f1_steps, &sf_compact_22, 0);
    lv_obj_align(lbl_f1_steps, LV_ALIGN_CENTER, 0, -24);

    bar_f1_steps = lv_bar_create(t_f1);
    lv_obj_set_size(bar_f1_steps, 350, 22);
    lv_obj_align(bar_f1_steps, LV_ALIGN_CENTER, 0, 14);
    lv_bar_set_range(bar_f1_steps, 0, 100);
    lv_obj_set_style_radius(bar_f1_steps, 11, LV_PART_MAIN);
    lv_obj_set_style_radius(bar_f1_steps, 11, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar_f1_steps, lv_color_hex(0x1A3306), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar_f1_steps, lv_color_hex(0x92E82A), LV_PART_INDICATOR);

    lv_obj_t *bl = lv_label_create(t_f1);
    lv_label_set_text(bl, "Заряд батареи");
    lv_obj_set_style_text_color(bl, lv_color_hex(0x00F5EA), 0);
    lv_obj_set_style_text_font(bl, &sf_compact_22, 0);
    lv_obj_align(bl, LV_ALIGN_CENTER, 0, 62);

    bar_f1_bat = lv_bar_create(t_f1);
    lv_obj_set_size(bar_f1_bat, 350, 22);
    lv_obj_align(bar_f1_bat, LV_ALIGN_CENTER, 0, 100);
    lv_bar_set_range(bar_f1_bat, 0, 100);
    lv_obj_set_style_radius(bar_f1_bat, 11, LV_PART_MAIN);
    lv_obj_set_style_radius(bar_f1_bat, 11, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar_f1_bat, lv_color_hex(0x053331), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar_f1_bat, lv_color_hex(0x00F5EA), LV_PART_INDICATOR);

    lbl_f1_imu = lv_label_create(t_f1);
    lv_label_set_text(lbl_f1_imu, "IMU: 0.00  0.00  1.00");
    lv_obj_set_style_text_color(lbl_f1_imu, lv_color_hex(0x8E8E93), 0);
    lv_obj_set_style_text_font(lbl_f1_imu, &sf_compact_16, 0);
    lv_obj_align(lbl_f1_imu, LV_ALIGN_BOTTOM_MID, 0, -40);

    // ── FACE 2: watchOS California / Night Analog (Pure AMOLED!) ──
    const int cx = LCD_W / 2, cy = LCD_H / 2;
    auto mk_num = [&](const char *txt, lv_align_t al, int dx, int dy) {
        lv_obj_t *l = lv_label_create(t_f2);
        lv_label_set_text(l, txt);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_obj_set_style_text_font(l, &sf_compact_30, 0);
        lv_obj_align(l, al, dx, dy);
    };
    mk_num("12", LV_ALIGN_TOP_MID,    0,  46);
    mk_num("6",  LV_ALIGN_BOTTOM_MID, 0, -46);
    mk_num("9",  LV_ALIGN_LEFT_MID,  24,   0);
    mk_num("3",  LV_ALIGN_RIGHT_MID,-24,   0);

    lv_obj_t *b2 = lv_label_create(t_f2);
    lv_label_set_text(b2, "SKALA ULTRA");
    lv_obj_set_style_text_color(b2, lv_color_hex(0x636366), 0);
    lv_obj_set_style_text_font(b2, &sf_compact_16, 0);
    lv_obj_align(b2, LV_ALIGN_CENTER, 0, -76);

    lbl_f2_date = lv_label_create(t_f2);
    lv_label_set_text(lbl_f2_date, "1 ДЕК");
    lv_obj_set_style_text_color(lbl_f2_date, lv_color_hex(0xFF9F0A), 0);
    lv_obj_set_style_text_font(lbl_f2_date, &sf_compact_22, 0);
    lv_obj_align(lbl_f2_date, LV_ALIGN_CENTER, 0, 76);

    line_h = lv_line_create(t_f2);
    lv_obj_set_style_line_width(line_h, 10, 0);
    lv_obj_set_style_line_color(line_h, lv_color_white(), 0);
    lv_obj_set_style_line_rounded(line_h, true, 0);

    line_m = lv_line_create(t_f2);
    lv_obj_set_style_line_width(line_m, 6, 0);
    lv_obj_set_style_line_color(line_m, lv_color_hex(0xE5E5EA), 0);
    lv_obj_set_style_line_rounded(line_m, true, 0);

    line_s = lv_line_create(t_f2);
    lv_obj_set_style_line_width(line_s, 3, 0);
    lv_obj_set_style_line_color(line_s, lv_color_hex(0xFF9F0A), 0);
    lv_obj_set_style_line_rounded(line_s, true, 0);

    lv_obj_t *cap = lv_obj_create(t_f2);
    lv_obj_set_size(cap, 16, 16);
    lv_obj_set_style_radius(cap, 8, 0);
    lv_obj_set_style_bg_color(cap, lv_color_hex(0xFF9F0A), 0);
    lv_obj_set_style_border_width(cap, 0, 0);
    lv_obj_set_pos(cap, cx - 8, cy - 8);

    // ── TILE (0,0): SKALA MESSENGER (Live Sync + Cloud Status!) ──
    lbl_msg_status = lv_label_create(t_msg);
    lv_label_set_text(lbl_msg_status, "SKALA ЧАТЫ");
    lv_obj_set_style_text_color(lbl_msg_status, lv_color_hex(0x0A84FF), 0);
    lv_obj_set_style_text_font(lbl_msg_status, &sf_compact_22, 0);
    lv_obj_align(lbl_msg_status, LV_ALIGN_TOP_LEFT, 24, 24);

    lv_obj_t *syncb = make_pill(t_msg, "Синхр.", 0x1C1C1E, 108, 44, [](lv_event_t*){
        if (lbl_msg_status) lv_label_set_text(lbl_msg_status, "Загрузка...");
        lv_timer_handler();
        skala_sync_chats();
        rebuild_messenger_list();
    }, &sf_compact_16);
    lv_obj_align(syncb, LV_ALIGN_TOP_RIGHT, -16, 16);

    msg_list_box = lv_obj_create(t_msg);
    lv_obj_set_size(msg_list_box, 392, 412);
    lv_obj_align(msg_list_box, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_bg_opa(msg_list_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(msg_list_box, 0, 0);
    lv_obj_set_style_pad_all(msg_list_box, 6, 0);
    lv_obj_set_style_pad_row(msg_list_box, 12, 0);
    lv_obj_set_flex_flow(msg_list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(msg_list_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollbar_mode(msg_list_box, LV_SCROLLBAR_MODE_OFF);
    rebuild_messenger_list();

    lv_obj_set_tile_id(tv_main, 0, 1, LV_ANIM_OFF);
}

// ══════════════════════════════════════════════════════════════
// AUTHENTIC watchOS 11 CONTROL CENTER (Pure Apple SF Symbols!)
// Tap Wi-Fi = Toggle ON/OFF | Hold Wi-Fi = Scan & Choose Network!
// ══════════════════════════════════════════════════════════════
static void build_control_center_screen() {
    scr_cc = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_cc, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_cc, LV_OPA_COVER, 0);

    lbl_cc_status = lv_label_create(scr_cc);
    lv_label_set_text(lbl_cc_status, "Disconnected");
    lv_obj_set_style_text_color(lbl_cc_status, lv_color_hex(0x8E8E93), 0);
    lv_obj_set_style_text_font(lbl_cc_status, &sf_compact_16, 0);
    lv_obj_set_width(lbl_cc_status, 270);
    lv_label_set_long_mode(lbl_cc_status, LV_LABEL_LONG_DOT);
    lv_obj_align(lbl_cc_status, LV_ALIGN_TOP_LEFT, 22, 18);

    lbl_cc_time = lv_label_create(scr_cc);
    lv_label_set_text(lbl_cc_time, "21:52");
    lv_obj_set_style_text_color(lbl_cc_time, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl_cc_time, &sf_compact_22, 0);
    lv_obj_align(lbl_cc_time, LV_ALIGN_TOP_RIGHT, -22, 14);

    lv_obj_t *grid = lv_obj_create(scr_cc);
    lv_obj_set_size(grid, 392, 444);
    lv_obj_align(grid, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(grid, 0, 0);
    lv_obj_set_style_pad_all(grid, 8, 0);
    lv_obj_set_style_pad_row(grid, 14, 0);
    lv_obj_set_style_pad_column(grid, 14, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_OFF);

    // 1. Cellular / LTE (SF Symbol)
    btn_cc_lte = make_cc_capsule(grid, &sf_ico_lte, 0x2C2C2E);
    lv_obj_add_event_cb(btn_cc_lte, [](lv_event_t*) {
        g_lte_enabled = !g_lte_enabled;
        if (g_lte_enabled) g_airplane_enabled = false;
        if (lbl_mus_title) {
        String title = music_current_title();
        lv_label_set_text(lbl_mus_title, title.c_str());
        if (img_mus_play) lv_img_set_src(img_mus_play, g_music_playing ? &sf_ico_pause : &sf_ico_play);
        if (bar_mus_prog) lv_bar_set_value(bar_mus_prog, g_music_pct, LV_ANIM_OFF);
        if (lbl_mus_sub) {
            if (WiFi.status() == WL_CONNECTED) {
                char sb[64];
                snprintf(sb, sizeof(sb), "%d трек(ов) • http://%s", g_track_count, WiFi.localIP().toString().c_str());
                lv_label_set_text(lbl_mus_sub, sb);
            } else {
                char sb[48];
                snprintf(sb, sizeof(sb), "%d трек(ов) в памяти", g_track_count);
                lv_label_set_text(lbl_mus_sub, sb);
            }
        }
    }

    if (dot_f0_wifi) {
        lv_obj_set_style_bg_color(dot_f0_wifi,
            lv_color_hex(WiFi.status() == WL_CONNECTED ? 0x0A84FF : 0x3A3A3C), 0);
    }

    refresh_cc_tiles();
    }, LV_EVENT_CLICKED, nullptr);

    // 2. Wi-Fi (SF Symbol) — TAP = toggle ON/OFF, LONG PRESS = Choose Network!
    btn_cc_wifi = make_cc_capsule(grid, &sf_ico_wifi, 0x0A84FF);
    lv_obj_add_event_cb(btn_cc_wifi, [](lv_event_t*) {
        g_wifi_long_fired = true;
        start_wifi_scan_screen();
    }, LV_EVENT_LONG_PRESSED, nullptr);
    lv_obj_add_event_cb(btn_cc_wifi, [](lv_event_t*) {
        if (g_wifi_long_fired) { g_wifi_long_fired = false; return; }
        g_wifi_enabled = !g_wifi_enabled;
        if (g_wifi_enabled) {
            g_airplane_enabled = false;
            if (g_wifi_ssid.length()) {
                WiFi.mode(WIFI_STA);
                WiFi.begin(g_wifi_ssid.c_str(), g_wifi_pass.c_str());
            } else {
                start_wifi_scan_screen();
                return;
            }
        } else {
            WiFi.disconnect(true);
            WiFi.mode(WIFI_OFF);
        }
        if (lbl_mus_title) {
        String title = music_current_title();
        lv_label_set_text(lbl_mus_title, title.c_str());
        if (img_mus_play) lv_img_set_src(img_mus_play, g_music_playing ? &sf_ico_pause : &sf_ico_play);
        if (bar_mus_prog) lv_bar_set_value(bar_mus_prog, g_music_pct, LV_ANIM_OFF);
        if (lbl_mus_sub) {
            if (WiFi.status() == WL_CONNECTED) {
                char sb[64];
                snprintf(sb, sizeof(sb), "%d трек(ов) • http://%s", g_track_count, WiFi.localIP().toString().c_str());
                lv_label_set_text(lbl_mus_sub, sb);
            } else {
                char sb[48];
                snprintf(sb, sizeof(sb), "%d трек(ов) в памяти", g_track_count);
                lv_label_set_text(lbl_mus_sub, sb);
            }
        }
    }

    if (dot_f0_wifi) {
        lv_obj_set_style_bg_color(dot_f0_wifi,
            lv_color_hex(WiFi.status() == WL_CONNECTED ? 0x0A84FF : 0x3A3A3C), 0);
    }

    refresh_cc_tiles();
    }, LV_EVENT_CLICKED, nullptr);

    // 3. Airplane Mode (SF Symbol)
    btn_cc_air = make_cc_capsule(grid, &sf_ico_airplane, 0x2C2C2E);
    lv_obj_add_event_cb(btn_cc_air, [](lv_event_t*) {
        g_airplane_enabled = !g_airplane_enabled;
        if (g_airplane_enabled) {
            WiFi.disconnect(true);
            WiFi.mode(WIFI_OFF);
        } else if (g_wifi_enabled && g_wifi_ssid.length()) {
            WiFi.mode(WIFI_STA);
            WiFi.begin(g_wifi_ssid.c_str(), g_wifi_pass.c_str());
        }
        if (lbl_mus_title) {
        String title = music_current_title();
        lv_label_set_text(lbl_mus_title, title.c_str());
        if (img_mus_play) lv_img_set_src(img_mus_play, g_music_playing ? &sf_ico_pause : &sf_ico_play);
        if (bar_mus_prog) lv_bar_set_value(bar_mus_prog, g_music_pct, LV_ANIM_OFF);
        if (lbl_mus_sub) {
            if (WiFi.status() == WL_CONNECTED) {
                char sb[64];
                snprintf(sb, sizeof(sb), "%d трек(ов) • http://%s", g_track_count, WiFi.localIP().toString().c_str());
                lv_label_set_text(lbl_mus_sub, sb);
            } else {
                char sb[48];
                snprintf(sb, sizeof(sb), "%d трек(ов) в памяти", g_track_count);
                lv_label_set_text(lbl_mus_sub, sb);
            }
        }
    }

    if (dot_f0_wifi) {
        lv_obj_set_style_bg_color(dot_f0_wifi,
            lv_color_hex(WiFi.status() == WL_CONNECTED ? 0x0A84FF : 0x3A3A3C), 0);
    }

    refresh_cc_tiles();
    }, LV_EVENT_CLICKED, nullptr);

    // 4. Battery % Capsule (Authentic watchOS green % pill!)
    btn_cc_bat = make_cc_capsule(grid, nullptr, 0x1C3B24);
    lv_obj_t *bl = lv_label_create(btn_cc_bat);
    lv_label_set_text(bl, "100%");
    lv_obj_set_style_text_color(bl, lv_color_hex(0x30D158), 0);
    lv_obj_set_style_text_font(bl, &sf_compact_30, 0);
    lv_obj_center(bl);
    lv_obj_add_event_cb(btn_cc_bat, [](lv_event_t*) {
        show_screen(scr_main);
        lv_obj_set_tile_id(tv_main, 1, 1, LV_ANIM_OFF);
    }, LV_EVENT_CLICKED, nullptr);

    // 5. Flashlight (SF Symbol)
    lv_obj_t *b_fl = make_cc_capsule(grid, &sf_ico_flash, 0x2C2C2E);
    lv_obj_add_event_cb(b_fl, [](lv_event_t*) {
        gfx->setBrightness(255);
        show_screen(scr_flashlight);
    }, LV_EVENT_CLICKED, nullptr);

    // 6. Sleep / Moon (SF Symbol)
    lv_obj_t *b_sl = make_cc_capsule(grid, &sf_ico_moon, 0x2C2C2E);
    lv_obj_add_event_cb(b_sl, [](lv_event_t*) {
        set_screen_power(false);
    }, LV_EVENT_CLICKED, nullptr);

    // 7. Cloud OTA (SF Symbol)
    lv_obj_t *b_ota = make_cc_capsule(grid, &sf_ico_ota, 0x5E5CE6);
    lv_obj_add_event_cb(b_ota, [](lv_event_t*) {
        show_screen(scr_ota);
    }, LV_EVENT_CLICKED, nullptr);

    // 8. Power Menu (SF Symbol)
    lv_obj_t *b_pw = make_cc_capsule(grid, &sf_ico_power, 0x2C2C2E, 0xFF375F);
    lv_obj_add_event_cb(b_pw, [](lv_event_t*) {
        show_screen(scr_power);
    }, LV_EVENT_CLICKED, nullptr);

    // Brightness Slider at bottom
    lv_obj_t *sld = lv_slider_create(grid);
    lv_obj_set_size(sld, 360, 38);
    lv_slider_set_range(sld, 20, 255);
    lv_slider_set_value(sld, g_oled_bright, LV_ANIM_OFF);
    lv_obj_set_style_radius(sld, 19, LV_PART_MAIN);
    lv_obj_set_style_radius(sld, 19, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sld, lv_color_hex(0x2C2C2E), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sld, lv_color_hex(0xFF9F0A), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sld, lv_color_white(), LV_PART_KNOB);
    lv_obj_add_event_cb(sld, [](lv_event_t *e) {
        g_oled_bright = (uint8_t)lv_slider_get_value(lv_event_get_target(e));
        gfx->setBrightness(g_oled_bright);
    }, LV_EVENT_VALUE_CHANGED, nullptr);

    if (lbl_mus_title) {
        String title = music_current_title();
        lv_label_set_text(lbl_mus_title, title.c_str());
        if (img_mus_play) lv_img_set_src(img_mus_play, g_music_playing ? &sf_ico_pause : &sf_ico_play);
        if (bar_mus_prog) lv_bar_set_value(bar_mus_prog, g_music_pct, LV_ANIM_OFF);
        if (lbl_mus_sub) {
            if (WiFi.status() == WL_CONNECTED) {
                char sb[64];
                snprintf(sb, sizeof(sb), "%d трек(ов) • http://%s", g_track_count, WiFi.localIP().toString().c_str());
                lv_label_set_text(lbl_mus_sub, sb);
            } else {
                char sb[48];
                snprintf(sb, sizeof(sb), "%d трек(ов) в памяти", g_track_count);
                lv_label_set_text(lbl_mus_sub, sb);
            }
        }
    }

    if (dot_f0_wifi) {
        lv_obj_set_style_bg_color(dot_f0_wifi,
            lv_color_hex(WiFi.status() == WL_CONNECTED ? 0x0A84FF : 0x3A3A3C), 0);
    }

    refresh_cc_tiles();
}

// ══════════════════════════════════════════════════════════════
// APPLE WATCH "CHOOSE NETWORK" + ON-WATCH PASSWORD KEYBOARD
// ══════════════════════════════════════════════════════════════
static void build_wifi_screens() {
    // 1. Choose Network List
    scr_wifi = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_wifi, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_wifi, LV_OPA_COVER, 0);

    lv_obj_t *bk = lv_btn_create(scr_wifi);
    lv_obj_set_size(bk, 54, 54);
    lv_obj_align(bk, LV_ALIGN_TOP_LEFT, 14, 14);
    lv_obj_set_style_radius(bk, 27, 0);
    lv_obj_set_style_bg_color(bk, lv_color_hex(0x1C1C1E), 0);
    lv_obj_set_style_shadow_width(bk, 0, 0);
    lv_obj_set_style_border_width(bk, 0, 0);
    lv_obj_add_event_cb(bk, [](lv_event_t*){ show_screen(scr_cc); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *bki = make_sf_icon(bk, &sf_ico_back, 0xFFFFFF);
    lv_obj_center(bki);

    lbl_wifi_hdr = lv_label_create(scr_wifi);
    lv_label_set_text(lbl_wifi_hdr, "Wi-Fi");
    lv_obj_set_style_text_color(lbl_wifi_hdr, lv_color_hex(0x0A84FF), 0);
    lv_obj_set_style_text_font(lbl_wifi_hdr, &sf_compact_22, 0);
    lv_obj_align(lbl_wifi_hdr, LV_ALIGN_TOP_MID, -10, 26);

    lv_obj_t *qrb = make_pill(scr_wifi, "QR", 0x0A84FF, 82, 48, [](lv_event_t*){
        open_wifi_qr_screen("");
    }, &sf_compact_22);
    lv_obj_align(qrb, LV_ALIGN_TOP_RIGHT, -14, 16);

    wifi_list_box = lv_obj_create(scr_wifi);
    lv_obj_set_size(wifi_list_box, 392, 412);
    lv_obj_align(wifi_list_box, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_bg_opa(wifi_list_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(wifi_list_box, 0, 0);
    lv_obj_set_style_pad_all(wifi_list_box, 6, 0);
    lv_obj_set_style_pad_row(wifi_list_box, 10, 0);
    lv_obj_set_flex_flow(wifi_list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(wifi_list_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollbar_mode(wifi_list_box, LV_SCROLLBAR_MODE_OFF);

    // 2. On-Watch Password Entry Screen (with QR Phone Button + Shift Aa!)
    scr_wifi_pass = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_wifi_pass, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_wifi_pass, LV_OPA_COVER, 0);

    lv_obj_t *cb = make_pill(scr_wifi_pass, "Назад", 0x2C2C2E, 88, 44, [](lv_event_t*){
        show_screen(scr_wifi);
    }, &sf_compact_16);
    lv_obj_align(cb, LV_ALIGN_TOP_LEFT, 10, 14);

    lv_obj_t *shb = make_pill(scr_wifi_pass, "Aa", 0x3A3A3C, 66, 44, [](lv_event_t*){
        if (!kb_wifi_pass) return;
        lv_keyboard_mode_t m = lv_keyboard_get_mode(kb_wifi_pass);
        lv_keyboard_set_mode(kb_wifi_pass,
            (m == LV_KEYBOARD_MODE_TEXT_LOWER) ? LV_KEYBOARD_MODE_TEXT_UPPER : LV_KEYBOARD_MODE_TEXT_LOWER);
    }, &sf_compact_22);
    lv_obj_align(shb, LV_ALIGN_TOP_LEFT, 106, 14);

    lv_obj_t *qpb = make_pill(scr_wifi_pass, "QR", 0x30D158, 76, 44, [](lv_event_t*){
        open_wifi_qr_screen(g_sel_ssid);
    }, &sf_compact_22);
    lv_obj_align(qpb, LV_ALIGN_TOP_RIGHT, -118, 14);

    lv_obj_t *jb = make_pill(scr_wifi_pass, "Подкл.", 0x0A84FF, 100, 44, [](lv_event_t*){
        connect_to_wifi(g_sel_ssid, String(lv_textarea_get_text(ta_wifi_pass)));
    }, &sf_compact_16);
    lv_obj_align(jb, LV_ALIGN_TOP_RIGHT, -10, 14);

    lbl_pass_ssid = lv_label_create(scr_wifi_pass);
    lv_label_set_text(lbl_pass_ssid, "Wi-Fi");
    lv_obj_set_style_text_color(lbl_pass_ssid, lv_color_hex(0x8E8E93), 0);
    lv_obj_set_style_text_font(lbl_pass_ssid, &sf_compact_16, 0);
    lv_obj_align(lbl_pass_ssid, LV_ALIGN_TOP_MID, 0, 66);

    ta_wifi_pass = lv_textarea_create(scr_wifi_pass);
    lv_obj_set_size(ta_wifi_pass, 382, 54);
    lv_obj_align(ta_wifi_pass, LV_ALIGN_TOP_MID, 0, 92);
    lv_textarea_set_one_line(ta_wifi_pass, true);
    lv_textarea_set_placeholder_text(ta_wifi_pass, "Пароль (или нажми QR)");
    lv_obj_set_style_radius(ta_wifi_pass, 18, 0);
    lv_obj_set_style_bg_color(ta_wifi_pass, lv_color_hex(0x1C1C1E), 0);
    lv_obj_set_style_text_color(ta_wifi_pass, lv_color_white(), 0);
    lv_obj_set_style_text_font(ta_wifi_pass, &sf_compact_22, 0);
    lv_obj_set_style_border_color(ta_wifi_pass, lv_color_hex(0x0A84FF), 0);
    lv_obj_set_style_border_width(ta_wifi_pass, 2, 0);

    kb_wifi_pass = lv_keyboard_create(scr_wifi_pass);
    lv_obj_set_size(kb_wifi_pass, 404, 330);
    lv_obj_align(kb_wifi_pass, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_keyboard_set_textarea(kb_wifi_pass, ta_wifi_pass);
    lv_obj_set_style_bg_color(kb_wifi_pass, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_color(kb_wifi_pass, lv_color_hex(0x2C2C2E), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb_wifi_pass, lv_color_hex(0x0A84FF), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(kb_wifi_pass, lv_color_white(), LV_PART_ITEMS);
    lv_obj_set_style_text_font(kb_wifi_pass, &sf_compact_22, LV_PART_ITEMS);
    lv_obj_set_style_radius(kb_wifi_pass, 12, LV_PART_ITEMS);
    lv_obj_add_event_cb(kb_wifi_pass, [](lv_event_t *e) {
        if (lv_event_get_code(e) == LV_EVENT_READY) {
            connect_to_wifi(g_sel_ssid, String(lv_textarea_get_text(ta_wifi_pass)));
        }
    }, LV_EVENT_READY, nullptr);

    // 3. QR Code Phone-Connect Screen (Scan with iPhone/Android Camera!)
    scr_wifi_qr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_wifi_qr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_wifi_qr, LV_OPA_COVER, 0);

    lv_obj_t *qrt = lv_label_create(scr_wifi_qr);
    lv_label_set_text(qrt, "ВВОД С ТЕЛЕФОНА");
    lv_obj_set_style_text_color(qrt, lv_color_hex(0x0A84FF), 0);
    lv_obj_set_style_text_font(qrt, &sf_compact_22, 0);
    lv_obj_align(qrt, LV_ALIGN_TOP_MID, 0, 22);

    // Crisp white rounded card for instant camera QR focus
    lv_obj_t *qcard = lv_obj_create(scr_wifi_qr);
    lv_obj_set_size(qcard, 268, 268);
    lv_obj_align(qcard, LV_ALIGN_CENTER, 0, -34);
    lv_obj_set_style_radius(qcard, 24, 0);
    lv_obj_set_style_bg_color(qcard, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(qcard, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(qcard, 0, 0);
    lv_obj_clear_flag(qcard, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *qr = lv_qrcode_create(qcard, 232, lv_color_black(), lv_color_white());
    const char *qr_payload = "WIFI:T:nopass;S:SKALA-Watch;;";
    lv_qrcode_update(qr, qr_payload, strlen(qr_payload));
    lv_obj_center(qr);

    lbl_qr_sub = lv_label_create(scr_wifi_qr);
    lv_label_set_text(lbl_qr_sub, "Наведи камеру телефона\nWi-Fi: SKALA-Watch");
    lv_obj_set_style_text_align(lbl_qr_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(lbl_qr_sub, lv_color_hex(0xE5E5EA), 0);
    lv_obj_set_style_text_font(lbl_qr_sub, &sf_compact_16, 0);
    lv_obj_align(lbl_qr_sub, LV_ALIGN_BOTTOM_MID, 0, -84);

    lv_obj_t *qbk = make_pill(scr_wifi_qr, "Отмена", 0x2C2C2E, 180, 50, [](lv_event_t*){
        ota_stop_ap_portal();
        show_screen(scr_cc);
    }, &sf_compact_22);
    lv_obj_align(qbk, LV_ALIGN_BOTTOM_MID, 0, -20);
}

// ── Power Menu (Hold PWR) ──
static void build_power_screen() {
    scr_power = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_power, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_power, LV_OPA_COVER, 0);

    lv_obj_t *pt = lv_label_create(scr_power);
    lv_label_set_text(pt, "ПИТАНИЕ");
    lv_obj_set_style_text_color(pt, lv_color_hex(0x8E8E93), 0);
    lv_obj_set_style_text_font(pt, &sf_compact_22, 0);
    lv_obj_align(pt, LV_ALIGN_TOP_MID, 0, 38);

    lv_obj_t *p1 = make_pill(scr_power, "Выключить", 0xFF375F, 340, 74, [](lv_event_t*) {
        set_screen_power(false);
        delay(200);
        esp_deep_sleep_start();
    }, &sf_compact_30);
    lv_obj_align(p1, LV_ALIGN_CENTER, 0, -68);

    lv_obj_t *p2 = make_pill(scr_power, "Перезагрузить", 0xFF9F0A, 340, 74, [](lv_event_t*) {
        ESP.restart();
    }, &sf_compact_30);
    lv_obj_align(p2, LV_ALIGN_CENTER, 0, 24);

    lv_obj_t *p3 = make_pill(scr_power, "Отмена", 0x2C2C2E, 260, 62, [](lv_event_t*) {
        go_home();
    }, &sf_compact_22);
    lv_obj_align(p3, LV_ALIGN_BOTTOM_MID, 0, -44);
}

// ── Build Sub-Screens (SKALA Chat, Cloud OTA, Flashlight) ──
static void build_sub_screens() {
    scr_chat = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_chat, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_chat, LV_OPA_COVER, 0);

    lv_obj_t *bk = lv_btn_create(scr_chat);
    lv_obj_set_size(bk, 54, 54);
    lv_obj_align(bk, LV_ALIGN_TOP_LEFT, 14, 14);
    lv_obj_set_style_radius(bk, 27, 0);
    lv_obj_set_style_bg_color(bk, lv_color_hex(0x1C1C1E), 0);
    lv_obj_set_style_shadow_width(bk, 0, 0);
    lv_obj_set_style_border_width(bk, 0, 0);
    lv_obj_add_event_cb(bk, [](lv_event_t*){ go_messenger_list(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *bki = make_sf_icon(bk, &sf_ico_back, 0xFFFFFF);
    lv_obj_center(bki);

    lbl_chat_title = lv_label_create(scr_chat);
    lv_label_set_text(lbl_chat_title, "Офис SKALA");
    lv_obj_set_style_text_color(lbl_chat_title, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl_chat_title, &sf_compact_22, 0);
    lv_obj_align(lbl_chat_title, LV_ALIGN_TOP_RIGHT, -20, 26);

    chat_msgs_box = lv_obj_create(scr_chat);
    lv_obj_set_size(chat_msgs_box, 386, 300);
    lv_obj_align(chat_msgs_box, LV_ALIGN_TOP_MID, 0, 76);
    lv_obj_set_style_bg_opa(chat_msgs_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(chat_msgs_box, 0, 0);
    lv_obj_set_style_pad_all(chat_msgs_box, 6, 0);
    lv_obj_set_style_pad_row(chat_msgs_box, 10, 0);
    lv_obj_set_flex_flow(chat_msgs_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollbar_mode(chat_msgs_box, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *q1 = make_pill(scr_chat, "Ок!", 0x0A84FF, 110, 52, [](lv_event_t*){ send_watch_reply("Ок!"); });
    lv_obj_align(q1, LV_ALIGN_BOTTOM_LEFT, 18, -22);
    lv_obj_t *q2 = make_pill(scr_chat, "В пути", 0x0A84FF, 126, 52, [](lv_event_t*){ send_watch_reply("В пути, скоро буду"); });
    lv_obj_align(q2, LV_ALIGN_BOTTOM_MID, -4, -22);
    lv_obj_t *q3 = make_pill(scr_chat, "Голос", 0xFF9F0A, 114, 52, [](lv_event_t*){
        if (lbl_voice_st) lv_label_set_text(lbl_voice_st, g_mic_ok ? "Нажми «Записать» (3с)" : "Микрофон не найден");
        if (bar_voice_lvl) lv_bar_set_value(bar_voice_lvl, 0, LV_ANIM_OFF);
        show_screen(scr_voice);
    });
    lv_obj_align(q3, LV_ALIGN_BOTTOM_RIGHT, -18, -22);

    // Voice Recorder & STT-to-Chat Screen (ES7210 Mic -> SKALA Whisper Bridge!)
    scr_voice = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_voice, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_voice, LV_OPA_COVER, 0);

    lv_obj_t *vt = lv_label_create(scr_voice);
    lv_label_set_text(vt, "ГОЛОС SKALA");
    lv_obj_set_style_text_color(vt, lv_color_hex(0xFF9F0A), 0);
    lv_obj_set_style_text_font(vt, &sf_compact_30, 0);
    lv_obj_align(vt, LV_ALIGN_TOP_MID, 0, 28);

    lbl_voice_st = lv_label_create(scr_voice);
    lv_label_set_text(lbl_voice_st, "Нажми «Записать» (3с)");
    lv_obj_set_style_text_align(lbl_voice_st, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(lbl_voice_st, lv_color_hex(0xE5E5EA), 0);
    lv_obj_set_style_text_font(lbl_voice_st, &sf_compact_22, 0);
    lv_obj_align(lbl_voice_st, LV_ALIGN_TOP_MID, 0, 86);

    bar_voice_lvl = lv_bar_create(scr_voice);
    lv_obj_set_size(bar_voice_lvl, 340, 18);
    lv_obj_align(bar_voice_lvl, LV_ALIGN_CENTER, 0, -56);
    lv_bar_set_range(bar_voice_lvl, 0, 100);
    lv_obj_set_style_radius(bar_voice_lvl, 9, LV_PART_MAIN);
    lv_obj_set_style_radius(bar_voice_lvl, 9, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar_voice_lvl, lv_color_hex(0x1C1C1E), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar_voice_lvl, lv_color_hex(0xFF9F0A), LV_PART_INDICATOR);

    lv_obj_t *vb1 = make_pill(scr_voice, "Записать (3с)", 0xFF9F0A, 340, 62, [](lv_event_t*){
        lv_label_set_text(lbl_voice_st, "Говори в часы...");
        g_voice_rec_req = true;
    });
    lv_obj_align(vb1, LV_ALIGN_CENTER, 0, 8);

    lv_obj_t *vb2 = make_pill(scr_voice, "Слушать", 0x0A84FF, 164, 58, [](lv_event_t*){
        lv_label_set_text(lbl_voice_st, "Воспроизведение...");
        g_voice_play_req = true;
    });
    lv_obj_align(vb2, LV_ALIGN_CENTER, -88, 84);

    lv_obj_t *vb3 = make_pill(scr_voice, "Отправить", 0x30D158, 164, 58, [](lv_event_t*){
        if (!g_voice_raw || g_voice_len <= 0) {
            if (lbl_voice_st) lv_label_set_text(lbl_voice_st, "Сначала запиши голос");
            return;
        }
        if (lbl_voice_st) lv_label_set_text(lbl_voice_st, "Распознаю голос...");
        g_voice_send_req = true;
    });
    lv_obj_align(vb3, LV_ALIGN_CENTER, 88, 84);

    lv_obj_t *vb4 = make_pill(scr_voice, "Назад", 0x2C2C2E, 180, 50, [](lv_event_t*){
        audio_free_clip();
        show_screen(scr_chat);
    });
    lv_obj_align(vb4, LV_ALIGN_BOTTOM_MID, 0, -24);

    // Apple Watch Music (Now Playing — MP3 Player + ES8311 Speaker!)
    scr_music = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_music, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_music, LV_OPA_COVER, 0);

    lv_obj_t *mbk = lv_btn_create(scr_music);
    lv_obj_set_size(mbk, 54, 54);
    lv_obj_align(mbk, LV_ALIGN_TOP_LEFT, 14, 14);
    lv_obj_set_style_radius(mbk, 27, 0);
    lv_obj_set_style_bg_color(mbk, lv_color_hex(0x1C1C1E), 0);
    lv_obj_set_style_shadow_width(mbk, 0, 0);
    lv_obj_set_style_border_width(mbk, 0, 0);
    lv_obj_add_event_cb(mbk, [](lv_event_t*){ go_home(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *mbki = make_sf_icon(mbk, &sf_ico_back, 0xFFFFFF);
    lv_obj_center(mbki);

    lv_obj_t *mhdr = lv_label_create(scr_music);
    lv_label_set_text(mhdr, "МУЗЫКА");
    lv_obj_set_style_text_color(mhdr, lv_color_hex(0xFA243C), 0);
    lv_obj_set_style_text_font(mhdr, &sf_compact_22, 0);
    lv_obj_align(mhdr, LV_ALIGN_TOP_RIGHT, -22, 26);

    lbl_mus_title = lv_label_create(scr_music);
    lv_label_set_text(lbl_mus_title, "SKALA Synth Demo");
    lv_obj_set_width(lbl_mus_title, 360);
    lv_label_set_long_mode(lbl_mus_title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_mus_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(lbl_mus_title, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl_mus_title, &sf_compact_30, 0);
    lv_obj_align(lbl_mus_title, LV_ALIGN_TOP_MID, 0, 96);

    lbl_mus_sub = lv_label_create(scr_music);
    lv_label_set_text(lbl_mus_sub, "Загрузи MP3 через браузер");
    lv_obj_set_style_text_align(lbl_mus_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(lbl_mus_sub, lv_color_hex(0x8E8E93), 0);
    lv_obj_set_style_text_font(lbl_mus_sub, &sf_compact_16, 0);
    lv_obj_align(lbl_mus_sub, LV_ALIGN_TOP_MID, 0, 144);

    bar_mus_prog = lv_bar_create(scr_music);
    lv_obj_set_size(bar_mus_prog, 340, 8);
    lv_obj_align(bar_mus_prog, LV_ALIGN_CENTER, 0, -48);
    lv_bar_set_range(bar_mus_prog, 0, 100);
    lv_obj_set_style_radius(bar_mus_prog, 4, LV_PART_MAIN);
    lv_obj_set_style_radius(bar_mus_prog, 4, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar_mus_prog, lv_color_hex(0x2C2C2E), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar_mus_prog, lv_color_hex(0xFA243C), LV_PART_INDICATOR);

    // Prev / Play-Pause / Next Controls
    auto mk_mbtn = [&](int sz, uint32_t bg, int dx, const lv_img_dsc_t *ico, lv_event_cb_t cb, lv_obj_t **out_img = nullptr) {
        lv_obj_t *b = lv_btn_create(scr_music);
        lv_obj_set_size(b, sz, sz);
        lv_obj_align(b, LV_ALIGN_CENTER, dx, 36);
        lv_obj_set_style_radius(b, sz / 2, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x48484A), LV_STATE_PRESSED);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *im = make_sf_icon(b, ico, 0xFFFFFF);
        lv_obj_center(im);
        if (out_img) *out_img = im;
        return b;
    };

    mk_mbtn(74, 0x1C1C1E, -124, &sf_ico_prev, [](lv_event_t*){ music_prev(); });
    mk_mbtn(98, 0xFA243C,    0, &sf_ico_play, [](lv_event_t*){ music_toggle_play(); }, &img_mus_play);
    mk_mbtn(74, 0x1C1C1E,  124, &sf_ico_next, [](lv_event_t*){ music_next(); });

    // Hardware ES8311 Volume Slider
    lv_obj_t *vsld = lv_slider_create(scr_music);
    lv_obj_set_size(vsld, 330, 32);
    lv_obj_align(vsld, LV_ALIGN_BOTTOM_MID, 0, -40);
    lv_slider_set_range(vsld, 0, 100);
    lv_slider_set_value(vsld, g_music_vol, LV_ANIM_OFF);
    lv_obj_set_style_radius(vsld, 16, LV_PART_MAIN);
    lv_obj_set_style_radius(vsld, 16, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(vsld, lv_color_hex(0x2C2C2E), LV_PART_MAIN);
    lv_obj_set_style_bg_color(vsld, lv_color_hex(0xFA243C), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(vsld, lv_color_white(), LV_PART_KNOB);
    lv_obj_add_event_cb(vsld, [](lv_event_t *e){
        music_set_volume((uint8_t)lv_slider_get_value(lv_event_get_target(e)));
    }, LV_EVENT_VALUE_CHANGED, nullptr);

    // Cloud OTA
    scr_ota = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_ota, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_ota, LV_OPA_COVER, 0);

    lv_obj_t *ot = lv_label_create(scr_ota);
    lv_label_set_text(ot, "SKALA OTA v" SKALA_FW_VERSION);
    lv_obj_set_style_text_color(ot, lv_color_hex(0x0A84FF), 0);
    lv_obj_set_style_text_font(ot, &sf_compact_30, 0);
    lv_obj_align(ot, LV_ALIGN_TOP_MID, 0, 28);

    lbl_ota_info = lv_label_create(scr_ota);
    lv_label_set_text(lbl_ota_info, "Подключи Wi-Fi (удерживай\nиконку Wi-Fi в пульте)\nи жми «Обновить»");
    lv_obj_set_style_text_align(lbl_ota_info, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(lbl_ota_info, lv_color_hex(0xE5E5EA), 0);
    lv_obj_set_style_text_font(lbl_ota_info, &sf_compact_22, 0);
    lv_obj_set_width(lbl_ota_info, 366);
    lv_obj_align(lbl_ota_info, LV_ALIGN_TOP_MID, 0, 86);

    bar_ota_prog = lv_bar_create(scr_ota);
    lv_obj_set_size(bar_ota_prog, 340, 16);
    lv_obj_align(bar_ota_prog, LV_ALIGN_CENTER, 0, -24);
    lv_bar_set_range(bar_ota_prog, 0, 100);
    lv_obj_set_style_bg_color(bar_ota_prog, lv_color_hex(0x1C1C1E), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar_ota_prog, lv_color_hex(0x30D158), LV_PART_INDICATOR);

    lv_obj_t *ob1 = make_pill(scr_ota, "Обновить по воздуху", 0x30D158, 340, 58, [](lv_event_t*){
        if (lbl_ota_info) lv_label_set_text(lbl_ota_info, "Запуск обновления...");
        g_ota_requested = true;
    });
    lv_obj_align(ob1, LV_ALIGN_CENTER, 0, 38);

    lv_obj_t *ob2 = make_pill(scr_ota, "Выбрать Wi-Fi сеть", 0x0A84FF, 340, 58, [](lv_event_t*){ start_wifi_scan_screen(); });
    lv_obj_align(ob2, LV_ALIGN_CENTER, 0, 110);

    lv_obj_t *ob3 = make_pill(scr_ota, "Назад", 0x2C2C2E, 180, 50, [](lv_event_t*){ show_screen(scr_cc); });
    lv_obj_align(ob3, LV_ALIGN_BOTTOM_MID, 0, -24);

    // Flashlight
    scr_flashlight = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_flashlight, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(scr_flashlight, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(scr_flashlight, [](lv_event_t*){
        gfx->setBrightness(g_oled_bright);
        go_home();
    }, LV_EVENT_CLICKED, nullptr);
}

// ── 1Hz Update + Automatic NTP Time Sync on Wi-Fi Connect! ──
static void update_ui_1hz() {
    if (!g_ntp_synced && WiFi.status() == WL_CONNECTED) {
        configTime(3 * 3600, 0, "pool.ntp.org", "time.google.com");
        struct tm ti;
        if (getLocalTime(&ti, 50) && ti.tm_year > 120) {
            WatchTime nt = {
                (uint16_t)(ti.tm_year + 1900), (uint8_t)(ti.tm_mon + 1),
                (uint8_t)ti.tm_mday, (uint8_t)ti.tm_wday,
                (uint8_t)ti.tm_hour, (uint8_t)ti.tm_min, (uint8_t)ti.tm_sec
            };
            rtc_write(nt);
            g_ntp_synced = true;
            Serial.println("[NET] NTP time synced to PCF85063 RTC!");
        }
    }

    if (!rtc_read(g_time)) {
        if (++g_time.second >= 60) {
            g_time.second = 0;
            if (++g_time.minute >= 60) {
                g_time.minute = 0;
                g_time.hour = (g_time.hour + 1) % 24;
            }
        }
    }
    g_bat_pct = axp2101_battery_pct();
    g_bat_chg = axp2101_is_charging();

    static const char *wdays[]  = {"ВС", "ПН", "ВТ", "СР", "ЧТ", "ПТ", "СБ"};
    static const char *months[] = {"", "ЯНВ", "ФЕВ", "МАР", "АПР", "МАЙ", "ИЮН",
                                   "ИЮЛ", "АВГ", "СЕН", "ОКТ", "НОЯ", "ДЕК"};
    uint8_t wd = g_time.weekday < 7 ? g_time.weekday : 0;
    uint8_t mo = (g_time.month >= 1 && g_time.month <= 12) ? g_time.month : 12;

    char buf[48];
    snprintf(buf, sizeof(buf), "%02u", g_time.hour);
    lv_label_set_text(lbl_f0_h, buf);
    snprintf(buf, sizeof(buf), "%02u", g_time.minute);
    lv_label_set_text(lbl_f0_m, buf);
    lv_bar_set_value(bar_f0_sec, g_time.second, LV_ANIM_OFF);

    snprintf(buf, sizeof(buf), "%s %u %s", wdays[wd], g_time.day, months[mo]);
    lv_label_set_text(lbl_f0_date, buf);

    snprintf(buf, sizeof(buf), "%d%%%s", g_bat_pct, g_bat_chg ? "+" : "");
    lv_label_set_text(lbl_f0_bat, buf);
    lv_bar_set_value(bar_f1_bat, g_bat_pct, LV_ANIM_OFF);
    if (btn_cc_bat) lv_label_set_text(lv_obj_get_child(btn_cc_bat, 0), buf);

    snprintf(buf, sizeof(buf), "%02u:%02u", g_time.hour, g_time.minute);
    lv_label_set_text(lbl_f1_time, buf);
    if (lbl_cc_time) lv_label_set_text(lbl_cc_time, buf);

    snprintf(buf, sizeof(buf), "%lu / 6000 шагов", (unsigned long)g_imu.steps);
    lv_label_set_text(lbl_f1_steps, buf);
    lv_bar_set_value(bar_f1_steps, min<int>(100, (int)(g_imu.steps * 100 / 6000)), LV_ANIM_OFF);

    // Update Face 2 Analog Hands
    if (line_h && line_m && line_s) {
        const int cx = LCD_W / 2, cy = LCD_H / 2;
        auto set_hand = [&](lv_obj_t *ln, lv_point_t p[2], float deg, float len, float tail) {
            float rad = (deg - 90.0f) * 3.14159265f / 180.0f;
            p[0] = {(lv_coord_t)(cx - cosf(rad) * tail), (lv_coord_t)(cy - sinf(rad) * tail)};
            p[1] = {(lv_coord_t)(cx + cosf(rad) * len),  (lv_coord_t)(cy + sinf(rad) * len)};
            lv_line_set_points(ln, p, 2);
        };
        set_hand(line_h, pts_h, ((g_time.hour % 12) + g_time.minute / 60.0f) * 30.0f, 92, 16);
        set_hand(line_m, pts_m, (g_time.minute + g_time.second / 60.0f) * 6.0f, 134, 20);
        set_hand(line_s, pts_s, g_time.second * 6.0f, 152, 26);
        if (lbl_f2_date) {
            snprintf(buf, sizeof(buf), "%u %s", g_time.day, months[mo]);
            lv_label_set_text(lbl_f2_date, buf);
        }
    }

    if (lbl_mus_title) {
        String title = music_current_title();
        lv_label_set_text(lbl_mus_title, title.c_str());
        if (img_mus_play) lv_img_set_src(img_mus_play, g_music_playing ? &sf_ico_pause : &sf_ico_play);
        if (bar_mus_prog) lv_bar_set_value(bar_mus_prog, g_music_pct, LV_ANIM_OFF);
        if (lbl_mus_sub) {
            if (WiFi.status() == WL_CONNECTED) {
                char sb[64];
                snprintf(sb, sizeof(sb), "%d трек(ов) • http://%s", g_track_count, WiFi.localIP().toString().c_str());
                lv_label_set_text(lbl_mus_sub, sb);
            } else {
                char sb[48];
                snprintf(sb, sizeof(sb), "%d трек(ов) в памяти", g_track_count);
                lv_label_set_text(lbl_mus_sub, sb);
            }
        }
    }

    if (dot_f0_wifi) {
        lv_obj_set_style_bg_color(dot_f0_wifi,
            lv_color_hex(WiFi.status() == WL_CONNECTED ? 0x0A84FF : 0x3A3A3C), 0);
    }

    refresh_cc_tiles();
}

void setup() {
    pinMode(PIN_BOOT_BTN, INPUT_PULLUP);
    Serial.begin(115200);
    delay(150);
    Serial.println("\n=== SKALA WATCH ULTRA OS v0.3 (SF SYMBOLS + WI-FI SCANNER) ===");

    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 400000);
    axp2101_init();
    ft3168_init();
    rtc_init_default();
    imu_init(g_imu);
    audio_init();
    music_init();
    g_music_uploaded_cb = []() { music_scan_tracks(); };

    if (!gfx->begin(80000000)) gfx->begin(40000000);
    gfx->fillScreen(0x0000);
    gfx->setBrightness(g_oled_bright);

    lv_init();
    size_t buf_px = LCD_W * 40;
    g_buf1 = (lv_color_t *)heap_caps_malloc(buf_px * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    lv_disp_draw_buf_init(&g_draw_buf, g_buf1, nullptr, buf_px);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res    = LCD_W;
    disp_drv.ver_res    = LCD_H;
    disp_drv.flush_cb   = disp_flush_cb;
    disp_drv.rounder_cb = disp_rounder_cb;
    disp_drv.draw_buf   = &g_draw_buf;
    lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type            = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb         = touch_read_cb;
    indev_drv.scroll_limit    = 6;
    indev_drv.scroll_throw    = 18;
    indev_drv.long_press_time = 500; // crisp 0.5s Apple Watch long-press!
    lv_indev_drv_register(&indev_drv);

    g_ota_progress_cb = on_ota_progress;
    g_wifi_saved_cb = []() {
        g_wifi_enabled = true;
        g_airplane_enabled = false;
        g_ntp_synced = false;
        if (lbl_mus_title) {
        String title = music_current_title();
        lv_label_set_text(lbl_mus_title, title.c_str());
        if (img_mus_play) lv_img_set_src(img_mus_play, g_music_playing ? &sf_ico_pause : &sf_ico_play);
        if (bar_mus_prog) lv_bar_set_value(bar_mus_prog, g_music_pct, LV_ANIM_OFF);
        if (lbl_mus_sub) {
            if (WiFi.status() == WL_CONNECTED) {
                char sb[64];
                snprintf(sb, sizeof(sb), "%d трек(ов) • http://%s", g_track_count, WiFi.localIP().toString().c_str());
                lv_label_set_text(lbl_mus_sub, sb);
            } else {
                char sb[48];
                snprintf(sb, sizeof(sb), "%d трек(ов) в памяти", g_track_count);
                lv_label_set_text(lbl_mus_sub, sb);
            }
        }
    }

    if (dot_f0_wifi) {
        lv_obj_set_style_bg_color(dot_f0_wifi,
            lv_color_hex(WiFi.status() == WL_CONNECTED ? 0x0A84FF : 0x3A3A3C), 0);
    }

    refresh_cc_tiles();
        show_screen(scr_cc);
    };
    ota_init();
    skala_load_messenger_cfg();

    build_main_screen();
    build_control_center_screen();
    build_wifi_screens();
    build_power_screen();
    build_sub_screens();
    update_ui_1hz();
    lv_scr_load(scr_main);
    g_last_touch_ms = millis();
    audio_play_chime();
    Serial.printf("[OS] SKALA WATCH ULTRA v%s READY (FreeHeap=%lu)\n", SKALA_FW_VERSION, (unsigned long)ESP.getFreeHeap());
}

void loop() {
    lv_timer_handler();
    ota_handle();

    if (g_ota_requested) {
        g_ota_requested = false;
        lv_refr_now(nullptr);
        ota_run_cloud_update();
    }

    if (g_voice_rec_req) {
        g_voice_rec_req = false;
        lv_refr_now(nullptr);
        bool ok = audio_record_clip([](int pct) {
            if (bar_voice_lvl) lv_bar_set_value(bar_voice_lvl, pct, LV_ANIM_OFF);
            lv_refr_now(nullptr);
        });
        if (lbl_voice_st) lv_label_set_text(lbl_voice_st, ok ? "Записано! Жми «Слушать»" : "Ошибка микрофона");
    }

    if (g_voice_play_req) {
        g_voice_play_req = false;
        lv_refr_now(nullptr);
        audio_play_clip();
        if (lbl_voice_st) lv_label_set_text(lbl_voice_st, "Готово! Жми «Отправить»");
    }

    if (g_voice_send_req) {
        g_voice_send_req = false;
        lv_refr_now(nullptr);
        String transcript;
        String cid = (g_cur_chat_idx >= 0 && g_cur_chat_idx < g_chat_count) ? g_chats[g_cur_chat_idx].id : String("office");
        bool ok = skala_send_voice(cid, g_voice_raw, g_voice_len, VOICE_REC_SR, transcript);
        audio_free_clip();
        show_screen(scr_chat);
        if (ok && transcript.length()) {
            append_chat_bubble(transcript.c_str(), true);
            if (g_cur_chat_idx >= 0 && g_cur_chat_idx < g_chat_count) {
                g_chats[g_cur_chat_idx].preview = String("Вы: ") + transcript;
            }
            audio_play_chime();
        } else {
            send_watch_reply("[Голосовое 3с]");
        }
    }

    // Auto Always-On Display (AOD) after 20s idle on main screen
    if (g_screen_on && !g_aod_active && lv_scr_act() == scr_main && (millis() - g_last_touch_ms > 20000)) {
        enter_aod_mode();
    }

    // Poll async Wi-Fi scan completion (zero UI freeze!)
    if (g_wifi_scanning) {
        int n = WiFi.scanComplete();
        if (n >= 0) {
            g_wifi_scanning = false;
            populate_wifi_scan_results(n);
        }
    }

    static uint32_t last_imu_ms = 0;
    static uint32_t last_1hz_ms = 0;
    static bool     last_boot   = true;
    uint32_t now = millis();

    // IMU 20Hz + Side PWR Button (1x = Control Center, Hold = Power Menu)
    if (now - last_imu_ms >= 50) {
        last_imu_ms = now;
        if (imu_poll(g_imu)) wake_from_aod();

        PwrKeyEvent pk = axp2101_poll_pwr_key();
        if (pk == PWR_SHORT) {
            if (!g_screen_on || g_aod_active) wake_from_aod();
            else if (lv_scr_act() == scr_power || lv_scr_act() == scr_wifi || lv_scr_act() == scr_wifi_pass || lv_scr_act() == scr_voice) go_home();
            else toggle_control_center();
        } else if (pk == PWR_LONG) {
            wake_from_aod();
            show_screen(scr_power);
        }

        if (lv_scr_act() == scr_main) {
            char b[48];
            snprintf(b, sizeof(b), "IMU: %.2f  %.2f  %.2f", g_imu.ax, g_imu.ay, g_imu.az);
            lv_label_set_text(lbl_f1_imu, b);
        }
    }

    // Second side button (BOOT / GPIO 9): Home <-> SKALA Messenger
    bool bt = digitalRead(PIN_BOOT_BTN);
    if (!bt && last_boot) {
        if (!g_screen_on) set_screen_power(true);
        else if (lv_scr_act() != scr_main) go_home();
        else go_messenger_list();
    }
    last_boot = bt;

    if (now - last_1hz_ms >= 1000) {
        last_1hz_ms = now;
        update_ui_1hz();
    }

    delay(1);
}
