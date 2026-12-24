#pragma once
#include <stdint.h>

// ESP32 DevKit V1 (30-Pin) Hardware Pins
#define MIC_CLK 26
#define MIC_WS 25
#define MIC_DATA 32

#define AMP_CLK 14
#define AMP_WS 33
#define AMP_DATA 27

#define OLED_SDA 4
#define OLED_SCL 15
#define OLED_ADDRESS 0x3C

#define LED_CMD_PIN 18
#define LED_PIN 2

#ifndef OLED_DRIVER_SH1106
#define OLED_DRIVER_SH1106 1
#endif

// Defaults (editable via Wi-Fi Setup Portal at 192.168.4.1 or /settings)
#define J_WIFI_NAME ""
#define J_WIFI_PASS ""
#define J_GEMINI_KEY ""
#define J_MODEL "gemini-2.5-flash"
#define J_BRIDGE_URL "http://192.168.1.100:8000/voice"

constexpr uint32_t BRIDGE_TIMEOUT_MS = 30000;
constexpr int VOLUME_PERCENT = 40;
constexpr int MIC_SHIFT = 13;
constexpr int RECORD_SECONDS = 4;
constexpr int SAMPLE_RATE = 16000;
