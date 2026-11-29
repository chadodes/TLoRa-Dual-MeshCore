/*
  TLoRaDual_Radio2_HP_Test.ino
  ----------------------------
  Gating test for the MeshCore dual-radio build (2026-11-28):
  can Radio 2 work as a FULL MeshCore radio at high power, under the
  exact constraints the firmware will live with?

  Two things the earlier Stage-1 loopback did NOT prove:
    1. It ran at 10 dBm (low-power PA). This test forces the HIGH-power
       PA on BOTH radios: setOutputPower(22, true).
    2. It drove GPIO 9 (the AT2401 RX2 switch line). GPIO 9 is an
       ESP32-PICO-D4 FLASH pin, and the MeshCore firmware deliberately
       NEVER drives it. So in this test GPIO 9 is not even pinMode'd:
       Radio 2 must receive with its FEM RX line left floating, exactly
       as it will in the real firmware. Radio 1's lines (TX1=14, RX1=10)
       are driven normally; Radio 2's TX line (TX2=15) is driven.

  Method: 20 alternating over-the-air exchanges between the two radios
  on the same board, per-direction statistics, then a summary with a
  symmetry verdict. If Radio 2's receive path is crippled by the
  undriven FEM line, the R1 -> R2 direction will show it (misses, CRC
  failures, or far weaker RSSI than the R2 -> R1 direction).

  SUCCESS LOOKS LIKE (Serial Monitor, 115200):
    [LR1121-1] Initializing ... success!
    [LR1121-2] Initializing ... success!
    R1 -> R2 #1 ... received: 'PING FROM R1 #1'  RSSI -xx dBm  SNR x dB
    R2 -> R1 #1 ... received: 'PONG FROM R2 #1'  RSSI -xx dBm  SNR x dB
    ... x20 ...
    ===== SUMMARY =====
    R1 -> R2: 20/20 ok, avg RSSI -xx dBm, avg SNR x dB
    R2 -> R1: 20/20 ok, avg RSSI -xx dBm, avg SNR x dB
    VERDICT: SYMMETRIC - Radio 2 is a full citizen

  BOTH ANTENNAS MUST BE ATTACHED - both radios transmit at 22 dBm.

  Arduino IDE: RadioLib installed, Board = ESP32 Pico Kit, Port = COM4,
  Upload Speed 460800, hold BOOT + power up to upload, power-cycle
  without BOOT to run, Serial Monitor 115200.

  Pin map (LILYGO T-LoRa Dual documentation):
    Shared SPI:  SCK 25, MOSI 32, MISO 33
    Radio 1:     CS 27, DIO9/IRQ 37, RST 26, BUSY 36
    Radio 2:     CS 13, DIO9/IRQ 34, RST 21, BUSY 39
    AT2401:      TX1 14, RX1 10, TX2 15, RX2 9 (RX2 NEVER DRIVEN HERE)
*/

#include <RadioLib.h>
#include <SPI.h>

// ---- Pins -------------------------------------------------------------------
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
#define SW2_TX          15
// SW2_RX is GPIO 9 - a flash pin. Deliberately absent: never configured.

#define LED_PIN          5

#define ROUNDS          20
#define TX_DBM          22

// ---- Radios (one shared SPI bus, separate chip selects) ----------------------
SPIClass radioSPI(VSPI);
LR1121 radio1 = new Module(R1_CS, R1_IRQ, R1_RST, R1_BUSY, radioSPI);
LR1121 radio2 = new Module(R2_CS, R2_IRQ, R2_RST, R2_BUSY, radioSPI);

volatile bool rxFlag1 = false;
volatile bool rxFlag2 = false;

#if defined(ESP8266) || defined(ESP32)
ICACHE_RAM_ATTR
#endif
void setFlag1(void) { rxFlag1 = true; }

#if defined(ESP8266) || defined(ESP32)
ICACHE_RAM_ATTR
#endif
void setFlag2(void) { rxFlag2 = true; }

