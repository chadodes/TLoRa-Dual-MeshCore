/*
  TLoRaDual_SwitchSweep.ino
  -------------------------
  Diagnostic for the LILYGO T-LoRa Dual (T-ELRS) [H757-03, 915 MHz].

  WHY: The dual-radio loopback decoded packets in both directions, but at
  RSSI about -102 dBm with the antennas centimetres apart at 10 dBm TX.
  That is leakage-level, not an antenna path. The AT2401 front-end/switch
  control states are therefore not yet proven. This sketch stops guessing:
  it sweeps ALL 16 combinations of (TX-radio switch state) x (RX-radio
  switch state) in the Radio 1 -> Radio 2 direction and prints the RSSI
  for each combination. The right states will stand out immediately
  (expect roughly -20 to -50 dBm for the correct pairing).

  Switch state encoding per radio, two control lines (TXn, RXn):
    0 = TXn LOW,  RXn LOW     (idle / shutdown)
    1 = TXn LOW,  RXn HIGH    (the state we called "RX" in earlier tests)
    2 = TXn HIGH, RXn LOW     (the state we called "TX" in earlier tests)
    3 = TXn HIGH, RXn HIGH    (both on - some front ends need this)

  Radio 1 -> Radio 2 only. Channel logic should mirror, so one direction
  is enough to learn the truth table for both.

  Radios: 915.0 MHz, 125 kHz BW, SF9, CR 4/7, sync 0x12, 10 dBm, TCXO 1.6 V
  (identical to the passing Stage 1 / loopback tests).

  Arduino IDE: RadioLib, Board = ESP32 Pico Kit, Port = COM4, Upload 460800,
  hold BOOT + power up to upload, power-cycle without BOOT, Monitor 115200.
  The sweep runs once at startup (about a minute), then repeats every 30 s.
*/

#include <RadioLib.h>
#include <SPI.h>

#define LORA_SCK        25
#define LORA_MOSI       32
#define LORA_MISO       33

#define R1_CS           27
#define R1_IRQ          37
#define R1_RST          26
#define R1_BUSY         36

#define R2_CS           13
#define R2_IRQ          34
#define R2_RST          21
#define R2_BUSY         39

#define SW1_RX          10
#define SW1_TX          14
#define SW2_RX           9
#define SW2_TX          15

#define LED_PIN          5

SPIClass radioSPI(VSPI);
LR1121 radio1 = new Module(R1_CS, R1_IRQ, R1_RST, R1_BUSY, radioSPI);
LR1121 radio2 = new Module(R2_CS, R2_IRQ, R2_RST, R2_BUSY, radioSPI);

volatile bool rxFlag2 = false;

#if defined(ESP8266) || defined(ESP32)
ICACHE_RAM_ATTR
#endif
void setFlag2(void) { rxFlag2 = true; }

void setSw1(uint8_t state) {
  digitalWrite(SW1_TX, (state & 0x02) ? HIGH : LOW);
  digitalWrite(SW1_RX, (state & 0x01) ? HIGH : LOW);
}
void setSw2(uint8_t state) {
  digitalWrite(SW2_TX, (state & 0x02) ? HIGH : LOW);
  digitalWrite(SW2_RX, (state & 0x01) ? HIGH : LOW);
}

void haltBlink(const char* which, int code) {
  Serial.print(which);
  Serial.print(F(" init failed, code "));
  Serial.println(code);
  while (true) {
    digitalWrite(LED_PIN, !digitalRead(LED_PIN));
    delay(150);
  }
}

void beginRadio(LR1121& radio, const char* name) {
  radio.tcxoVoltage = RadioLibTCXOVoltage_t::Voltage1V6;
  Serial.print(name);
  Serial.print(F(" Initializing ... "));
  ConfigLoRa_t config;
  config.frequency = RADIOLIB_UNIT_MEGA(915);
  int state = radio.begin(config);
  if (state != RADIOLIB_ERR_NONE) haltBlink(name, state);
  Serial.println(F("success!"));
}

