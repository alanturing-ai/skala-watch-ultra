#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>

// ═══════════════════════════════════════════════════════════
// SKALA Watch Ultra — Native SKALA Messenger Thin Client
// Talks to SKALA Watch Bridge (HTTPS + Bearer Token)
// ═══════════════════════════════════════════════════════════
struct SkalaChatItem {
    String id;
    String name;
    String preview;
    int    unread;
};

struct SkalaMsgItem {
    String text;
    bool   outgoing;
};

static constexpr int MAX_WATCH_CHATS = 6;
static constexpr int MAX_WATCH_MSGS  = 10;

static SkalaChatItem g_chats[MAX_WATCH_CHATS];
static int           g_chat_count = 3;
static SkalaMsgItem  g_msgs[MAX_WATCH_MSGS];
static int           g_msg_count  = 0;

static String g_skala_api   = "https://ai.skala.chat";
static String g_skala_token = "";
static bool   g_skala_online = false;

static void skala_load_messenger_cfg() {
    Preferences p;
    p.begin("skala_msg", true);
    g_skala_api   = p.getString("api", g_skala_api);
    g_skala_token = p.getString("tok", "");
    p.end();

    // Default placeholder chats until Bridge is connected
    g_chat_count = 3;
    g_chats[0] = {"office", "Офис SKALA",       "Привет! Часы SKALA Ultra онлайн?", 1};
    g_chats[1] = {"dev",    "Команда Dev",       "Сборка Watch OS v0.6 по OTA!",    0};
    g_chats[2] = {"fleet",  "Серверная 23/23",   "Все 23/23 станций SKALA в сети",  0};
}

static void skala_save_messenger_cfg(const String &api, const String &tok) {
    Preferences p;
    p.begin("skala_msg", false);
    if (api.length()) { g_skala_api   = api; p.putString("api", api); }
    if (tok.length()) { g_skala_token = tok; p.putString("tok", tok); }
    p.end();
}

// Lightweight JSON string extractor (zero extra library overhead!)
static String json_extract_str(const String &src, const char *key, int from = 0) {
    String pat = String("\"") + key + "\":\"";
    int idx = src.indexOf(pat, from);
    if (idx < 0) return "";
    idx += pat.length();
    int end = src.indexOf('"', idx);
    if (end < 0) return "";
    return src.substring(idx, end);
}

static bool skala_https_get(const String &path, String &out_body) {
    if (WiFi.status() != WL_CONNECTED) return false;
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setTimeout(5000);
    String url = g_skala_api + path;
    if (!http.begin(client, url)) return false;
    if (g_skala_token.length()) {
        http.addHeader("Authorization", "Bearer " + g_skala_token);
    }
    int code = http.GET();
    if (code == 200) {
        out_body = http.getString();
        http.end();
        return true;
    }
    http.end();
    return false;
}

static bool skala_https_post(const String &path, const String &json_body) {
    if (WiFi.status() != WL_CONNECTED) return false;
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setTimeout(5000);
    String url = g_skala_api + path;
    if (!http.begin(client, url)) return false;
    http.addHeader("Content-Type", "application/json");
    if (g_skala_token.length()) {
        http.addHeader("Authorization", "Bearer " + g_skala_token);
    }
    int code = http.POST(json_body);
    http.end();
    return (code >= 200 && code < 300);
}

// Ping SKALA server (/health) + try fetching live /watch/chats
static bool skala_sync_chats() {
    if (WiFi.status() != WL_CONNECTED) {
        g_skala_online = false;
        return false;
    }
    String body;
    if (skala_https_get("/watch/chats?limit=6", body)) {
        g_skala_online = true;
        int pos = 0, cnt = 0;
        while (cnt < MAX_WATCH_CHATS) {
            int obj = body.indexOf('{', pos);
            if (obj < 0) break;
            int end = body.indexOf('}', obj);
            if (end < 0) break;
            String chunk = body.substring(obj, end + 1);
            String id   = json_extract_str(chunk, "id");
            String name = json_extract_str(chunk, "name");
            String prev = json_extract_str(chunk, "preview");
            if (name.length()) {
                g_chats[cnt++] = {id.length() ? id : String(cnt), name, prev, 0};
            }
            pos = end + 1;
        }
        if (cnt > 0) g_chat_count = cnt;
        return true;
    }
    // Fallback: check if ai.skala.chat /health is reachable
    if (skala_https_get("/health", body)) {
        g_skala_online = true;
        return true;
    }
    g_skala_online = false;
    return false;
}

