# ESP32 / ESP8266 Wi-Fi Teleoperated Rover (Anti-Brownout Edition)

[![Platform: ESP32 / ESP8266](https://img.shields.io/badge/Platform-ESP32_%2F_ESP8266-E7352C?style=flat-square&logo=espressif&logoColor=white)](https://github.com/ALWINTR/ESP32-WiFi-Teleop-Rover)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue?style=flat-square)](LICENSE)

Dual-target (**ESP32** & **ESP8266**) Wi-Fi web-controlled rover engineered for brownout immunity on standard battery packs: integrates **slew-rate motor acceleration ramping**, CPU clock downscaling (`160 MHz`), tuned Wi-Fi TX power, captive-portal SoftAP control (`ESP32-Car`), and touch web buttons.

## Pinout (ESP32 Contiguous D14–D32 Bus)

- **Left Motor (`ENA`, `IN1`, `IN2`)**: `GPIO 14` (PWM), `GPIO 27`, `GPIO 26`
- **Right Motor (`IN3`, `IN4`, `ENB`)**: `GPIO 25`, `GPIO 33`, `GPIO 32` (PWM)

See [wiring_diagram.md](wiring_diagram.md) for complete power regulation and H-bridge connections.
