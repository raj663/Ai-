#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <ESP_I2S.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include "Settings.h"

// Hardware objects (30-pin ESP32 DevKit V1 + INMP441 + MAX98357A + SH1106)
static I2SClass mic;
static I2SClass amp;
static U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2Panel(U8G2_R0, U8X8_PIN_NONE, OLED_SCL, OLED_SDA);
bool displayOK = false;

static WebServer portal(80);
static DNSServer dnsServer;
static bool hotspotActive = false;
static bool mdnsStarted = false;

static String cfgWifiSsid = J_WIFI_NAME;
static String cfgWifiPass = J_WIFI_PASS;
static String cfgGeminiKey = J_GEMINI_KEY;
static String cfgGeminiModel = J_MODEL;
static String cfgBridgeUrl = J_BRIDGE_URL;

static bool hardware = false;
static volatile bool askPending = false;
static volatile bool rebootPending = false;
static volatile bool resetCfgPending = false;

static int32_t rxBuf[512];
static int16_t txBuf[1024];
static float dcOffset = 0.0f;

static uint32_t lastTurnMs = 0;
static uint32_t totalTurns = 0;
static uint32_t failedTurns = 0;
static int lastBridgeHttp = 0;
static String lastStatusMsg = "BOOT";

#include "Display.h"
#include "GeminiLive.h"

static String jsonEscape(const String& in) {
  String out;
  out.reserve(in.length() + 16);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out += c;
  }
  return out;
}

