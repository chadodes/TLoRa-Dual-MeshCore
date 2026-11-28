#pragma once

#include <Arduino.h>
#include <esp32-hal-rgb-led.h>
#include <helpers/ESP32Board.h>

// LILYGO T-LoRa Dual (T-ELRS) — custom MeshCore port, Radio 1 only.
//
// The board's AT2401 front-end switch for radio 1 is driven from ESP32 GPIOs
// (not from radio DIO pins), so it is switched here in the board hooks that
// MeshCore already calls around every transmission:
//   resting / receiving:  RX1 (GPIO 10) HIGH, TX1 (GPIO 14) LOW
//   transmitting:         TX1 (GPIO 14) HIGH, RX1 (GPIO 10) LOW
// These are the states proven on the bench 2026-11-28 with the high-power PA
// forced (HP 22 dBm -> RSSI -43 dBm / SNR +12 across the bench loopback).
#ifndef P_FEM1_TX
  #define P_FEM1_TX 14
#endif
#ifndef P_FEM1_RX
  #define P_FEM1_RX 10
#endif
#ifndef P_STATUS_LED
  #define P_STATUS_LED 5
#endif

class TLoraDualBoard : public ESP32Board {
  // Status LED is a single WS2812 NeoPixel on GPIO 5 (GRB), NOT a plain
  // GPIO LED — it only answers the NeoPixel protocol (neopixelWrite).
  //   boot: blue blink (3x) | idle: breathing white | TX: red | RX: green flash
  enum LedMode : uint8_t { LED_BOOT, LED_IDLE, LED_TX, LED_RX };
  LedMode _ledMode = LED_BOOT;
  uint32_t _ledBootAt = 0;
  uint32_t _ledRxUntil = 0;
  uint32_t _ledLastTick = 0;
  int32_t _ledLastVal = -1;

  void ledWrite(uint8_t r, uint8_t g, uint8_t b) {
    int32_t packed = ((int32_t)r << 16) | ((int32_t)g << 8) | (int32_t)b;
    if (packed == _ledLastVal) return;
    _ledLastVal = packed;
    neopixelWrite(P_STATUS_LED, r, g, b);
  }
  void ledWriteNow(uint8_t r, uint8_t g, uint8_t b) {
    _ledLastVal = -1;
    ledWrite(r, g, b);
  }

public:
  void begin() {
    ESP32Board::begin();
    pinMode(P_FEM1_TX, OUTPUT);
    pinMode(P_FEM1_RX, OUTPUT);
    digitalWrite(P_FEM1_TX, LOW);
    digitalWrite(P_FEM1_RX, HIGH);   // resting state = receive
    _ledBootAt = millis();
    _ledMode = LED_BOOT;
    ledWriteNow(0, 0, 110);          // blue: first boot blink
  }

  void loop() override {
    uint32_t now = millis();
    if (now - _ledLastTick < 25) return;   // cap LED updates at ~40 fps
    _ledLastTick = now;
    switch (_ledMode) {
      case LED_BOOT: {
        uint32_t el = now - _ledBootAt;
        if (el >= 1500) { _ledMode = LED_IDLE; break; }
        if (((el / 250) % 2) == 0) ledWrite(0, 0, 110); else ledWrite(0, 0, 0);
        break;
      }
      case LED_TX:
        ledWrite(130, 0, 0);
        break;
      case LED_RX:
        if ((int32_t)(now - _ledRxUntil) >= 0) { _ledMode = LED_IDLE; break; }
        ledWrite(0, 130, 0);
        break;
      case LED_IDLE:
      default: {
        // breathing white: 3.2 s cycle, brightness 5..45 (gentle on current)
        float phase = (now % 3200) / 3200.0f;
        float s = 0.5f - 0.5f * cosf(2.0f * (float)PI * phase);
        uint8_t v = (uint8_t)(5.0f + 40.0f * s);
        ledWrite(v, v, v);
        break;
      }
    }
  }

  // Called by TLoraDualWrapper when a packet has been received.
  void noteRx() {
    if (_ledMode == LED_TX) return;
    _ledMode = LED_RX;
    _ledRxUntil = millis() + 300;
    ledWriteNow(0, 130, 0);
  }

  void onBeforeTransmit() override {
    digitalWrite(P_FEM1_RX, LOW);
    digitalWrite(P_FEM1_TX, HIGH);
    _ledMode = LED_TX;
    ledWriteNow(130, 0, 0);
  }

  void onAfterTransmit() override {
    digitalWrite(P_FEM1_TX, LOW);
    digitalWrite(P_FEM1_RX, HIGH);
    if (_ledMode == LED_TX) _ledMode = LED_IDLE;
  }

  const char* getManufacturerName() const override {
    return "LilyGO T-LoRa Dual (custom MeshCore port)";
  }
};
