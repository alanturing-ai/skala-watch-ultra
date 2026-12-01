#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <math.h>

// ═══════════════════════════════════════════════════════════
// Waveshare ESP32-C6-Touch-AMOLED-2.06 Official Pinout
// ═══════════════════════════════════════════════════════════
static constexpr int LCD_W          = 410;
static constexpr int LCD_H          = 502;
static constexpr int LCD_COL_OFFSET = 22;

static constexpr int PIN_LCD_SCLK   = 0;
static constexpr int PIN_LCD_D0     = 1;
static constexpr int PIN_LCD_D1     = 2;
static constexpr int PIN_LCD_D2     = 3;
static constexpr int PIN_LCD_D3     = 4;
static constexpr int PIN_LCD_CS     = 5;
static constexpr int PIN_LCD_RST    = 11;

static constexpr int PIN_I2C_SCL    = 7;
static constexpr int PIN_I2C_SDA    = 8;
static constexpr int PIN_BOOT_BTN   = 9;
static constexpr int PIN_TP_RST     = 10;
static constexpr int PIN_TP_INT     = 15;

// I2C Device Addresses
static constexpr uint8_t ADDR_AXP2101  = 0x34;
static constexpr uint8_t ADDR_FT3168   = 0x38;
static constexpr uint8_t ADDR_PCF85063 = 0x51;
static constexpr uint8_t ADDR_QMI8658  = 0x6B;

static uint8_t g_oled_bright = 220;
static bool    g_screen_on   = true;

// ── Low-level I2C Helpers ──
static inline bool i2c_write_reg(uint8_t addr, uint8_t reg, uint8_t val) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission() == 0;
}

static inline bool i2c_read_regs(uint8_t addr, uint8_t reg, uint8_t *buf, size_t len) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(addr, (uint8_t)len) != len) return false;
    for (size_t i = 0; i < len; i++) buf[i] = Wire.read();
    return true;
}

// ── FT3168 Capacitive Touch (IRQ-driven, ultra-fast!) ──
static volatile bool g_tp_irq = false;
static void IRAM_ATTR ft3168_isr() { g_tp_irq = true; }

static inline bool ft3168_init() {
    pinMode(PIN_TP_RST, OUTPUT);
    digitalWrite(PIN_TP_RST, LOW);
    delay(15);
    digitalWrite(PIN_TP_RST, HIGH);
    delay(60);

    pinMode(PIN_TP_INT, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PIN_TP_INT), ft3168_isr, FALLING);

    uint8_t chip_id = 0;
    bool ok = i2c_read_regs(ADDR_FT3168, 0xA3, &chip_id, 1);
    if (ok) {
        // Set active monitor mode
        i2c_write_reg(ADDR_FT3168, 0x86, 0x00);
        Serial.printf("[HW] FT3168 Touch OK (id=0x%02X)\n", chip_id);
    }
    return ok;
}

static inline bool ft3168_read(uint16_t &x, uint16_t &y) {
    uint8_t buf[5];
    if (!i2c_read_regs(ADDR_FT3168, 0x02, buf, 5)) return false;
    uint8_t pts = buf[0] & 0x0F;
    if (pts == 0 || pts > 2) return false;
    x = ((uint16_t)(buf[1] & 0x0F) << 8) | buf[2];
    y = ((uint16_t)(buf[3] & 0x0F) << 8) | buf[4];
    if (x >= LCD_W) x = LCD_W - 1;
    if (y >= LCD_H) y = LCD_H - 1;
    return true;
}

// ── AXP2101 PMIC (Battery % + Charging + Side PWR Button Short/Long!) ──
enum PwrKeyEvent { PWR_NONE = 0, PWR_SHORT = 1, PWR_LONG = 2 };

static inline bool axp2101_init() {
    uint8_t id = 0;
    if (!i2c_read_regs(ADDR_AXP2101, 0x03, &id, 1)) return false;
    // Enable ADC channels (battery voltage & gauge)
    i2c_write_reg(ADDR_AXP2101, 0x30, 0x0F);
    // Enable PKEY short (bit 3) and long (bit 2) IRQs in IRQ_EN1 (0x41)
    uint8_t en1 = 0;
    i2c_read_regs(ADDR_AXP2101, 0x41, &en1, 1);
    i2c_write_reg(ADDR_AXP2101, 0x41, en1 | 0x0C);
    // Clear pending PWR key IRQs
    i2c_write_reg(ADDR_AXP2101, 0x49, 0xFF);
    Serial.printf("[HW] AXP2101 PMIC OK (id=0x%02X)\n", id);
    return true;
}

static inline int axp2101_battery_pct() {
    uint8_t pct = 0;
    if (i2c_read_regs(ADDR_AXP2101, 0xA4, &pct, 1) && pct <= 100) {
        return (int)pct;
    }
    return 100;
}

