#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <driver/i2s_std.h>
#include <math.h>

// ═══════════════════════════════════════════════════════════
// Waveshare ESP32-C6-Touch-AMOLED-2.06
// ES8311 DAC (0x18) + ES7210 Dual Mic ADC (0x40) + PA_CTRL=6
// MCLK=19, BCLK=20, DIN=21, LRCK=22, DOUT=23
// ═══════════════════════════════════════════════════════════
static constexpr int     PIN_I2S_MCLK = 19;
static constexpr int     PIN_I2S_BCLK = 20;
static constexpr int     PIN_I2S_DIN  = 21;
static constexpr int     PIN_I2S_LRCK = 22;
static constexpr int     PIN_I2S_DOUT = 23;
static constexpr int     PIN_PA_CTRL  = 6;
static constexpr uint8_t ADDR_ES8311  = 0x18;
static constexpr uint8_t ADDR_ES7210  = 0x40;

static i2s_chan_handle_t g_i2s_tx = nullptr;
static i2s_chan_handle_t g_i2s_rx = nullptr;
static bool              g_audio_ok = false;
static bool              g_mic_ok   = false;
static bool              g_sound_enabled = true;

// 3.0 sec @ 8kHz mono 16-bit = 48 KB + 44B WAV header headroom (zero-copy HTTPS upload!)
static constexpr int     VOICE_SR      = 16000;
static constexpr int     VOICE_REC_SR  = 8000;
static constexpr int     VOICE_SAMPLES = 24000; // 3.0s crisp voice clip @ 8kHz = 48 KB
static uint8_t          *g_voice_raw   = nullptr;
static int16_t          *g_voice_buf   = nullptr;
static int               g_voice_len   = 0;

static inline bool codec_wr(uint8_t addr, uint8_t reg, uint8_t val) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission() == 0;
}

static inline bool es7210_init() {
    Wire.beginTransmission(ADDR_ES7210);
    if (Wire.endTransmission() != 0) {
        Serial.println("[HW] ES7210 not found");
        return false;
    }
    codec_wr(ADDR_ES7210, 0x00, 0xFF); // Software reset
    delay(10);
    codec_wr(ADDR_ES7210, 0x00, 0x32); // Power on
    codec_wr(ADDR_ES7210, 0x01, 0x3F); // Clocks off during config
    codec_wr(ADDR_ES7210, 0x09, 0x30); // Time control 0
    codec_wr(ADDR_ES7210, 0x0A, 0x30); // Time control 1
    codec_wr(ADDR_ES7210, 0x23, 0x2A); // HPF ADC12
    codec_wr(ADDR_ES7210, 0x22, 0x0A);
    codec_wr(ADDR_ES7210, 0x21, 0x2A); // HPF ADC34
    codec_wr(ADDR_ES7210, 0x20, 0x0A);
    codec_wr(ADDR_ES7210, 0x08, 0x00); // Slave mode
    codec_wr(ADDR_ES7210, 0x11, 0x60); // I2S 16-bit
    codec_wr(ADDR_ES7210, 0x12, 0x00); // Standard 2-ch stereo I2S (not TDM)
    codec_wr(ADDR_ES7210, 0x40, 0xC3); // Official esp-bsp: Analog power + VMID
    codec_wr(ADDR_ES7210, 0x41, 0x70); // MIC12 bias 2.87V
    codec_wr(ADDR_ES7210, 0x42, 0x70); // MIC34 bias 2.87V
    codec_wr(ADDR_ES7210, 0x43, 0x1B); // MIC1 gain +30dB
    codec_wr(ADDR_ES7210, 0x44, 0x1B); // MIC2 gain +30dB
    codec_wr(ADDR_ES7210, 0x47, 0x08); // Power on MIC1
    codec_wr(ADDR_ES7210, 0x48, 0x08); // Power on MIC2
    codec_wr(ADDR_ES7210, 0x07, 0x20); // OSR = 32
    codec_wr(ADDR_ES7210, 0x02, 0xC1); // MCLK=256*Fs (4.096MHz @ 16kHz), ADC_DIV=1, doubler=1, DLL=1
    codec_wr(ADDR_ES7210, 0x03, 0x00); // Master clock src = MCLK
    codec_wr(ADDR_ES7210, 0x04, 0x01); // LRCK_DIV = 256 (0x0100)
    codec_wr(ADDR_ES7210, 0x05, 0x00);
    codec_wr(ADDR_ES7210, 0x06, 0x04); // Official esp-bsp: Power down DLL reg06=0x04
    codec_wr(ADDR_ES7210, 0x4B, 0x00); // Power on ADC12 + PGA12
    codec_wr(ADDR_ES7210, 0x4C, 0x0F); // Power off unused ADC34
    codec_wr(ADDR_ES7210, 0x01, 0x00); // Enable all ADC/digital clocks
    codec_wr(ADDR_ES7210, 0x00, 0x71); // Start CSM
    codec_wr(ADDR_ES7210, 0x00, 0x41);
    g_mic_ok = true;
    Serial.println("[HW] ES7210 Dual Mic ADC OK");
    return true;
}