static bool skala_send_message(const String &chat_id, const String &text) {
    if (WiFi.status() != WL_CONNECTED) return false;
    String safe = text;
    safe.replace("\"", "\\\"");
    String payload = "{\"chat_id\":\"" + chat_id + "\",\"text\":\"" + safe + "\"}";
    return skala_https_post("/watch/send", payload);
}

static bool skala_fetch_chat(const String &chat_id) {
    String body;
    if (!skala_https_get("/watch/chat/" + chat_id + "?limit=8", body)) return false;
    g_skala_online = true;
    int pos = 0, cnt = 0;
    while (cnt < MAX_WATCH_MSGS) {
        int obj = body.indexOf('{', pos);
        if (obj < 0) break;
        int end = body.indexOf('}', obj);
        if (end < 0) break;
        String chunk = body.substring(obj, end + 1);
        String txt = json_extract_str(chunk, "text");
        if (txt.length()) {
            bool out = (chunk.indexOf("\"out\":true") >= 0 || chunk.indexOf("\"out\": true") >= 0);
            g_msgs[cnt++] = {txt, out};
        }
        pos = end + 1;
    }
    g_msg_count = cnt;
    return cnt > 0;
}

// Stream 16-bit mono PCM as a valid 44-byte WAV over HTTPS to /watch/voice (zero-copy via raw_wav_buf!)
static bool skala_send_voice(const String &chat_id, uint8_t *raw_wav_buf, int samples, int sample_rate, String &out_text) {
    out_text = "";
    if (WiFi.status() != WL_CONNECTED || !raw_wav_buf || samples <= 0) return false;

    uint32_t data_bytes = (uint32_t)samples * 2;
    uint32_t total_len  = 44 + data_bytes;
    uint8_t *wav = raw_wav_buf;

    uint32_t riff_sz   = 36 + data_bytes;
    uint32_t fmt_sz    = 16;
    uint16_t audio_fmt = 1; // PCM
    uint16_t channels  = 1;
    uint32_t sr        = (uint32_t)sample_rate;
    uint32_t byte_rate = sr * 2;
    uint16_t block_aln = 2;
    uint16_t bps       = 16;

    memcpy(wav + 0,  "RIFF", 4); memcpy(wav + 4,  &riff_sz,   4);
    memcpy(wav + 8,  "WAVE", 4); memcpy(wav + 12, "fmt ",     4);
    memcpy(wav + 16, &fmt_sz, 4); memcpy(wav + 20, &audio_fmt, 2);
    memcpy(wav + 22, &channels, 2); memcpy(wav + 24, &sr, 4);
    memcpy(wav + 28, &byte_rate, 4); memcpy(wav + 32, &block_aln, 2);
    memcpy(wav + 34, &bps, 2); memcpy(wav + 36, "data", 4);
    memcpy(wav + 40, &data_bytes, 4);

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setTimeout(15000);
    String url = g_skala_api + "/watch/voice?chat_id=" + chat_id + "&sr=" + String(sample_rate);
    bool ok = false;
    if (http.begin(client, url)) {
        http.addHeader("Content-Type", "audio/wav");
        if (g_skala_token.length()) {
            http.addHeader("Authorization", "Bearer " + g_skala_token);
        }
        int code = http.POST(wav, total_len);
        if (code >= 200 && code < 300) {
            String resp = http.getString();
            out_text = json_extract_str(resp, "text");
            ok = true;
            g_skala_online = true;
        }
        http.end();
    }
    return ok;
}
