#include <Arduino.h>
#include "target.h"

TLoraDualBoard board;

// RTC memory survives warm resets (watchdog/panic/software) — used by the
// board's boot report to name the stage the previous run died in.
static RTC_DATA_ATTR int g_tlora_stage = 0;
static RTC_DATA_ATTR int g_tlora_boots = 0;
int  tlora_prev_stage()      { return g_tlora_stage; }
void tlora_set_stage(int s)  { g_tlora_stage = s; }
int  tlora_boot_count_inc()  { return ++g_tlora_boots; }

// BLE kill-switch state (BOOT-button toggle in TLoraDualBoard): stored in
// NVS so it persists across reboots AND power cycles — a switch should
// stay where it was put (v4 used RTC memory, which cleared on every power
// cycle and made the boot LED report "BLE on" after every recycle).
// Recovery is still always available: hold BOOT 2 s to toggle back.
#include <Preferences.h>
int  tlora_ble_off() {
  Preferences p;
  p.begin("tlora", false);   // read-write: creates the namespace, avoiding a NOT_FOUND error line on first boot
  int v = p.getInt("ble_off", 0);
  p.end();
  return v;
}
void tlora_set_ble_off(int v) {
  Preferences p;
  p.begin("tlora", false);
  p.putInt("ble_off", v);
  p.end();
}

// Active-radio selection (dual-radio build): also NVS-persisted, so the
// chosen antenna (e.g. outdoor) survives reboots and power cycles.
int  tlora_active_radio() {
  Preferences p;
  p.begin("tlora", false);
  int v = p.getInt("radio", 1);
  p.end();
  return v == 2 ? 2 : 1;
}
void tlora_set_active_radio(int v) {
  Preferences p;
  p.begin("tlora", false);
  p.putInt("radio", v == 2 ? 2 : 1);
  p.end();
}

static SPIClass spi;
RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, spi);
RADIO_CLASS radio2 = new Module(P_LORA2_NSS, P_LORA2_DIO_1, P_LORA2_RESET, P_LORA2_BUSY, spi);
WRAPPER_CLASS radio_driver(radio, radio2, board);

// Switch the live radio (called from TLoraDualBoard::handleCommand).
// 0 = switched and persisted, 1 = refused (transmission in flight).
int tlora_switch_radio(int n) {
  if (!radio_driver.useRadio(n)) return 1;
  tlora_set_active_radio(n);
  return 0;
}

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);
SensorManager sensors;

#ifndef LORA_CR
  #define LORA_CR 5
#endif

bool radio_init() {
  fallback_clock.begin();
  rtc_clock.begin(Wire);

  // Radio 2 shares the SPI bus. Its AT2401 TX line starts parked LOW;
  // the RX switch line is GPIO 9, a flash pin on the ESP32-PICO-D4, and
  // is deliberately never driven (the gating bench test proved Radio 2
  // receives at full strength with it floating).
  pinMode(P_FEM2_TX, OUTPUT);
  digitalWrite(P_FEM2_TX, LOW);

  spi.begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI);
  int status = radio.begin(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR, RADIOLIB_LR11X0_LORA_SYNC_WORD_PRIVATE,
                           LORA_TX_POWER, 16, LR11X0_DIO3_TCXO_VOLTAGE);
  if (status != RADIOLIB_ERR_NONE) {
    Serial.print("ERROR: radio init failed: ");
    Serial.println(status);
    return false;
  }

  // MeshCore's CustomLR1121::begin() switches the LR1121 to its internal
  // DC-DC regulator. That mode needs the Semtech reference-design inductor
  // on the DCDC pin; if a board omits it (LDO-designed), the radio's core
  // supply goes unstable under PA load - RX and SPI housekeeping cope, but
  // TX never completes and the chip loses its packet type (startReceive
  // then fails -20 / WRONG_MODEM until power cycle). The RadioLib bench
  // sketches that transmitted fine all evening run in stock LDO mode.
  // Force LDO back on for this board. (Bisect build v6, 2026-11-28.)
  radio.setRegulatorLDO();

  radio.setCRC(2);
  radio.explicitHeader();
  // No RadioLib RF-switch table: the AT2401 is driven from ESP32 GPIOs by
  // TLoraDualBoard::onBeforeTransmit / onAfterTransmit.
#ifdef RX_BOOSTED_GAIN
  radio.setRxBoostedGainMode(RX_BOOSTED_GAIN);
#endif

  // Radio 2: identical configuration (same mesh, second antenna path),
  // including the LDO fix — the DC-DC trap applies to its LR1121 too.
  int status2 = radio2.begin(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR, RADIOLIB_LR11X0_LORA_SYNC_WORD_PRIVATE,
                             LORA_TX_POWER, 16, LR11X0_DIO3_TCXO_VOLTAGE);
  if (status2 != RADIOLIB_ERR_NONE) {
    Serial.print("ERROR: radio2 init failed: ");
    Serial.println(status2);
    return false;
  }
  radio2.setRegulatorLDO();
  radio2.setCRC(2);
  radio2.explicitHeader();
#ifdef RX_BOOSTED_GAIN
  radio2.setRxBoostedGainMode(RX_BOOSTED_GAIN);
#endif

  // Park the radio that is NOT selected; point the wrapper at the
  // selected one before the mesh begins (NVS-persisted selection).
  int active = tlora_active_radio();
  if (active == 2) {
    radio.standby();
    radio_driver.bootSelect(2);
  } else {
    radio2.standby();
  }
  Serial.printf("DEBUG: TLora radios ready, radio %d selected\n", active);

  return true;
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