static String htmlEscape(const String& in) {
  String out;
  out.reserve(in.length() + 16);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else if (c == '\'') out += "&#39;";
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

static void saveConfig(const String& ssid, const String& pass, const String& gkey,
                       const String& gmodel, const String& bridge) {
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

static void clearConfig() {
  Preferences p;
  if (p.begin("jarvis_cfg", false)) {
    p.clear();
    p.end();
  }
  cfgWifiSsid = J_WIFI_NAME;
  cfgWifiPass = J_WIFI_PASS;
  cfgGeminiKey = J_GEMINI_KEY;
  cfgGeminiModel = J_MODEL;
  cfgBridgeUrl = J_BRIDGE_URL;
}

static void* allocAudioBuffer(size_t bytes) {
  if (psramFound()) {
    void* ptr = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ptr) return ptr;
  }
  return malloc(bytes);
}

static float calcRms(const int16_t* p, size_t n) {
  if (!p || n == 0) return 0.0f;
  double sum = 0.0;
  for (size_t i = 0; i < n; i++) {
    double v = (double)p[i];
    sum += v * v;
  }
  return sqrtf((float)(sum / (double)n));
}

static bool captureChunk(int16_t* out, size_t count) {
  size_t done = 0;
  while (done < count) {
    size_t n = (count - done) > 256 ? 256 : (count - done);
    size_t needBytes = n * 8;  // 32-bit stereo I2S frames
    if (mic.readBytes((char*)rxBuf, needBytes) != needBytes) return false;
    for (size_t i = 0; i < n; i++) {
      int32_t x = rxBuf[i * 2] >> MIC_SHIFT;
      dcOffset += ((float)x - dcOffset) / 128.0f;
      int32_t v = (int32_t)((float)x - dcOffset);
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

static void setLeds(bool micLed, bool cmdLed) {
  digitalWrite(LED_PIN, micLed ? HIGH : LOW);
  digitalWrite(LED_CMD_PIN, cmdLed ? HIGH : LOW);
}

static bool voiceTurn() {
  if (!hardware) {
    lastStatusMsg = "NO_I2S";
    show("I2S ERROR");
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    lastStatusMsg = "NO_WIFI";
    show("NO WI-FI");
    delay(800);
    return false;
  }
  if (cfgBridgeUrl.length() == 0) {
    lastStatusMsg = "NO_BRIDGE";
    show("SET BRIDGE");
    return false;
  }

  const size_t totalSamples = (size_t)SAMPLE_RATE * (size_t)RECORD_SECONDS;
  const size_t pcmBytes = totalSamples * 2;
  const size_t wavBytes = 44 + pcmBytes;

  uint8_t* wav = (uint8_t*)allocAudioBuffer(wavBytes);
  if (!wav) {
    failedTurns++;
    lastStatusMsg = "OOM";
    show("OOM ERROR");
    return false;
  }
  writeWavHeader(wav, pcmBytes, SAMPLE_RATE);

  setLeds(true, true);
  lastStatusMsg = "RECORDING";
  show("SPEAK NOW", true);

  int16_t* pcmOut = (int16_t*)(wav + 44);
  size_t captured = 0;
  uint32_t lastUiMs = 0;
  while (captured < totalSamples) {
    portal.handleClient();
    size_t n = (totalSamples - captured) > 512 ? 512 : (totalSamples - captured);
    if (!captureChunk(pcmOut + captured, n)) {
      free(wav);
      setLeds(false, false);
      failedTurns++;
      lastStatusMsg = "MIC_ERR";
      show("MIC ERROR");
      return false;
    }
    Screen::level(calcRms(pcmOut + captured, n));
    if (millis() - lastUiMs > 180) {
      lastUiMs = millis();
      show("SPEAK NOW", true);
    }
    captured += n;
  }

  setLeds(false, true);
  lastStatusMsg = "THINKING";
  show("THINKING...");

  HTTPClient http;
  http.setTimeout(BRIDGE_TIMEOUT_MS);
  if (!http.begin(cfgBridgeUrl)) {
    free(wav);
    setLeds(false, false);
    failedTurns++;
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
    Serial.printf("[BRIDGE] HTTP %d: %s\n", code, http.errorToString(code).c_str());
    http.end();
    setLeds(false, false);
    failedTurns++;
    lastStatusMsg = "HTTP_" + String(code);
    show("BRIDGE FAIL");
    delay(1000);
    return false;
  }

  int len = http.getSize();
  WiFiClient* stream = http.getStreamPtr();
  lastStatusMsg = "SPEAKING";
  show("SPEAKING...");

  uint8_t chunk[1024];
  amp.configureTX(SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);

  uint32_t startMs = millis();
  uint32_t lastBarMs = 0;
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
        Screen::level(calcRms(s, samples));
        if (millis() - lastBarMs > 200) {
          lastBarMs = millis();
          show("SPEAKING...");
        }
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
  setLeds(false, false);
  totalTurns++;
  lastTurnMs = millis();
  lastStatusMsg = "READY";
  show(WiFi.localIP().toString().c_str());
  return true;
}

static String activeIpString() {
  return (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
}

static void setupPortal() {
  portal.on("/", HTTP_GET, []() {
    String ip = activeIpString();
    String html = R"HTML(<!doctype html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>
<title>Jarvis ESP32</title></head><body style='font-family:sans-serif;max-width:520px;margin:20px auto;padding:0 12px'>
<h2>Jarvis Voice Control</h2>
<p>IP: <b>)HTML" + htmlEscape(ip) + R"HTML(</b> | mDNS: <b>http://jarvis.local/</b></p>
<form method='POST' action='/save'>
Wi-Fi SSID:<br><input style='width:100%' name='ssid' value=')HTML" + htmlEscape(cfgWifiSsid) + R"HTML('><br><br>
Wi-Fi Password:<br><input style='width:100%' name='pass' type='password' value=')HTML" + htmlEscape(cfgWifiPass) + R"HTML('><br><br>
Gemini API Key:<br><input style='width:100%' name='gkey' value=')HTML" + htmlEscape(cfgGeminiKey) + R"HTML('><br><br>
Gemini Model:<br><input style='width:100%' name='gmodel' value=')HTML" + htmlEscape(cfgGeminiModel) + R"HTML('><br><br>
Bridge URL:<br><input style='width:100%' name='bridge' value=')HTML" + htmlEscape(cfgBridgeUrl) + R"HTML('><br><br>
<button type='submit'>Save &amp; Reboot</button>
</form>
<p><a href='/ask'>Talk Now</a> | <a href='/status'>Status JSON</a> | <a href='/reboot'>Reboot</a> | <a href='/reset'>Factory Reset Config</a></p>
</body></html>)HTML";
    portal.send(200, "text/html", html);
  });

  portal.on("/save", HTTP_POST, []() {
    saveConfig(portal.arg("ssid"), portal.arg("pass"), portal.arg("gkey"),
               portal.arg("gmodel"), portal.arg("bridge"));
    rebootPending = true;
    portal.send(200, "text/html", "<h3>Saved. Rebooting...</h3>");
  });

  portal.on("/reset", HTTP_GET, []() {
    resetCfgPending = true;
    rebootPending = true;
    portal.send(200, "application/json", R"JSON({"resetting":true})JSON");
  });

  portal.on("/reboot", HTTP_GET, []() {
    rebootPending = true;
    portal.send(200, "application/json", R"JSON({"rebooting":true})JSON");
  });

  portal.on("/ask", HTTP_GET, []() {
    askPending = true;
    portal.send(202, "application/json", R"JSON({"queued":true})JSON");
  });

  portal.on("/status", HTTP_GET, []() {
    bool connectedNow = (WiFi.status() == WL_CONNECTED);
    String ip = activeIpString();
    String json = String("{\"wifi\":") + (connectedNow ? "true" : "false") +
                  ",\"ip\":\"" + jsonEscape(ip) + "\"" +
                  ",\"mdns\":\"http://jarvis.local/\"" +
                  ",\"state\":\"" + jsonEscape(lastStatusMsg) + "\"" +
                  ",\"bridgeHttp\":" + String(lastBridgeHttp) +
                  ",\"turns\":" + String(totalTurns) +
                  ",\"failedTurns\":" + String(failedTurns) +
                  ",\"lastTurnMs\":" + String(lastTurnMs) +
                  ",\"bridge\":\"" + jsonEscape(cfgBridgeUrl) + "\"" +
                  ",\"model\":\"" + jsonEscape(cfgGeminiModel) + "\"" +
                  ",\"psram\":" + String(psramFound() ? "true" : "false") +
                  ",\"heap\":" + String(ESP.getFreeHeap()) + "}";
    portal.send(200, "application/json", json);
  });

  portal.onNotFound([]() {
    String ip = activeIpString();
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
  delay(250);
  pinMode(LED_PIN, OUTPUT);
  pinMode(LED_CMD_PIN, OUTPUT);
  setLeds(false, false);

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
    mdnsStarted = MDNS.begin("jarvis");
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
  if (resetCfgPending) {
    resetCfgPending = false;
    clearConfig();
  }
  if (rebootPending) {
    delay(400);
    ESP.restart();
  }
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
    else if (ch == 'r' || ch == 'R') rebootPending = true;
  }

  if (askPending) {
    askPending = false;
    voiceTurn();
  }
  yield();
}