static inline bool axp2101_is_charging() {
    uint8_t st = 0;
    if (i2c_read_regs(ADDR_AXP2101, 0x00, &st, 1)) {
        return (st & 0x20) != 0; // VBUS good
    }
    return false;
}

static inline PwrKeyEvent axp2101_poll_pwr_key() {
    uint8_t irq1 = 0;
    if (!i2c_read_regs(ADDR_AXP2101, 0x49, &irq1, 1)) return PWR_NONE;
    if (irq1 & 0x04) {
        i2c_write_reg(ADDR_AXP2101, 0x49, 0x0C);
        return PWR_LONG;
    }
    if (irq1 & 0x08) {
        i2c_write_reg(ADDR_AXP2101, 0x49, 0x08);
        return PWR_SHORT;
    }
    return PWR_NONE;
}

// ── PCF85063 RTC ──
struct WatchTime {
    uint16_t year;
    uint8_t  month, day, weekday, hour, minute, second;
};

static inline uint8_t bcd2bin(uint8_t v) { return (v & 0x0F) + ((v >> 4) * 10); }
static inline uint8_t bin2bcd(uint8_t v) { return ((v / 10) << 4) | (v % 10); }

static inline bool rtc_read(WatchTime &t) {
    uint8_t r[7];
    if (!i2c_read_regs(ADDR_PCF85063, 0x04, r, 7)) return false;
    t.second  = bcd2bin(r[0] & 0x7F);
    t.minute  = bcd2bin(r[1] & 0x7F);
    t.hour    = bcd2bin(r[2] & 0x3F);
    t.day     = bcd2bin(r[3] & 0x3F);
    t.weekday = r[4] & 0x07;
    t.month   = bcd2bin(r[5] & 0x1F);
    t.year    = 2000 + bcd2bin(r[6]);
    return true;
}

static inline void rtc_write(const WatchTime &t) {
    Wire.beginTransmission(ADDR_PCF85063);
    Wire.write(0x04);
    Wire.write(bin2bcd(t.second));
    Wire.write(bin2bcd(t.minute));
    Wire.write(bin2bcd(t.hour));
    Wire.write(bin2bcd(t.day));
    Wire.write(t.weekday & 0x07);
    Wire.write(bin2bcd(t.month));
    Wire.write(bin2bcd((uint8_t)(t.year - 2000)));
    Wire.endTransmission();
}

static inline void rtc_init_default() {
    WatchTime t;
    if (!rtc_read(t) || t.year < 2025 || t.year > 2035) {
        WatchTime def = {2026, 12, 1, 2, 21, 30, 0};
        rtc_write(def);
    }
}

// ── QMI8658 6-Axis IMU (Steps + Wrist Wake) ──
struct ImuState {
    bool     ok = false;
    float    ax = 0, ay = 0, az = 1.0f;
    uint32_t steps = 1240;
    bool     wristWakeEnabled = true;
    uint32_t lastStepMs = 0;
    float    lastAz = 1.0f;
};

static inline bool imu_init(ImuState &s) {
    uint8_t who = 0;
    if (!i2c_read_regs(ADDR_QMI8658, 0x00, &who, 1) || who != 0x05) {
        s.ok = false;
        return false;
    }
    i2c_write_reg(ADDR_QMI8658, 0x02, 0x60);
    i2c_write_reg(ADDR_QMI8658, 0x03, 0x25);
    i2c_write_reg(ADDR_QMI8658, 0x04, 0x55);
    i2c_write_reg(ADDR_QMI8658, 0x08, 0x03);
    s.ok = true;
    Serial.println("[HW] QMI8658 IMU OK");
    return true;
}

static inline bool imu_poll(ImuState &s) {
    if (!s.ok) return false;
    uint8_t raw[6];
    if (!i2c_read_regs(ADDR_QMI8658, 0x35, raw, 6)) return false;
    int16_t rx = (int16_t)((raw[1] << 8) | raw[0]);
    int16_t ry = (int16_t)((raw[3] << 8) | raw[2]);
    int16_t rz = (int16_t)((raw[5] << 8) | raw[4]);
    s.ax = rx / 4096.0f;
    s.ay = ry / 4096.0f;
    s.az = rz / 4096.0f;

    float mag = sqrtf(s.ax * s.ax + s.ay * s.ay + s.az * s.az);
    uint32_t now = millis();
    if (mag > 1.32f && (now - s.lastStepMs) > 360) {
        s.steps++;
        s.lastStepMs = now;
    }
    bool wake = false;
    if (s.wristWakeEnabled && !g_screen_on && s.lastAz < 0.45f && s.az > 0.72f) {
        wake = true;
    }
    s.lastAz = s.az;
    return wake;
}