static inline bool audio_init() {
    pinMode(PIN_PA_CTRL, OUTPUT);
    digitalWrite(PIN_PA_CTRL, LOW);

    Wire.beginTransmission(ADDR_ES8311);
    if (Wire.endTransmission() != 0) {
        Serial.println("[HW] ES8311 not found");
        return false;
    }

    // Full-duplex I2S_NUM_0 (TX -> ES8311 speaker, RX <- ES7210 mics)
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    if (i2s_new_channel(&chan_cfg, &g_i2s_tx, &g_i2s_rx) != ESP_OK) return false;

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(VOICE_SR),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = (gpio_num_t)PIN_I2S_MCLK,
            .bclk = (gpio_num_t)PIN_I2S_BCLK,
            .ws   = (gpio_num_t)PIN_I2S_LRCK,
            .dout = (gpio_num_t)PIN_I2S_DOUT,
            .din  = (gpio_num_t)PIN_I2S_DIN,
            .invert_flags = {false, false, false},
        },
    };
    if (i2s_channel_init_std_mode(g_i2s_tx, &std_cfg) != ESP_OK) return false;
    if (i2s_channel_init_std_mode(g_i2s_rx, &std_cfg) != ESP_OK) return false;
    if (i2s_channel_enable(g_i2s_tx) != ESP_OK) return false;
    if (i2s_channel_enable(g_i2s_rx) != ESP_OK) return false;

    // ES8311 DAC init (16kHz slave)
    codec_wr(ADDR_ES8311, 0x00, 0x1F);
    delay(10);
    codec_wr(ADDR_ES8311, 0x00, 0x80);
    codec_wr(ADDR_ES8311, 0x01, 0x3F);
    codec_wr(ADDR_ES8311, 0x02, 0x00);
    codec_wr(ADDR_ES8311, 0x03, 0x10);
    codec_wr(ADDR_ES8311, 0x04, 0x10);
    codec_wr(ADDR_ES8311, 0x05, 0x00);
    codec_wr(ADDR_ES8311, 0x06, 0x03);
    codec_wr(ADDR_ES8311, 0x07, 0x00);
    codec_wr(ADDR_ES8311, 0x08, 0xFF);
    codec_wr(ADDR_ES8311, 0x09, 0x0C);
    codec_wr(ADDR_ES8311, 0x0A, 0x0C);
    codec_wr(ADDR_ES8311, 0x0D, 0x01);
    codec_wr(ADDR_ES8311, 0x0E, 0x02);
    codec_wr(ADDR_ES8311, 0x12, 0x00);
    codec_wr(ADDR_ES8311, 0x13, 0x10);
    codec_wr(ADDR_ES8311, 0x31, 0x00);
    codec_wr(ADDR_ES8311, 0x32, 0xBF);
    codec_wr(ADDR_ES8311, 0x37, 0x08);

    g_audio_ok = true;
    Serial.println("[HW] ES8311 Audio Codec + Speaker OK");
    es7210_init();
    return true;
}

