#include <Arduino.h>
#include "target.h"

TLoraDualBoard board;

static SPIClass spi;
RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, spi);
WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);
SensorManager sensors;

#ifndef LORA_CR
  #define LORA_CR 5
#endif

bool radio_init() {
  fallback_clock.begin();
  rtc_clock.begin(Wire);

  // Radio 2 shares the SPI bus and is NOT used by this variant:
  // deselect it (CS high) and hold it in reset so it stays silent.
  pinMode(P_LORA2_NSS, OUTPUT);
  digitalWrite(P_LORA2_NSS, HIGH);
  pinMode(P_LORA2_RESET, OUTPUT);
  digitalWrite(P_LORA2_RESET, LOW);
  pinMode(P_FEM2_TX, OUTPUT);
  digitalWrite(P_FEM2_TX, LOW);
  // NOTE: radio 2's RX switch line is GPIO 9, a flash pin on the
  // ESP32-PICO-D4. It is deliberately never driven; radio 2 is in reset.

  spi.begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI);
  int status = radio.begin(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR, RADIOLIB_LR11X0_LORA_SYNC_WORD_PRIVATE,
                           LORA_TX_POWER, 16, LR11X0_DIO3_TCXO_VOLTAGE);
  if (status != RADIOLIB_ERR_NONE) {
    Serial.print("ERROR: radio init failed: ");
    Serial.println(status);
    return false;
  }

  radio.setCRC(2);
  radio.explicitHeader();
  // No RadioLib RF-switch table: the AT2401 is driven from ESP32 GPIOs by
  // TLoraDualBoard::onBeforeTransmit / onAfterTransmit.
#ifdef RX_BOOSTED_GAIN
  radio.setRxBoostedGainMode(RX_BOOSTED_GAIN);
#endif

  return true;
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
