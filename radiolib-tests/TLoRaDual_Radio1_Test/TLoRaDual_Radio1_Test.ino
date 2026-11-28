/*
  TLoRaDual_Radio1_Test.ino
  -------------------------
  Stage 1 kill-or-continue test for the LILYGO T-LoRa Dual (T-ELRS) [H757-03, 915 MHz]
  Board: ONE ESP32-PICO-D4 + TWO LR1121 radios. This test uses RADIO 1 ONLY.
  Radio 2 is held in reset and deselected so it cannot interfere on the shared SPI bus.

  What it does:
    - Brings up LR1121 #1 at 915.0 MHz, 125 kHz BW, SF9, CR 4/7, sync 0x12, 10 dBm
      (RadioLib ConfigLoRa_t defaults, only the frequency is changed)
    - Drives the AT2401 antenna switch from the ESP32 directly in this sketch
      (RadioLib's setRfSwitchPins() is not exposed on the LR1121 class in current
      RadioLib releases, so the sketch switches manually around TX/RX calls):
        RX1 = GPIO 10 (HIGH in receive), TX1 = GPIO 14 (HIGH in transmit), both LOW idle
    - Every cycle: transmits "TLORA-DUAL R1 TEST #n", then listens 4 s and prints
      anything received, with RSSI / SNR
    - Blinks the status LED (GPIO 5) on transmit, double-blink on receive

  SUCCESS LOOKS LIKE (Serial Monitor, 115200):
    [LR1121] Initializing ... success!
    TX #1 ... success
    ...and, with any other LoRa node nearby on 915 / BW125 / SF9 / CR4-7 / sync 0x12,
    a second copy of this sketch (or a compatible RadioLib node) answering back.

  IF begin() HANGS with BUSY stuck HIGH:
    Classic LR1121 TCXO trap. Power-cycle, change TCXO below from Voltage1V6 to
    RadioLibTCXOVoltage_t::Voltage0 (plain XTAL), and reflash. One of the two is right
    for this board; the wrong one hangs, it does not damage anything.

  Arduino IDE setup (Windows PC, COM4 via the CH343 adapter):
    Library:  RadioLib (Library Manager, current version)
    Board:    ESP32 Pico Kit        (Tools > Board > esp32)
    Port:     COM4
    Upload:   No auto-reset reaches the target through the bare adapter.
              Hold BOOT, power the board up, THEN click Upload.
              After flashing, power-cycle WITHOUT BOOT held to run the sketch.
    Monitor:  115200 baud. Power-cycle normally (no BOOT) to start the log.

  Stock firmware backup (already taken and verified, Nov 28 2026):
    tlora-dual-stock.bin, 4,194,304 bytes,
    SHA256 9DF0B878566DF380CB4A9D382408E51D86454633D8A085CC4EAA4341B747DCB4
    Restore at any time with esptool write-flash 0x0 of that file.

  Pin map (LILYGO T-LoRa Dual documentation):
    Shared SPI:  SCK 25, MOSI 32, MISO 33
    Radio 1:     CS 27, DIO9/IRQ 37, RST 26, BUSY 36
    Radio 2:     CS 13, DIO9/IRQ 34, RST 21, BUSY 39   (held OFF in this test)
    AT2401:      TX1 14, RX1 10, TX2 15, RX2 9
    LED:         GPIO 5
    NOTE: RX2 (GPIO 9) is a flash pin on the PICO-D4 and is deliberately NOT touched.
          Radio 2 is in reset, so its switch state does not matter for this test.
*/

#include <RadioLib.h>
#include <SPI.h>

// ---- Pins -------------------------------------------------------------------
#define LORA_SCK        25
#define LORA_MOSI       32
#define LORA_MISO       33

#define R1_CS           27
#define R1_IRQ          37   // DIO9, input-only pin - fine as interrupt
#define R1_RST          26
#define R1_BUSY         36   // input-only pin - fine as BUSY sense

#define R2_CS           13
#define R2_RST          21

#define SW1_RX          10   // AT2401 RX1
#define SW1_TX          14   // AT2401 TX1
#define SW2_TX          15   // AT2401 TX2 - parked LOW (radio 2 off)

#define LED_PIN          5

// ---- Radio ------------------------------------------------------------------
SPIClass radioSPI(VSPI);
LR1121 radio = new Module(R1_CS, R1_IRQ, R1_RST, R1_BUSY, radioSPI);

volatile bool receivedFlag = false;

#if defined(ESP8266) || defined(ESP32)
ICACHE_RAM_ATTR
#endif
void setFlag(void) {
  receivedFlag = true;
}

