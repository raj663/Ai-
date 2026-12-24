#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Wire.h>
#include <ESP_I2S.h>
#include <Preferences.h>
#include "Settings.h"

static I2SClass mic;
static I2SClass amp;
static U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2Panel(U8G2_R0, U8X8_PIN_NONE, OLED_SCL, OLED_SDA);
bool displayOK = false;

static WebServer portal(80);
static DNSServer dnsServer;
static bool hotspotActive = false;

static String cfgWifiSsid = J_WIFI_NAME;
static String cfgWifiPass = J_WIFI_PASS;
static String cfgGeminiKey = J_GEMINI_KEY;
static String cfgGeminiModel = J_MODEL;
static String cfgBridgeUrl = J_BRIDGE_URL;

static bool hardware = false;
static bool askPending = false;
static bool rebootPending = false;
static int32_t rxBuf[512];
static int16_t txBuf[1024];
static float dcOffset = 0.0f;
static uint32_t lastTurnMs = 0;
static uint32_t totalTurns = 0;
static int lastBridgeHttp = 0;
static String lastStatusMsg = "BOOT";

#include "Display.h"
#include "GeminiLive.h"

static String jsonEscape(const String& in) {
  String out;
  out.reserve(in.length() + 12);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '\\') out += "\\\\";
    else if (c == '\"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else out += c;
  }
  return out;
}

static void loadConfig() {
  Preferences p;
  if (p.begin("jarvis_cfg", true)) {
    String s = p.getString("ssid", "");
    String pw = p.getString("pass", "");
    String k = p.getString("gkey", "");
    String m = p.getString("gmodel", "");
    String b = p.getString("bridge", "");
    if (s.length()) cfgWifiSsid = s;
    if (pw.length()) cfgWifiPass = pw;
    if (k.length()) cfgGeminiKey = k;
    if (m.length()) cfgGeminiModel = m;
    if (b.length()) cfgBridgeUrl = b;
    p.end();
  }
}

static void saveConfig(const String& ssid, const String& pass, const String& gkey, const String& gmodel, const String& bridge) {
  Preferences p;
  if (p.begin("jarvis_cfg", false)) {
    p.putString("ssid", ssid);
    p.putString("pass", pass);
    p.putString("gkey", gkey);
    p.putString("gmodel", gmodel.length() ? gmodel : J_MODEL);
    p.putString("bridge", bridge.length() ? bridge : J_BRIDGE_URL);
    p.end();
  }
  cfgWifiSsid = ssid;
  cfgWifiPass = pass;
  cfgGeminiKey = gkey;
  cfgGeminiModel = gmodel.length() ? gmodel : J_MODEL;
  cfgBridgeUrl = bridge.length() ? bridge : J_BRIDGE_URL;
}

static float calcRms(const int16_t* p, size_t n) {
  float sum = 0.0f;
  for (size_t i = 0; i < n; i++) sum += (float)p[i] * (float)p[i];
  return sqrtf(sum / (n ? n : 1));
}

static bool captureChunk(int16_t* out, size_t count) {
  size_t done = 0;
  while (done < count) {
    size_t n = (count - done) > 256 ? 256 : (count - done);
    size_t needBytes = n * 8;
    if (mic.readBytes((char*)rxBuf, needBytes) != needBytes) return false;
    for (size_t i = 0; i < n; i++) {
      int32_t x = rxBuf[i * 2] >> MIC_SHIFT;
      dcOffset += (x - dcOffset) / 128.0f;
      int32_t v = (int32_t)(x - dcOffset);
      if (v < -32768) v = -32768;
      if (v > 32767) v = 32767;
      out[done + i] = (int16_t)v;
    }
    done += n;
  }
  return true;
}

static void writeWavHeader(uint8_t* hdr, uint32_t pcmBytes, uint32_t sampleRate = SAMPLE_RATE) {
  uint32_t byteRate = sampleRate * 2;
  uint32_t chunkSize = 36 + pcmBytes;
  memcpy(hdr, "RIFF", 4);
  memcpy(hdr + 4, &chunkSize, 4);
  memcpy(hdr + 8, "WAVEfmt ", 8);
  uint32_t fmtSize = 16;
  uint16_t audioFormat = 1, channels = 1, bitsPerSample = 16, blockAlign = 2;
  memcpy(hdr + 16, &fmtSize, 4);
  memcpy(hdr + 20, &audioFormat, 2);
  memcpy(hdr + 22, &channels, 2);
  memcpy(hdr + 24, &sampleRate, 4);
  memcpy(hdr + 28, &byteRate, 4);
  memcpy(hdr + 32, &blockAlign, 2);
  memcpy(hdr + 34, &bitsPerSample, 2);
  memcpy(hdr + 36, "data", 4);
  memcpy(hdr + 40, &pcmBytes, 4);
}