// ---- AT2401 switch helpers ----------------------------------------------------
// Radio 1: both lines driven, as in all earlier tests.
void sw1Idle(void) { digitalWrite(SW1_TX, LOW);  digitalWrite(SW1_RX, LOW); }
void sw1TX(void)   { digitalWrite(SW1_RX, LOW);  digitalWrite(SW1_TX, HIGH); }
void sw1RX(void)   { digitalWrite(SW1_TX, LOW);  digitalWrite(SW1_RX, HIGH); }
// Radio 2: TX line only. The RX line (GPIO 9) is never touched - that is
// the whole point of this test.
void sw2Idle(void) { digitalWrite(SW2_TX, LOW); }
void sw2TX(void)   { digitalWrite(SW2_TX, HIGH); }
void sw2RX(void)   { /* nothing to drive: FEM RX2 line floats */ }
void swNone(void)  { }

void haltBlink(const char* which, int code) {
  Serial.print(which);
  Serial.print(F(" failed, code "));
  Serial.println(code);
  Serial.println(F("Halt. Note which radio and the code, power-cycle, report back."));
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
  if (state != RADIOLIB_ERR_NONE) {
    haltBlink(name, state);
  }
  state = radio.setOutputPower(TX_DBM, true);   // force HIGH-power PA
  if (state != RADIOLIB_ERR_NONE) {
    haltBlink(name, state);
  }
  Serial.println(F("success! (HP PA, 22 dBm)"));
}

// ---- Per-direction statistics ---------------------------------------------------
struct DirStats {
  int ok = 0;
  int crcFail = 0;
  int timeout = 0;
  float rssiSum = 0;
  float snrSum = 0;
};
DirStats d12, d21;   // d12: R1 TX -> R2 RX ; d21: R2 TX -> R1 RX

// Transmit on txRadio while rxRadio is already listening; record the result.
void exchange(LR1121& txRadio, LR1121& rxRadio, volatile bool& rxFlag,
              void (*txSwitch)(void), void (*txIdle)(void),
              String msg, const char* label, DirStats& st) {
  Serial.print(label);
  Serial.print(F(" ... "));
  rxFlag = false;
  digitalWrite(LED_PIN, HIGH);
  txSwitch();
  int state = txRadio.transmit(msg);
  txIdle();
  digitalWrite(LED_PIN, LOW);
  if (state != RADIOLIB_ERR_NONE) {
    Serial.print(F("TX failed, code "));
    Serial.println(state);
    st.timeout++;   // count with the misses; the label says TX failed
    return;
  }

  uint32_t start = millis();
  while (millis() - start < 2000) {
    if (rxFlag) {
      rxFlag = false;
      String str;
      int rxState = rxRadio.readData(str);
      if (rxState == RADIOLIB_ERR_NONE) {
        float rssi = rxRadio.getRSSI();
        float snr = rxRadio.getSNR();
        st.ok++;
        st.rssiSum += rssi;
        st.snrSum += snr;
        Serial.print(F("received: '"));
        Serial.print(str);
        Serial.print(F("'  RSSI "));
        Serial.print(rssi);
        Serial.print(F(" dBm  SNR "));
        Serial.print(snr);
        Serial.println(F(" dB"));
      } else if (rxState == RADIOLIB_ERR_CRC_MISMATCH) {
        st.crcFail++;
        Serial.println(F("packet heard, but CRC failed"));
      } else {
        st.timeout++;
        Serial.print(F("readData failed, code "));
        Serial.println(rxState);
      }
      return;
    }
    delay(5);
  }
  st.timeout++;
  Serial.println(F("NO PACKET received (timeout)"));
}

