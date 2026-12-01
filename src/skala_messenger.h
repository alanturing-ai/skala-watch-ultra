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
