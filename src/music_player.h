#pragma once
#include <Arduino.h>
#include <LittleFS.h>
#include <driver/i2s_std.h>
#include "es8311_audio.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "minimp3.h"

// ═══════════════════════════════════════════════════════════
// SKALA Watch Ultra — Background MP3 Player (minimp3 + LittleFS)
// Plays any uploaded .mp3 from 16MB Flash through ES8311 speaker!
// ═══════════════════════════════════════════════════════════
static constexpr int MAX_TRACKS = 16;
static String        g_tracks[MAX_TRACKS];
static int           g_track_count   = 0;
static int           g_track_idx     = 0;
static volatile bool g_music_playing = false;
static volatile bool g_music_stop    = false;
static volatile int  g_music_pct     = 0;
static uint8_t       g_music_vol     = 80; // 0..100%
static bool          g_fs_ok         = false;
static TaskHandle_t  g_music_task    = nullptr;
static uint32_t      g_cur_i2s_sr    = VOICE_SR;

static inline void music_set_volume(uint8_t pct) {
    if (pct > 100) pct = 100;
    g_music_vol = pct;
    if (g_audio_ok) {
        // ES8311 reg 0x32: 0x00 = mute, 0xBF = 0dB, 0xDF = loud clean
        uint8_t reg = (pct == 0) ? 0x00 : (uint8_t)(0x60 + (pct * 135) / 100);
        codec_wr(ADDR_ES8311, 0x32, reg);
    }
}

static inline void music_set_i2s_rate(uint32_t sr) {
    if (!g_i2s_tx || sr == g_cur_i2s_sr || sr < 8000 || sr > 48000) return;
    i2s_channel_disable(g_i2s_tx);
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(sr);
    if (i2s_channel_reconfig_std_clock(g_i2s_tx, &clk) == ESP_OK) {
        g_cur_i2s_sr = sr;
    }
    i2s_channel_enable(g_i2s_tx);
}

static inline void music_scan_tracks() {
    g_track_count = 0;
    if (!g_fs_ok) return;
    File root = LittleFS.open("/");
    if (!root || !root.isDirectory()) return;
    File f = root.openNextFile();
    while (f && g_track_count < MAX_TRACKS) {
        String name = String(f.name());
        if (!f.isDirectory() && (name.endsWith(".mp3") || name.endsWith(".MP3"))) {
            if (!name.startsWith("/")) name = "/" + name;
            g_tracks[g_track_count++] = name;
        }
        f = root.openNextFile();
    }
    if (g_track_idx >= g_track_count) g_track_idx = 0;
    Serial.printf("[MUSIC] Found %d MP3 track(s) in LittleFS\n", g_track_count);
}

static inline String music_current_title() {
    if (g_track_count == 0) return "SKALA Synth Demo";
    String t = g_tracks[g_track_idx % g_track_count];
    if (t.startsWith("/")) t = t.substring(1);
    if (t.endsWith(".mp3") || t.endsWith(".MP3")) t = t.substring(0, t.length() - 4);
    return t;
}

static void music_play_demo_synth() {
    // Cool built-in synth melody when no MP3 uploaded yet
    static const float notes[] = {
        329.63f, 392.00f, 440.00f, 392.00f, 329.63f, 293.66f, 261.63f, 293.66f,
        329.63f, 392.00f, 493.88f, 440.00f, 392.00f, 329.63f, 293.66f, 329.63f
    };
    const int n_notes = sizeof(notes) / sizeof(notes[0]);
    music_set_i2s_rate(VOICE_SR);
    music_set_volume(g_music_vol);
    digitalWrite(PIN_PA_CTRL, HIGH);
    delay(8);

    int16_t buf[256];
    for (int ni = 0; ni < n_notes && g_music_playing && !g_music_stop; ni++) {
        g_music_pct = (ni + 1) * 100 / n_notes;
        float f = notes[ni];
        int total = VOICE_SR * 260 / 1000;
        int done = 0;
        while (done < total && g_music_playing && !g_music_stop) {
            int chunk = min(128, total - done);
            for (int i = 0; i < chunk; i++) {
                int n = done + i;
                float t = (float)n / (float)VOICE_SR;
                float env = (n < 100) ? ((float)n / 100.0f) : expf(-3.5f * (float)n / (float)total);
                float wave = 0.7f * sinf(6.2831853f * f * t) + 0.3f * sinf(6.2831853f * f * 2.0f * t);
                int16_t s = (int16_t)(wave * 24000.0f * env);
                buf[i * 2]     = s;
                buf[i * 2 + 1] = s;
            }
            size_t w = 0;
            i2s_channel_write(g_i2s_tx, buf, chunk * 4, &w, pdMS_TO_TICKS(50));
            done += chunk;
        }
    }
    memset(buf, 0, sizeof(buf));
    size_t w = 0;
    i2s_channel_write(g_i2s_tx, buf, sizeof(buf), &w, pdMS_TO_TICKS(30));
    digitalWrite(PIN_PA_CTRL, LOW);
}