void printSummary() {
  Serial.println();
  Serial.println(F("===== SUMMARY ====="));
  auto report = [](const char* label, DirStats& st) {
    Serial.print(label);
    Serial.print(F(": "));
    Serial.print(st.ok);
    Serial.print(F("/"));
    Serial.print(ROUNDS);
    Serial.print(F(" ok, "));
    Serial.print(st.crcFail);
    Serial.print(F(" CRC fail, "));
    Serial.print(st.timeout);
    Serial.print(F(" missed"));
    if (st.ok > 0) {
      Serial.print(F(", avg RSSI "));
      Serial.print(st.rssiSum / st.ok, 1);
      Serial.print(F(" dBm, avg SNR "));
      Serial.print(st.snrSum / st.ok, 1);
      Serial.print(F(" dB"));
    }
    Serial.println();
  };
  report("R1 -> R2", d12);
  report("R2 -> R1", d21);

  Serial.print(F("VERDICT: "));
  if (d12.ok < ROUNDS / 2 && d21.ok >= ROUNDS / 2) {
    Serial.println(F("R2 RECEIVE PATH FAILS without GPIO 9 driven - the FEM RX2 line matters. Radio 2 cannot be a full MeshCore radio as-is."));
  } else if (d21.ok < ROUNDS / 2 && d12.ok >= ROUNDS / 2) {
    Serial.println(F("R2 TRANSMIT PATH FAILS at HP power - investigate before any dual-radio build."));
  } else if (d12.ok >= ROUNDS / 2 && d21.ok >= ROUNDS / 2) {
    float rssi12 = d12.ok ? d12.rssiSum / d12.ok : 0;
    float rssi21 = d21.ok ? d21.rssiSum / d21.ok : 0;
    if (d12.ok > 0 && d21.ok > 0 && (rssi21 - rssi12) > 15.0f) {
      Serial.println(F("BOTH WORK, but R2's receive path is >15 dB weaker - the floating FEM RX2 line costs real sensitivity. Usable, degraded."));
    } else {
      Serial.println(F("SYMMETRIC - Radio 2 is a full citizen at HP power with GPIO 9 untouched. Dual-radio MeshCore build is a go."));
    }
  } else {
    Serial.println(F("BOTH DIRECTIONS FAIL - something more basic is wrong; report the full log."));
  }
  Serial.println(F("Test complete. Power-cycle to re-run."));
}

// ---- Setup --------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println(F("=== T-LoRa Dual - Radio 2 HP gating test ==="));
  Serial.println(F("HP PA forced on both radios; GPIO 9 (RX2) NOT driven."));

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  pinMode(SW1_RX, OUTPUT);
  pinMode(SW1_TX, OUTPUT);
  pinMode(SW2_TX, OUTPUT);
  // NOTE: no pinMode for GPIO 9 anywhere in this sketch, on purpose.
  sw1Idle();
  sw2Idle();

  radioSPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, R1_CS);

  beginRadio(radio1, "[LR1121-1]");
  beginRadio(radio2, "[LR1121-2]");

  radio1.setIrqAction(setFlag1);
  radio2.setIrqAction(setFlag2);

  Serial.println(F("Both radios up at 915.0 MHz, 22 dBm HP. Starting 20 rounds."));
}

// ---- Loop ---------------------------------------------------------------------
void loop() {
  static uint32_t counter = 0;
  counter++;

  if (counter > ROUNDS) {
    // Test finished: idle blink, summary stays on screen.
    digitalWrite(LED_PIN, !digitalRead(LED_PIN));
    delay(600);
    return;
  }

  // Phase A: Radio 2 listens (FEM RX line floating), Radio 1 transmits
  sw2RX();
  int state = radio2.startReceive();
  if (state != RADIOLIB_ERR_NONE) {
    Serial.print(F("R2 startReceive failed, code "));
    Serial.println(state);
    d12.timeout++;
  } else {
    exchange(radio1, radio2, rxFlag2, sw1TX, sw1Idle,
             "PING FROM R1 #" + String(counter), "R1 -> R2", d12);
  }
  sw2Idle();
  radio2.standby();

  delay(300);

  // Phase B: Radio 1 listens, Radio 2 transmits
  sw1RX();
  state = radio1.startReceive();
  if (state != RADIOLIB_ERR_NONE) {
    Serial.print(F("R1 startReceive failed, code "));
    Serial.println(state);
    d21.timeout++;
  } else {
    exchange(radio2, radio1, rxFlag1, sw2TX, sw2Idle,
             "PONG FROM R2 #" + String(counter), "R2 -> R1", d21);
  }
  sw1Idle();
  radio1.standby();

  if (counter == ROUNDS) {
    printSummary();
  }

  delay(700);
}
