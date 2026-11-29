#pragma once

#include <Arduino.h>
#include <esp32-hal-rgb-led.h>
#include <esp_system.h>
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

// Boot/stage instrumentation (defined in target.cpp, RTC-backed so the
// values survive a warm reset): lets a reboot report where it died.
//   stage 1 = board begin, 2 = setup ready, 3 = TX started, 4 = TX finished
int  tlora_prev_stage();
void tlora_set_stage(int stage);
int  tlora_boot_count_inc();

class TLoraDualBoard : public ESP32Board {
  // Status LED is a single WS2812 NeoPixel on GPIO 5 (GRB), NOT a plain
  // GPIO LED — it only answers the NeoPixel protocol (neopixelWrite).
  //   boot: blue blink (3x) | TX: red | RX: green flash
  //   idle: breathing white for the first 3 minutes after boot, then one
  //         short white blink per minute at the same dim level (Chad's
  //         spec 2026-11-28: a settled node should go quiet, not breathe
  //         forever; the per-minute blink is just a heartbeat).
  enum LedMode : uint8_t { LED_BOOT, LED_IDLE, LED_TX, LED_RX };
  LedMode _ledMode = LED_BOOT;
  bool _bootReportPending = true;
  int _prevStage = 0;
  int _bootCount = 0;
  uint32_t _ledBootAt = 0;
  uint32_t _ledRxUntil = 0;
  uint32_t _ledLastTick = 0;
  int32_t _ledLastVal = -1;

  // Global LED brightness scale (percent) - the bare NeoPixel is harsh.
  static const int LED_BRIGHTNESS_PCT = 15;
  void ledWrite(uint8_t r, uint8_t g, uint8_t b) {
    r = (uint8_t)((r * LED_BRIGHTNESS_PCT + 50) / 100);
    g = (uint8_t)((g * LED_BRIGHTNESS_PCT + 50) / 100);
    b = (uint8_t)((b * LED_BRIGHTNESS_PCT + 50) / 100);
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
    _prevStage = tlora_prev_stage();
    _bootCount = tlora_boot_count_inc();
    tlora_set_stage(1);
    ESP32Board::begin();
    pinMode(P_FEM1_TX, OUTPUT);
    pinMode(P_FEM1_RX, OUTPUT);
    digitalWrite(P_FEM1_TX, LOW);
    digitalWrite(P_FEM1_RX, HIGH);   // resting state = receive
    _ledBootAt = millis();
    _ledMode = LED_BOOT;
    ledWriteNow(0, 0, 110);          // blue: first boot blink
    tlora_set_stage(2);
  }

  void loop() override {
    if (_bootReportPending) {
      _bootReportPending = false;
      static const char* reasonNames[] = {"?", "POWERON", "EXT", "SW", "PANIC",
        "INT_WDT", "TASK_WDT", "WDT", "DEEPSLEEP", "BROWNOUT", "SDIO"};
      int rr = (int)esp_reset_reason();
      Serial.printf("DEBUG: TLora boot #%d reset=%d (%s) prev_stage=%d "
                    "(1=begin,2=ready,3=tx_start,4=tx_done)\n",
                    _bootCount, rr,
                    (rr >= 1 && rr <= 10) ? reasonNames[rr] : "?",
                    _prevStage);
    }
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
        uint32_t up = now - _ledBootAt;
        if (up < 180000) {
          // first 3 minutes: breathing white, 3.2 s cycle, brightness 5..45
          float phase = (now % 3200) / 3200.0f;
          float s = 0.5f - 0.5f * cosf(2.0f * (float)PI * phase);
          uint8_t v = (uint8_t)(5.0f + 40.0f * s);
          ledWrite(v, v, v);
        } else {
          // settled: one 200 ms white blink per minute at the breathing
          // peak level (40, pre-dimming), dark the rest of the minute
          if ((up % 60000) < 200) ledWrite(40, 40, 40); else ledWrite(0, 0, 0);
        }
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
    tlora_set_stage(3);
    digitalWrite(P_FEM1_RX, LOW);
    digitalWrite(P_FEM1_TX, HIGH);
    _ledMode = LED_TX;
    ledWriteNow(130, 0, 0);
  }

  void onAfterTransmit() override {
    tlora_set_stage(4);
    digitalWrite(P_FEM1_TX, LOW);
    digitalWrite(P_FEM1_RX, HIGH);
    if (_ledMode == LED_TX) _ledMode = LED_IDLE;
  }

  const char* getManufacturerName() const override {
    return "LilyGO T-LoRa Dual (custom MeshCore port)";
  }
};