static void music_play_mp3_file(const String &path) {
    File f = LittleFS.open(path, "r");
    if (!f) return;
    size_t fsize = f.size();

    mp3dec_t *mp3d = (mp3dec_t *)malloc(sizeof(mp3dec_t));
    uint8_t  *inbuf = (uint8_t *)malloc(4096);
    int16_t  *pcm   = (int16_t *)malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t));
    int16_t  *stbuf = (int16_t *)malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * 2 * sizeof(int16_t));
    if (!mp3d || !inbuf || !pcm || !stbuf) {
        if (mp3d) free(mp3d); if (inbuf) free(inbuf); if (pcm) free(pcm); if (stbuf) free(stbuf);
        f.close();
        return;
    }

    mp3dec_init(mp3d);
    music_set_volume(g_music_vol);
    digitalWrite(PIN_PA_CTRL, HIGH);
    delay(10);

    size_t filled = 0;
    size_t read_total = 0;
    mp3dec_frame_info_t info;

    while (g_music_playing && !g_music_stop) {
        if (filled < 2048 && f.available()) {
            int n = f.read(inbuf + filled, 4096 - filled);
            if (n > 0) { filled += n; read_total += n; }
        }
        if (filled == 0) break;

        int samples = mp3dec_decode_frame(mp3d, inbuf, (int)filled, pcm, &info);
        if (info.frame_bytes > 0) {
            filled -= info.frame_bytes;
            if (filled > 0) memmove(inbuf, inbuf + info.frame_bytes, filled);
        } else {
            break;
        }

        if (samples > 0) {
            if (info.hz > 0) music_set_i2s_rate((uint32_t)info.hz);
            size_t w = 0;
            if (info.channels == 1) {
                for (int i = 0; i < samples; i++) {
                    stbuf[i * 2]     = pcm[i];
                    stbuf[i * 2 + 1] = pcm[i];
                }
                i2s_channel_write(g_i2s_tx, stbuf, samples * 4, &w, pdMS_TO_TICKS(100));
            } else {
                i2s_channel_write(g_i2s_tx, pcm, samples * 4, &w, pdMS_TO_TICKS(100));
            }
            if (fsize > 0) g_music_pct = (int)((read_total * 100) / fsize);
        }
        taskYIELD();
    }

    memset(stbuf, 0, 512);
    size_t w = 0;
    i2s_channel_write(g_i2s_tx, stbuf, 512, &w, pdMS_TO_TICKS(30));
    digitalWrite(PIN_PA_CTRL, LOW);
    music_set_i2s_rate(VOICE_SR);

    free(mp3d); free(inbuf); free(pcm); free(stbuf);
    f.close();
}

static void music_task_fn(void *arg) {
    (void)arg;
    for (;;) {
        if (g_music_playing) {
            g_music_stop = false;
            g_music_pct = 0;
            if (g_track_count > 0) {
                music_play_mp3_file(g_tracks[g_track_idx % g_track_count]);
                if (g_music_playing && !g_music_stop && g_track_count > 1) {
                    g_track_idx = (g_track_idx + 1) % g_track_count;
                    continue;
                }
            } else {
                music_play_demo_synth();
            }
            g_music_playing = false;
        }
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}

static inline void music_init() {
    g_fs_ok = LittleFS.begin(true);
    if (g_fs_ok) {
        Serial.printf("[MUSIC] LittleFS OK (total=%lu KB, free=%lu KB)\n",
                      (unsigned long)(LittleFS.totalBytes() / 1024),
                      (unsigned long)((LittleFS.totalBytes() - LittleFS.usedBytes()) / 1024));
        music_scan_tracks();
    } else {
        Serial.println("[MUSIC] LittleFS FAILED");
    }
    xTaskCreate(music_task_fn, "skala_music", 8192, nullptr, 2, &g_music_task);
}

static inline void music_toggle_play() {
    if (g_music_playing) {
        g_music_stop = true;
        g_music_playing = false;
    } else {
        g_music_stop = false;
        g_music_playing = true;
    }
}

static inline void music_next() {
    bool was = g_music_playing;
    g_music_stop = true;
    g_music_playing = false;
    delay(60);
    if (g_track_count > 0) g_track_idx = (g_track_idx + 1) % g_track_count;
    if (was) { g_music_stop = false; g_music_playing = true; }
}

static inline void music_prev() {
    bool was = g_music_playing;
    g_music_stop = true;
    g_music_playing = false;
    delay(60);
    if (g_track_count > 0) g_track_idx = (g_track_idx + g_track_count - 1) % g_track_count;
    if (was) { g_music_stop = false; g_music_playing = true; }
}
