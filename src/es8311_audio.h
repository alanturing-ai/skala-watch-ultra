#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <driver/i2s_std.h>
#include <math.h>

// ═══════════════════════════════════════════════════════════
// Waveshare ESP32-C6-Touch-AMOLED-2.06 — ES8311 Audio + PA
// MCLK=19, BCLK=20, DIN=21, LRCK=22, DOUT=23, PA_CTRL=6
// ═══════════════════════════════════════════════════════════
static constexpr int     PIN_I2S_MCLK = 19;
static constexpr int     PIN_I2S_BCLK = 20;
static constexpr int     PIN_I2S_DIN  = 21;
static constexpr int     PIN_I2S_LRCK = 22;
static constexpr int     PIN_I2S_DOUT = 23;
static constexpr int     PIN_PA_CTRL  = 6;
static constexpr uint8_t ADDR_ES8311  = 0x18;

static i2s_chan_handle_t g_i2s_tx = nullptr;
static bool              g_audio_ok = false;
static bool              g_sound_enabled = true;

static inline bool es8311_wr(uint8_t reg, uint8_t val) {
    Wire.beginTransmission(ADDR_ES8311);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission() == 0;
}

static inline bool audio_init() {
    pinMode(PIN_PA_CTRL, OUTPUT);
    digitalWrite(PIN_PA_CTRL, LOW); // Amp OFF while idle (saves battery!)

    // Check ES8311 presence on I2C
    Wire.beginTransmission(ADDR_ES8311);
    if (Wire.endTransmission() != 0) {
        Serial.println("[HW] ES8311 not found");
        return false;
    }

    // Configure ESP-IDF 5.x I2S standard TX @ 16kHz 16-bit stereo
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    if (i2s_new_channel(&chan_cfg, &g_i2s_tx, nullptr) != ESP_OK) return false;

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = (gpio_num_t)PIN_I2S_MCLK,
            .bclk = (gpio_num_t)PIN_I2S_BCLK,
            .ws   = (gpio_num_t)PIN_I2S_LRCK,
            .dout = (gpio_num_t)PIN_I2S_DOUT,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = {false, false, false},
        },
    };
    if (i2s_channel_init_std_mode(g_i2s_tx, &std_cfg) != ESP_OK) return false;
    if (i2s_channel_enable(g_i2s_tx) != ESP_OK) return false;

    // Minimal clean ES8311 DAC init (16kHz slave, MCLK = 256*Fs = 4.096MHz)
    es8311_wr(0x00, 0x1F); // Reset
    delay(10);
    es8311_wr(0x00, 0x80); // Power ON, slave mode
    es8311_wr(0x01, 0x3F); // Enable MCLK, BCLK, DAC clocks
    es8311_wr(0x02, 0x00); // MCLK div = 1
    es8311_wr(0x03, 0x10); // FS mode
    es8311_wr(0x04, 0x10); // DAC OSR
    es8311_wr(0x05, 0x00);
    es8311_wr(0x06, 0x03);
    es8311_wr(0x07, 0x00);
    es8311_wr(0x08, 0xFF);
    es8311_wr(0x09, 0x0C); // I2S 16-bit Philips
    es8311_wr(0x0A, 0x0C);
    es8311_wr(0x0D, 0x01); // Power up analog
    es8311_wr(0x0E, 0x02);
    es8311_wr(0x12, 0x00); // Enable DAC
    es8311_wr(0x13, 0x10); // Enable HP/SPK driver
    es8311_wr(0x31, 0x00); // Unmute DAC
    es8311_wr(0x32, 0xBF); // DAC volume (~75%, crisp & clear)
    es8311_wr(0x37, 0x08);

    g_audio_ok = true;
    Serial.println("[HW] ES8311 Audio Codec + Speaker OK");
    return true;
}

// Play smooth sine-envelope tone (zero clicks/pops)
static inline void audio_play_tone(float freq_hz, int duration_ms, float vol = 0.35f) {
    if (!g_audio_ok || !g_sound_enabled || !g_i2s_tx) return;
    digitalWrite(PIN_PA_CTRL, HIGH);
    delay(8);

    const int sr = 16000;
    const int total = (sr * duration_ms) / 1000;
    int16_t buf[256]; // 128 stereo frames
    int done = 0;

    while (done < total) {
        int chunk = min(128, total - done);
        for (int i = 0; i < chunk; i++) {
            int n = done + i;
            float t = (float)n / (float)sr;
            float env = 1.0f;
            if (n < 120) env = (float)n / 120.0f; // smooth attack
            else env = expf(-4.5f * ((float)n / (float)total)); // Apple Watch bell decay
            int16_t s = (int16_t)(sinf(6.2831853f * freq_hz * t) * 28000.0f * vol * env);
            buf[i * 2]     = s;
            buf[i * 2 + 1] = s;
        }
        size_t written = 0;
        i2s_channel_write(g_i2s_tx, buf, chunk * 4, &written, pdMS_TO_TICKS(50));
        done += chunk;
    }

    // Flush short silence before disabling PA to prevent pop
    memset(buf, 0, sizeof(buf));
    size_t w = 0;
    i2s_channel_write(g_i2s_tx, buf, sizeof(buf), &w, pdMS_TO_TICKS(30));
    digitalWrite(PIN_PA_CTRL, LOW);
}

// Signature SKALA Watch two-tone Apple Watch chime
static inline void audio_play_chime() {
    if (!g_audio_ok || !g_sound_enabled) return;
    audio_play_tone(987.77f, 85, 0.32f);  // B5
    audio_play_tone(1318.51f, 150, 0.35f); // E6
}

// Subtle UI tap tick
static inline void audio_play_tick() {
    if (!g_audio_ok || !g_sound_enabled) return;
    audio_play_tone(1500.0f, 18, 0.18f);
}