static inline void audio_play_tone(float freq_hz, int duration_ms, float vol = 0.35f) {
    if (!g_audio_ok || !g_sound_enabled || !g_i2s_tx) return;
    digitalWrite(PIN_PA_CTRL, HIGH);
    delay(8);

    const int total = (VOICE_SR * duration_ms) / 1000;
    int16_t buf[256];
    int done = 0;

    while (done < total) {
        int chunk = min(128, total - done);
        for (int i = 0; i < chunk; i++) {
            int n = done + i;
            float t = (float)n / (float)VOICE_SR;
            float env = (n < 120) ? ((float)n / 120.0f) : expf(-4.5f * ((float)n / (float)total));
            int16_t s = (int16_t)(sinf(6.2831853f * freq_hz * t) * 28000.0f * vol * env);
            buf[i * 2]     = s;
            buf[i * 2 + 1] = s;
        }
        size_t written = 0;
        i2s_channel_write(g_i2s_tx, buf, chunk * 4, &written, pdMS_TO_TICKS(50));
        done += chunk;
    }

    memset(buf, 0, sizeof(buf));
    size_t w = 0;
    i2s_channel_write(g_i2s_tx, buf, sizeof(buf), &w, pdMS_TO_TICKS(30));
    digitalWrite(PIN_PA_CTRL, LOW);
}

static inline void audio_play_chime() {
    if (!g_audio_ok || !g_sound_enabled) return;
    audio_play_tone(987.77f, 85, 0.32f);
    audio_play_tone(1318.51f, 150, 0.35f);
}

// Record 3.0s voice clip from ES7210 mic (16kHz decimated to 8kHz mono = 48 KB)
static inline bool audio_record_clip(void (*progress_cb)(int pct)) {
    if (!g_mic_ok || !g_i2s_rx) return false;
    if (!g_voice_raw) {
        g_voice_raw = (uint8_t *)malloc(44 + VOICE_SAMPLES * sizeof(int16_t));
        g_voice_buf = g_voice_raw ? (int16_t *)(g_voice_raw + 44) : nullptr;
    }
    if (!g_voice_buf) return false;

    g_voice_len = 0;
    int16_t stereo[256]; // 128 stereo frames @ 16kHz -> 64 mono frames @ 8kHz
    while (g_voice_len < VOICE_SAMPLES) {
        size_t got = 0;
        if (i2s_channel_read(g_i2s_rx, stereo, sizeof(stereo), &got, pdMS_TO_TICKS(50)) == ESP_OK && got > 0) {
            int frames = got / 4;
            for (int i = 0; i + 1 < frames && g_voice_len < VOICE_SAMPLES; i += 2) {
                // Average 2 consecutive MIC1 samples (anti-alias 16kHz -> 8kHz) with 2x gain
                int32_t s = ((int32_t)stereo[i * 2] + (int32_t)stereo[(i + 1) * 2]);
                if (s > 32767) s = 32767;
                if (s < -32768) s = -32768;
                g_voice_buf[g_voice_len++] = (int16_t)s;
            }
            if (progress_cb && (g_voice_len % 1536 < 64)) {
                progress_cb(g_voice_len * 100 / VOICE_SAMPLES);
            }
        }
    }
    if (progress_cb) progress_cb(100);
    return g_voice_len > 0;
}

// Play back recorded 8kHz voice clip through ES8311 speaker (upsampled 2x to 16kHz)
static inline void audio_play_clip() {
    if (!g_audio_ok || !g_i2s_tx || !g_voice_buf || g_voice_len <= 0) return;
    digitalWrite(PIN_PA_CTRL, HIGH);
    delay(10);

    int16_t stereo[256]; // 128 stereo frames @ 16kHz = 64 source samples @ 8kHz
    int pos = 0;
    while (pos < g_voice_len) {
        int chunk = min(64, g_voice_len - pos);
        for (int i = 0; i < chunk; i++) {
            int16_t s = g_voice_buf[pos + i];
            int idx = i * 4;
            stereo[idx]     = s;
            stereo[idx + 1] = s;
            stereo[idx + 2] = s;
            stereo[idx + 3] = s;
        }
        size_t w = 0;
        i2s_channel_write(g_i2s_tx, stereo, chunk * 8, &w, pdMS_TO_TICKS(50));
        pos += chunk;
    }

    memset(stereo, 0, sizeof(stereo));
    size_t w = 0;
    i2s_channel_write(g_i2s_tx, stereo, sizeof(stereo), &w, pdMS_TO_TICKS(30));
    digitalWrite(PIN_PA_CTRL, LOW);
}

static inline void audio_free_clip() {
    if (g_voice_raw) {
        free(g_voice_raw);
        g_voice_raw = nullptr;
        g_voice_buf = nullptr;
        g_voice_len = 0;
    }
}
