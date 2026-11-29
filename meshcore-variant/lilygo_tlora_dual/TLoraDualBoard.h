#pragma once

#include <Arduino.h>
#include <esp32-hal-rgb-led.h>
#include <esp_system.h>
#include <helpers/ESP32Board.h>

// LILYGO T-LoRa Dual (T-ELRS) — custom MeshCore port, dual radio.
//
// The board's AT2401 front-end switches are driven from ESP32 GPIOs
// (not from radio DIO pins), so they are switched here in the board hooks
// that MeshCore already calls around every transmission:
//   radio 1:  resting RX1 (GPIO 10) HIGH / TX1 (GPIO 14) LOW;
//             transmitting TX1 HIGH / RX1 LOW
//   radio 2:  TX2 (GPIO 15) HIGH only while transmitting. Its RX line is
//             GPIO 9 — an ESP32-PICO-D4 flash pin — and is NEVER driven;
//             the gating bench test (2026-11-28) proved Radio 2 receives
//             at full strength with that line floating.
// These are the states proven on the bench 2026-11-28 with the high-power PA
// forced (HP 22 dBm -> RSSI -43 dBm / SNR +12 across the bench loopback).
// The active radio is chosen with the `radio 1` / `radio 2` CLI commands
// (see handleCommand below) and persists in NVS across reboots.
#ifndef P_FEM1_TX
  #define P_FEM1_TX 14
#endif
#ifndef P_FEM1_RX
  #define P_FEM1_RX 10
#endif
#ifndef P_FEM2_TX
  #define P_FEM2_TX 15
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
int  tlora_ble_off();
void tlora_set_ble_off(int v);
int  tlora_active_radio();          // NVS-persisted selection, 1 or 2
int  tlora_switch_radio(int n);     // 0 = switched, 1 = busy (TX in flight)

#ifdef BLE_PIN_CODE
  #include <BLEDevice.h>
#endif
#ifdef ENABLE_WIFI_INTERFACE
  #include <WiFi.h>
#endif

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
  // BLE kill-switch (companion builds only): BOOT button = GPIO 0.
  bool _bleOff = false;
  bool _bleKilled = false;
  bool _wifiPsOff = false;
  bool _wifiKilled = false;
  int _activeRadio = 1;
  uint32_t _btnDownAt = 0;
  uint8_t _bootR = 0, _bootG = 0, _bootB = 110;   // boot blink colour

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
    _activeRadio = tlora_active_radio();
    pinMode(P_FEM1_TX, OUTPUT);
    pinMode(P_FEM1_RX, OUTPUT);
    pinMode(P_FEM2_TX, OUTPUT);
    digitalWrite(P_FEM1_TX, LOW);
    digitalWrite(P_FEM2_TX, LOW);
    // resting state = receive, on whichever radio is selected
    digitalWrite(P_FEM1_RX, _activeRadio == 1 ? HIGH : LOW);
    _ledBootAt = millis();
    _ledMode = LED_BOOT;
#ifdef BLE_PIN_CODE
    _bleOff = tlora_ble_off() != 0;
    pinMode(0, INPUT_PULLUP);        // BOOT button (GPIO 0): BLE kill-switch
    if (_bleOff) { _bootR = 110; _bootG = 0; _bootB = 110; }  // magenta = BLE off
#else
    _bleOff = true; _bleKilled = true;   // no BLE compiled: BT is gone by definition
#endif
    ledWriteNow(_bootR, _bootG, _bootB);   // blue (BLE on) / magenta (BLE off)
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
#ifdef ENABLE_WIFI_INTERFACE
    // Keep the Wi-Fi radio fully awake while associated. The Arduino
    // default (modem sleep) made the companion-over-Wi-Fi path stall in
    // bursts (app commands timing out, replies arriving ~30 s late in a
    // bunch, one AUTH_EXPIRE drop) on Chad's UniFi network: the AP
    // buffers traffic for the sleeping station and expires it. Mains/
    // bench powered, so the extra draw is acceptable. Re-applied after
    // every reconnect.
    //
    // HARD GATE — only when Bluetooth is fully OFF (_bleOff && _bleKilled):
    // Wi-Fi/BT coexistence REQUIRES modem sleep while BT is enabled, and
    // the request is fatal, not merely refused: in v5 the ungated call
    // aborted inside the Wi-Fi driver task itself (pm_set_sleep_type <-
    // wifi_set_ps_process <- ppTask; "Should enable WiFi modem sleep
    // when both WiFi and Bluetooth are enabled") and boot-looped the
    // node. With BLE killed via the BOOT toggle, the request is legal.
    // The BOOT toggle selects a TRANSPORT MODE; the two 2.4 GHz radios
    // (Wi-Fi and Bluetooth share one RF front-end on ESP32) are mutually
    // exclusive, because every dual-radio coexistence behaviour tonight
    // traced back to them sharing: the SMP pairing panic, the forced
    // modem-sleep stalls, the AUTH_EXPIRE drop.
    //   Wi-Fi mode (_bleOff):     BLE deinitialized (below), Wi-Fi awake.
    //   Bluetooth mode (!_bleOff): Wi-Fi radio switched fully OFF here,
    //     on the first loop pass — main.cpp called WiFi.begin() during
    //     setup, but association takes seconds, so the radio never joins
    //     the network. main.cpp's reconnect retries then no-op forever:
    //     WiFiSTAClass::reconnect() returns immediately when the mode
    //     has no STA bit (verified in the framework source).
    if (!_bleOff) {
      if (!_wifiKilled) {
        _wifiKilled = true;
        WiFi.mode(WIFI_OFF);
        Serial.println("DEBUG: TLora WiFi disabled in Bluetooth mode (mutually exclusive transports)");
      }
    } else if (WiFi.status() == WL_CONNECTED) {
      if (!_wifiPsOff && _bleKilled) {
        WiFi.setSleep(false);
        _wifiPsOff = true;
        Serial.println("DEBUG: TLora WiFi modem sleep OFF (BLE off, legal)");
      }
    } else {
      _wifiPsOff = false;
    }
