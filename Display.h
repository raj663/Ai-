#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <U8g2lib.h>

extern U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2Panel;
extern bool displayOK;

namespace Screen {
  static int lastLevel = 0;

  inline void begin() {
    if (!displayOK) return;
    u8g2Panel.clearBuffer();
    u8g2Panel.setFont(u8g2_font_6x12_tf);
    u8g2Panel.drawStr(4, 18, "JARVIS V5 READY");
    u8g2Panel.sendBuffer();
  }

  inline void level(float rmsVal) {
    int bars = (int)(rmsVal / 350.0f);
    if (bars < 0) bars = 0;
    if (bars > 16) bars = 16;
    lastLevel = bars;
  }
}

inline void show(const char* label, bool listen = false) {
  Serial.printf("[OLED] %s%s\n", label ? label : "", listen ? " (LISTEN)" : "");
  if (!displayOK) return;
  u8g2Panel.clearBuffer();
  u8g2Panel.setFont(u8g2_font_ncenB08_tr);
  u8g2Panel.drawStr(2, 22, label ? label : "");
  u8g2Panel.setFont(u8g2_font_6x10_tf);
  u8g2Panel.drawStr(2, 40, listen ? "MIC: RECORDING" : "STATE: ACTIVE");
  int w = Screen::lastLevel * 7;
  if (w > 120) w = 120;
  u8g2Panel.drawFrame(2, 49, 124, 11);
  if (w > 0) u8g2Panel.drawBox(4, 51, w, 7);
  u8g2Panel.sendBuffer();
}