static bool voiceTurn() {
  if (WiFi.status() != WL_CONNECTED) {
    lastStatusMsg = "NO_WIFI";
    show("NO WI-FI");
    delay(1000);
    return false;
  }
  const size_t totalSamples = SAMPLE_RATE * RECORD_SECONDS;
  const size_t pcmBytes = totalSamples * 2;
  const size_t wavBytes = 44 + pcmBytes;

  uint8_t* wav = (uint8_t*)malloc(wavBytes);
  if (!wav) {
    lastStatusMsg = "OOM";
    show("OOM ERROR");
    return false;
  }
  writeWavHeader(wav, pcmBytes, SAMPLE_RATE);

  digitalWrite(LED_PIN, HIGH);
  digitalWrite(LED_CMD_PIN, HIGH);
  lastStatusMsg = "RECORDING";
  show("SPEAK NOW", true);

  int16_t* pcmOut = (int16_t*)(wav + 44);
  size_t captured = 0;
  while (captured < totalSamples) {
    size_t n = (totalSamples - captured) > 512 ? 512 : (totalSamples - captured);
    if (!captureChunk(pcmOut + captured, n)) {
      free(wav);
      digitalWrite(LED_PIN, LOW);
      digitalWrite(LED_CMD_PIN, LOW);
      lastStatusMsg = "MIC_ERR";
      show("MIC ERROR");
      return false;
    }
    Screen::level(calcRms(pcmOut + captured, n));
    captured += n;
  }

  digitalWrite(LED_PIN, LOW);
  lastStatusMsg = "THINKING";
  show("THINKING...");

  HTTPClient http;
  http.setTimeout(BRIDGE_TIMEOUT_MS);
  if (!http.begin(cfgBridgeUrl)) {
    free(wav);
    digitalWrite(LED_CMD_PIN, LOW);
    lastStatusMsg = "URL_ERR";
    show("BRIDGE URL ERR");
    return false;
  }
  http.addHeader("Content-Type", "audio/wav");
  http.addHeader("X-Gemini-Key", cfgGeminiKey);
  http.addHeader("X-Gemini-Model", cfgGeminiModel);

  int code = http.POST(wav, wavBytes);
  free(wav);
  lastBridgeHttp = code;

  if (code != 200) {
    http.end();
    digitalWrite(LED_CMD_PIN, LOW);
    lastStatusMsg = "HTTP_" + String(code);
    show("BRIDGE FAIL");
    delay(1200);
    return false;
  }

  int len = http.getSize();
  WiFiClient* stream = http.getStreamPtr();
  lastStatusMsg = "SPEAKING";
  show("SPEAKING...");

  uint8_t chunk[1024];
  amp.configureTX(SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);

  uint32_t startMs = millis();
  while (http.connected() && (len > 0 || len == -1)) {
    size_t avail = stream->available();
    if (avail) {
      size_t toRead = avail > sizeof(chunk) ? sizeof(chunk) : avail;
      toRead &= ~1U;
      if (toRead == 0) { delay(2); continue; }
      int r = stream->readBytes((char*)chunk, toRead);
      if (r > 0) {
        size_t samples = (size_t)r / 2;
        const int16_t* s = (const int16_t*)chunk;
        for (size_t i = 0; i < samples; i++) {
          int32_t v = ((int32_t)s[i]) * VOLUME_PERCENT / 100;
          if (v < -32768) v = -32768;
          if (v > 32767) v = 32767;
          txBuf[2 * i] = (int16_t)v;
          txBuf[2 * i + 1] = (int16_t)v;
        }
        amp.write((uint8_t*)txBuf, samples * 4);
        if (len > 0) len -= r;
        startMs = millis();
      }
    } else {
      if (millis() - startMs > 8000) break;
      delay(5);
    }
  }

  http.end();
  digitalWrite(LED_CMD_PIN, LOW);
  totalTurns++;
  lastTurnMs = millis();
  lastStatusMsg = "READY";
  show(WiFi.localIP().toString().c_str());
  return true;
}