void runSweep() {
  Serial.println();
  Serial.println(F("--- AT2401 state sweep: Radio 1 TX -> Radio 2 RX ---"));
  Serial.println(F("TXstate = R1 pins (TX1,RX1), RXstate = R2 pins (TX2,RX2)"));
  Serial.println(F("state bits: 0=(L,L)  1=(L,H)  2=(H,L)  3=(H,H)   [ (TXn,RXn) ]"));

  int bestRssi = -999;
  uint8_t bestTx = 0, bestRx = 0;

  for (uint8_t txState = 0; txState < 4; txState++) {
    for (uint8_t rxState = 0; rxState < 4; rxState++) {
      // Receiver first: set its switch state, start listening
      setSw2(rxState);
      rxFlag2 = false;
      int st = radio2.startReceive();
      if (st != RADIOLIB_ERR_NONE) {
        Serial.print(F("R2 startReceive failed, code "));
        Serial.println(st);
        continue;
      }

      // Transmitter: set its switch state, send one packet
      String msg = "SWEEP TX" + String(txState) + " RX" + String(rxState);
      setSw1(txState);
      digitalWrite(LED_PIN, HIGH);
      st = radio1.transmit(msg);
      digitalWrite(LED_PIN, LOW);
      setSw1(0);
      if (st != RADIOLIB_ERR_NONE) {
        Serial.print(F("R1 TX failed, code "));
        Serial.println(st);
        radio2.standby();
        setSw2(0);
        continue;
      }

      // Wait briefly for the packet
      bool got = false;
      float rssi = 0, snr = 0;
      uint32_t start = millis();
      while (millis() - start < 900) {
        if (rxFlag2) {
          rxFlag2 = false;
          String str;
          int rxState2 = radio2.readData(str);
          if (rxState2 == RADIOLIB_ERR_NONE && str == msg) {
            got = true;
            rssi = radio2.getRSSI();
            snr = radio2.getSNR();
          }
          break;
        }
        delay(5);
      }
      radio2.standby();
      setSw2(0);

      Serial.print(F("TXstate "));
      Serial.print(txState);
      Serial.print(F("  RXstate "));
      Serial.print(rxState);
      Serial.print(F("  ->  "));
      if (got) {
        Serial.print(F("RSSI "));
        Serial.print(rssi);
        Serial.print(F(" dBm  SNR "));
        Serial.print(snr);
        Serial.println(F(" dB"));
        if ((int)rssi > bestRssi) {
          bestRssi = (int)rssi;
          bestTx = txState;
          bestRx = rxState;
        }
      } else {
        Serial.println(F("no packet"));
      }
      delay(120);
    }
  }

  Serial.println(F("--- sweep done ---"));
  if (bestRssi > -999) {
    Serial.print(F("BEST: TXstate "));
    Serial.print(bestTx);
    Serial.print(F("  RXstate "));
    Serial.print(bestRx);
    Serial.print(F("  at RSSI "));
    Serial.print(bestRssi);
    Serial.println(F(" dBm"));
  } else {
    Serial.println(F("BEST: none - no combination received a packet"));
  }
  Serial.println(F("Reminder: earlier tests used TXstate 2 / RXstate 1."));
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println(F("=== T-LoRa Dual - AT2401 switch state sweep ==="));

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  pinMode(SW1_RX, OUTPUT);
  pinMode(SW1_TX, OUTPUT);
  pinMode(SW2_RX, OUTPUT);
  pinMode(SW2_TX, OUTPUT);
  setSw1(0);
  setSw2(0);

  radioSPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, R1_CS);

  beginRadio(radio1, "[LR1121-1]");
  beginRadio(radio2, "[LR1121-2]");

  radio2.setIrqAction(setFlag2);

  runSweep();
}

void loop() {
  delay(30000);
  runSweep();
}