// ---- AT2401 switch (radio 1 path) --------------------------------------------
void setSwitchIdle(void) {
  digitalWrite(SW1_TX, LOW);
  digitalWrite(SW1_RX, LOW);
}
void setSwitchTX(void) {
  digitalWrite(SW1_RX, LOW);
  digitalWrite(SW1_TX, HIGH);
}
void setSwitchRX(void) {
  digitalWrite(SW1_TX, LOW);
  digitalWrite(SW1_RX, HIGH);
}

// ---- Setup ------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println(F("=== T-LoRa Dual - Radio 1 test ==="));

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  // Radio 2: deselect on SPI and hold in reset so it stays silent
  pinMode(R2_CS, OUTPUT);
  digitalWrite(R2_CS, HIGH);
  pinMode(R2_RST, OUTPUT);
  digitalWrite(R2_RST, LOW);
  pinMode(SW2_TX, OUTPUT);
  digitalWrite(SW2_TX, LOW);

  // Shared SPI bus on the board's pins (CS1 passed here, RadioLib drives it)
  radioSPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, R1_CS);

  // Crystal: try TCXO 1.6 V first. If begin() hangs, use Voltage0 instead (see header).
  radio.tcxoVoltage = RadioLibTCXOVoltage_t::Voltage1V6;

  // AT2401 switch for radio 1: ESP32 GPIOs, driven manually by this sketch
  // (see setSwitchTX / setSwitchRX). Start idle, both lines LOW.
  pinMode(SW1_RX, OUTPUT);
  pinMode(SW1_TX, OUTPUT);
  setSwitchIdle();

  Serial.print(F("[LR1121] BUSY pin before begin (should be 0): "));
  Serial.println(digitalRead(R1_BUSY));

  Serial.print(F("[LR1121] Initializing ... "));
  ConfigLoRa_t config;
  config.frequency = RADIOLIB_UNIT_MEGA(915);
  // bandwidth 125 kHz, SF9, coding rate 4/7, sync 0x12, power 10 dBm, preamble 8
  // are the ConfigLoRa_t defaults - deliberately left untouched for this test.
  int state = radio.begin(config);
  if (state != RADIOLIB_ERR_NONE) {
    Serial.print(F("failed, code "));
    Serial.println(state);
    Serial.println(F("Halt. Note the code, power-cycle, and report back."));
    while (true) {
      digitalWrite(LED_PIN, !digitalRead(LED_PIN));
      delay(150);
    }
  }
  Serial.println(F("success!"));

  radio.setIrqAction(setFlag);
  Serial.println(F("[LR1121] Radio 1 up at 915.0 MHz. Starting TX/RX loop."));
}

// ---- Loop -------------------------------------------------------------------
void loop() {
  static uint32_t counter = 0;
  counter++;

  // Transmit one test packet
  String msg = "TLORA-DUAL R1 TEST #" + String(counter);
  Serial.print(F("TX #"));
  Serial.print(counter);
  Serial.print(F(" ... "));
  digitalWrite(LED_PIN, HIGH);
  setSwitchTX();
  int state = radio.transmit(msg);
  setSwitchIdle();
  digitalWrite(LED_PIN, LOW);
  if (state == RADIOLIB_ERR_NONE) {
    Serial.println(F("success"));
  } else {
    Serial.print(F("failed, code "));
    Serial.println(state);
  }

  // Listen for a reply for 4 seconds
  receivedFlag = false;
  setSwitchRX();
  state = radio.startReceive();
  if (state != RADIOLIB_ERR_NONE) {
    Serial.print(F("startReceive failed, code "));
    Serial.println(state);
    delay(1000);
    return;
  }

  uint32_t start = millis();
  while (millis() - start < 4000) {
    if (receivedFlag) {
      receivedFlag = false;
      String str;
      int rxState = radio.readData(str);
      if (rxState == RADIOLIB_ERR_NONE) {
        Serial.println(F("[LR1121] Received packet!"));
        Serial.print(F("[LR1121] Data:  "));
        Serial.println(str);
        Serial.print(F("[LR1121] RSSI:  "));
        Serial.print(radio.getRSSI());
        Serial.println(F(" dBm"));
        Serial.print(F("[LR1121] SNR:   "));
        Serial.print(radio.getSNR());
        Serial.println(F(" dB"));
        digitalWrite(LED_PIN, HIGH); delay(80);
        digitalWrite(LED_PIN, LOW);  delay(80);
        digitalWrite(LED_PIN, HIGH); delay(80);
        digitalWrite(LED_PIN, LOW);
      } else if (rxState == RADIOLIB_ERR_CRC_MISMATCH) {
        Serial.println(F("[LR1121] Received a packet, but CRC failed"));
      } else {
        Serial.print(F("[LR1121] readData failed, code "));
        Serial.println(rxState);
      }
      break;  // back to the next TX cycle
    }
    delay(10);
  }
}
