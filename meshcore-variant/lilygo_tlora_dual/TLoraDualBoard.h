#pragma once

#include <Arduino.h>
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

class TLoraDualBoard : public ESP32Board {
public:
  void begin() {
    ESP32Board::begin();
    pinMode(P_FEM1_TX, OUTPUT);
    pinMode(P_FEM1_RX, OUTPUT);
    digitalWrite(P_FEM1_TX, LOW);
    digitalWrite(P_FEM1_RX, HIGH);   // resting state = receive
  }

  void onBeforeTransmit() override {
    digitalWrite(P_FEM1_RX, LOW);
    digitalWrite(P_FEM1_TX, HIGH);
  }

  void onAfterTransmit() override {
    digitalWrite(P_FEM1_TX, LOW);
    digitalWrite(P_FEM1_RX, HIGH);
  }

  const char* getManufacturerName() const override {
    return "LilyGO T-LoRa Dual (custom MeshCore port)";
  }
};