#endif
#ifdef BLE_PIN_CODE
    // BLE kill-switch: if the flag is set, tear the BT stack down on the
    // first loop pass (main.cpp begins BLE during setup, before loop()
    // runs; this lands within milliseconds, before anything can pair).
    // Removes the Bluedroid SMP pairing-crash class entirely and frees
    // its heap for the rest of the run.
    if (_bleOff && !_bleKilled) {
      _bleKilled = true;
      BLEDevice::deinit(true);
      Serial.println("DEBUG: TLora BLE killed by kill-switch (BOOT toggle or power state)");
    }
    // BOOT button: a 2-second hold toggles BLE and reboots into the new
    // state. Feedback: magenta flashes = BLE going off, cyan = coming on.
    if (digitalRead(0) == LOW) {
      if (_btnDownAt == 0) _btnDownAt = now;
      if (now - _btnDownAt >= 2000) {
        bool off = !_bleOff;
        tlora_set_ble_off(off ? 1 : 0);
        Serial.printf("DEBUG: TLora BOOT held: transport -> %s, rebooting\n", off ? "WIFI (BLE off)" : "BLUETOOTH (WiFi off)");
        for (int i = 0; i < 2; i++) {
          if (off) ledWriteNow(110, 0, 110); else ledWriteNow(0, 110, 110);
          delay(180);
          ledWriteNow(0, 0, 0);
          delay(120);
        }
        delay(100);
        esp_restart();
      }
    } else {
      _btnDownAt = 0;
    }
#endif
    if (now - _ledLastTick < 25) return;   // cap LED updates at ~40 fps
    _ledLastTick = now;
    switch (_ledMode) {
      case LED_BOOT: {
        uint32_t el = now - _ledBootAt;
        if (el >= 1500) { _ledMode = LED_IDLE; break; }
        if (((el / 250) % 2) == 0) ledWrite(_bootR, _bootG, _bootB); else ledWrite(0, 0, 0);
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
          // settled: one 200 ms blink per minute at the breathing peak
          // level (40, pre-dimming), dark the rest of the minute. White
          // on radio 1, amber on radio 2 — a glance tells you which
          // antenna is live.
          if ((up % 60000) < 200) {
            if (_activeRadio == 2) ledWrite(40, 24, 0); else ledWrite(40, 40, 40);
          } else ledWrite(0, 0, 0);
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
    if (_activeRadio == 2) {
      digitalWrite(P_FEM2_TX, HIGH);   // RX2 line (GPIO 9) never driven
    } else {
      digitalWrite(P_FEM1_RX, LOW);
      digitalWrite(P_FEM1_TX, HIGH);
    }
    _ledMode = LED_TX;
    ledWriteNow(130, 0, 0);
  }

  void onAfterTransmit() override {
    tlora_set_stage(4);
    if (_activeRadio == 2) {
      digitalWrite(P_FEM2_TX, LOW);
    } else {
      digitalWrite(P_FEM1_TX, LOW);
      digitalWrite(P_FEM1_RX, HIGH);
    }
    if (_ledMode == LED_TX) _ledMode = LED_IDLE;
  }

  // Variant CLI hook — MeshCore calls this BEFORE its built-in commands,
  // from the companion app's command console, the serial CLI, and
  // mesh-received command data alike.
  //   radio 1 | radio 2   switch the live radio (indoor/outdoor antenna)
  //   get radio | radio   report which radio is active
  bool handleCommand(const char* command, uint32_t sender_timestamp, char* reply) override {
    (void)sender_timestamp;
    if (strcmp(command, "get radio") == 0 || strcmp(command, "radio") == 0) {
      sprintf(reply, "> radio %d active", _activeRadio);
      return true;
    }
    if (strcmp(command, "radio 1") == 0 || strcmp(command, "radio 2") == 0) {
      int n = command[6] - '0';
      if (n == _activeRadio) {
        sprintf(reply, "> radio %d already active", n);
        return true;
      }
      if (tlora_switch_radio(n) != 0) {
        strcpy(reply, "Error, radio busy (TX in progress) - try again");
        return true;
      }
      _activeRadio = n;
      // FEM resting state follows the newly selected radio.
      digitalWrite(P_FEM1_TX, LOW);
      digitalWrite(P_FEM2_TX, LOW);
      digitalWrite(P_FEM1_RX, n == 1 ? HIGH : LOW);
      // LED feedback: two blinks — white = radio 1, amber = radio 2.
      for (int i = 0; i < 2; i++) {
        if (n == 2) ledWriteNow(120, 70, 0); else ledWriteNow(90, 90, 90);
        delay(160);
        ledWriteNow(0, 0, 0);
        delay(110);
      }
      _ledMode = LED_IDLE;
      Serial.printf("DEBUG: TLora radio switch -> radio %d active\n", n);
      sprintf(reply, "> radio %d active", n);
      return true;
    }
    return false;
  }

  const char* getManufacturerName() const override {
    return "LilyGO T-LoRa Dual (custom MeshCore port)";
  }
};