static void setupPortal() {
  portal.on("/", HTTP_GET, []() {
    String ip = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
    String html = "<!doctype html><html><meta name='viewport' content='width=device-width,initial-scale=1'>"
                  "<body style='font-family:sans-serif;max-width:480px;margin:20px auto'>"
                  "<h2>Jarvis Voice Control (" + jsonEscape(ip) + ")</h2>"
                  "<form method='POST' action='/save'>"
                  "Wi-Fi SSID:<br><input style='width:100%' name='ssid' value='" + jsonEscape(cfgWifiSsid) + "'><br><br>"
                  "Wi-Fi Pass:<br><input style='width:100%' name='pass' type='password' value='" + jsonEscape(cfgWifiPass) + "'><br><br>"
                  "Gemini API Key:<br><input style='width:100%' name='gkey' value='" + jsonEscape(cfgGeminiKey) + "'><br><br>"
                  "Gemini Model:<br><input style='width:100%' name='gmodel' value='" + jsonEscape(cfgGeminiModel) + "'><br><br>"
                  "Bridge URL:<br><input style='width:100%' name='bridge' value='" + jsonEscape(cfgBridgeUrl) + "'><br><br>"
                  "<button type='submit'>Save & Reboot</button></form>"
                  "<p><a href='/ask'>Talk Now</a> | <a href='/status'>Status JSON</a> | <a href='/reboot'>Reboot</a></p>"
                  "</body></html>";
    portal.send(200, "text/html", html);
  });

  portal.on("/save", HTTP_POST, []() {
    saveConfig(portal.arg("ssid"), portal.arg("pass"), portal.arg("gkey"), portal.arg("gmodel"), portal.arg("bridge"));
    rebootPending = true;
    portal.send(200, "text/html", "<h3>Saved. Rebooting...</h3>");
  });

  portal.on("/reboot", HTTP_GET, []() {
    rebootPending = true;
    portal.send(200, "application/json", "{\"rebooting\":true}");
  });

  portal.on("/ask", HTTP_GET, []() {
    askPending = true;
    portal.send(202, "application/json", "{\"queued\":true}");
  });

  portal.on("/status", HTTP_GET, []() {
    String ip = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
    String json = "{\"wifi\":" + String(WiFi.status() == WL_CONNECTED ? "true" : "false") +
                  ",\"ip\":\"" + jsonEscape(ip) +
                  \",\"mdns\":\"http://jarvis.local/\"" +
                  ",\"state\":\"" + jsonEscape(lastStatusMsg) +
                  \",\"bridgeHttp\":" + String(lastBridgeHttp) +
                  ",\"turns\":" + String(totalTurns) +
                  ",\"bridge\":\"" + jsonEscape(cfgBridgeUrl) +
                  \",\"model\":\"" + jsonEscape(cfgGeminiModel) +
                  \",\"heap\":" + String(ESP.getFreeHeap()) + "}";
    portal.send(200, "application/json", json);
  });

  portal.onNotFound([]() {
    String ip = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
    portal.sendHeader("Location", "http://" + ip + "/");
    portal.send(302, "text/plain", "");
  });
  portal.begin();
}

static void startHotspot() {
  WiFi.mode(WIFI_AP);
  IPAddress apIP(192, 168, 4, 1);
  WiFi.softAPConfig(apIP, apIP, IPAddress(255, 255, 255, 0));
  WiFi.softAP("Jarvis-ESP32-Setup");
  dnsServer.start(53, "*", apIP);
  hotspotActive = true;
  setupPortal();
  lastStatusMsg = "AP_192.168.4.1";
  show("AP 192.168.4.1");
}

static void startJarvis() {
  Serial.begin(115200);
  delay(300);
  pinMode(LED_PIN, OUTPUT);
  pinMode(LED_CMD_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
  digitalWrite(LED_CMD_PIN, LOW);

  loadConfig();
  Wire.begin(OLED_SDA, OLED_SCL);
  Wire.setClock(100000);
  u8g2Panel.setI2CAddress(OLED_ADDRESS << 1);
  displayOK = u8g2Panel.begin();
  Screen::begin();

  mic.setPins(MIC_CLK, MIC_WS, -1, MIC_DATA);
  amp.setPins(AMP_CLK, AMP_WS, AMP_DATA, -1);
  mic.setTimeout(600);
  hardware = mic.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO) &&
             amp.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  if (!hardware) {
    lastStatusMsg = "I2S_ERR";
    show("I2S ERROR");
    return;
  }

  if (cfgWifiSsid.length() > 0) {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.begin(cfgWifiSsid.c_str(), cfgWifiPass.c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(250);
  }

  if (WiFi.status() == WL_CONNECTED) {
    MDNS.begin("jarvis");
    setupPortal();
    lastStatusMsg = "READY";
    String ip = WiFi.localIP().toString();
    Serial.printf("[WIFI] IP: http://%s/ (http://jarvis.local/)\n", ip.c_str());
    show(ip.c_str());
  } else {
    startHotspot();
  }
}

static void runJarvis() {
  if (rebootPending) { delay(400); ESP.restart(); }
  if (hotspotActive) {
    dnsServer.processNextRequest();
    portal.handleClient();
    return;
  }
  portal.handleClient();

  if (WiFi.status() != WL_CONNECTED && cfgWifiSsid.length() > 0) {
    static uint32_t lastRetry = 0;
    if (millis() - lastRetry > 10000) {
      lastRetry = millis();
      WiFi.reconnect();
    }
  }

  if (Serial.available()) {
    char ch = Serial.read();
    if (ch == 'a' || ch == 'A') askPending = true;
  }

  if (askPending) {
    askPending = false;
    voiceTurn();
  }
  yield();
}
