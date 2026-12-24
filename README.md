# Jarvis ESP32 Complete GitHub Factory BIN Bundle

1. Upload all files from this ZIP to a GitHub repository (`main` branch).
2. GitHub Actions (`.github/workflows/build.yml`) compiles `JarvisGemini` with ESP32 Core `3.1.1` (`huge_app`) and merges `factory.bin`.
3. Download artifact `jarvis-esp32-factory-bin` -> `factory.bin` and flash at `0x0`.
4. Connect to `Jarvis-ESP32-Setup` hotspot -> open `http://192.168.4.1`, save Wi-Fi + Gemini API Key + Bridge URL.
5. After reboot, the OLED displays the Wi-Fi IP address (`http://<ESP_IP>/` and `http://jarvis.local/`).
