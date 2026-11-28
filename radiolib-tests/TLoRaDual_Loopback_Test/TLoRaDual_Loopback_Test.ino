/*
  TLoRaDual_Loopback_Test.ino
  ---------------------------
  Stage 1b for the LILYGO T-LoRa Dual (T-ELRS) [H757-03, 915 MHz]:
  over-the-air loopback BETWEEN THE TWO RADIOS ON THE SAME BOARD.

  Radio 1 transmits -> Radio 2 receives (proves R1 TX path + AT2401 TX1/RX2 routing)
  Radio 2 transmits -> Radio 1 receives (proves R2 TX path + AT2401 TX2/RX1 routing)
  Alternating, with RSSI / SNR printed for every received packet.

  Both radios: 915.0 MHz, 125 kHz BW, SF9, CR 4/7, sync 0x12, 10 dBm
  (RadioLib ConfigLoRa_t defaults, frequency changed only - same as Stage 1 test,
  which passed begin() with TCXO 1.6 V on Radio 1, so both radios use 1.6 V here.)

  SUCCESS LOOKS LIKE (Serial Monitor, 115200):
    [LR1121-1] Initializing ... success!
    [LR1121-2] Initializing ... success!
    R1 -> R2 #1 ... R2 received: 'PING FROM R1 #1'  RSSI -xx dBm  SNR x dB
    R2 -> R1 #1 ... R1 received: 'PONG FROM R2 #1'  RSSI -xx dBm  SNR x dB
    (RSSI will be STRONG - the antennas are centimetres apart. A valid-CRC decode
     at any RSSI is the pass. A separate off-board receiver is the final proof,
     and that comes free at the MeshCore stage.)

  Arduino IDE: RadioLib installed, Board = ESP32 Pico Kit, Port = COM4,
  Upload Speed 460800, hold BOOT + power up to upload, power-cycle without
  BOOT to run, Serial Monitor 115200.

  Pin map (LILYGO T-LoRa Dual documentation):
    Shared SPI:  SCK 25, MOSI 32, MISO 33
    Radio 1:     CS 27, DIO9/IRQ 37, RST 26, BUSY 36
    Radio 2:     CS 13, DIO9/IRQ 34, RST 21, BUSY 39
    AT2401:      TX1 14, RX1 10, TX2 15, RX2 9
    LED:         GPIO 5
    (Stage 1 already proved GPIO 10 works as a plain output on this board
     while running from flash, so GPIO 9 for RX2 is used the same way.)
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
#define SW2_RX           9
#define SW2_TX          15

#define LED_PIN          5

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
void sw1Idle(void) { digitalWrite(SW1_TX, LOW);  digitalWrite(SW1_RX, LOW); }
void sw1TX(void)   { digitalWrite(SW1_RX, LOW);  digitalWrite(SW1_TX, HIGH); }
void sw1RX(void)   { digitalWrite(SW1_TX, LOW);  digitalWrite(SW1_RX, HIGH); }
void sw2Idle(void) { digitalWrite(SW2_TX, LOW);  digitalWrite(SW2_RX, LOW); }
void sw2TX(void)   { digitalWrite(SW2_RX, LOW);  digitalWrite(SW2_TX, HIGH); }
void sw2RX(void)   { digitalWrite(SW2_TX, LOW);  digitalWrite(SW2_RX, HIGH); }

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

int beginRadio(LR1121& radio, const char* name) {
  radio.tcxoVoltage = RadioLibTCXOVoltage_t::Voltage1V6;
  Serial.print(name);
  Serial.print(F(" Initializing ... "));
  ConfigLoRa_t config;
  config.frequency = RADIOLIB_UNIT_MEGA(915);
  int state = radio.begin(config);
  if (state != RADIOLIB_ERR_NONE) {
    haltBlink(name, state);
  }
  Serial.println(F("success!"));
  return state;
}

// Transmit on txRadio while rxRadio is already listening; wait for the packet.
void exchange(LR1121& txRadio, LR1121& rxRadio, volatile bool& rxFlag,
              void (*txSwitch)(void), void (*txIdle)(void),
              String msg, const char* label) {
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
    return;
  }

  uint32_t start = millis();
  while (millis() - start < 2000) {
    if (rxFlag) {
      rxFlag = false;
      String str;
      int rxState = rxRadio.readData(str);
      if (rxState == RADIOLIB_ERR_NONE) {
        Serial.print(F("received: '"));
        Serial.print(str);
        Serial.print(F("'  RSSI "));
        Serial.print(rxRadio.getRSSI());
        Serial.print(F(" dBm  SNR "));
        Serial.print(rxRadio.getSNR());
        Serial.println(F(" dB"));
      } else if (rxState == RADIOLIB_ERR_CRC_MISMATCH) {
        Serial.println(F("packet heard, but CRC failed"));
      } else {
        Serial.print(F("readData failed, code "));
        Serial.println(rxState);
      }
      return;
    }
    delay(5);
  }
  Serial.println(F("NO PACKET received (timeout)"));
}

// ---- Setup --------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println(F("=== T-LoRa Dual - dual-radio loopback test ==="));

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  pinMode(SW1_RX, OUTPUT);
  pinMode(SW1_TX, OUTPUT);
  pinMode(SW2_RX, OUTPUT);
  pinMode(SW2_TX, OUTPUT);
  sw1Idle();
  sw2Idle();

  radioSPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, R1_CS);

  beginRadio(radio1, "[LR1121-1]");
  beginRadio(radio2, "[LR1121-2]");

  radio1.setIrqAction(setFlag1);
  radio2.setIrqAction(setFlag2);

  Serial.println(F("Both radios up at 915.0 MHz. Starting loopback."));
}

// ---- Loop ---------------------------------------------------------------------
void loop() {
  static uint32_t counter = 0;
  counter++;

  // Phase A: Radio 2 listens, Radio 1 transmits
  sw2RX();
  int state = radio2.startReceive();
  if (state != RADIOLIB_ERR_NONE) {
    Serial.print(F("R2 startReceive failed, code "));
    Serial.println(state);
  } else {
    exchange(radio1, radio2, rxFlag2, sw1TX, sw1Idle,
             "PING FROM R1 #" + String(counter), "R1 -> R2");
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
  } else {
    exchange(radio2, radio1, rxFlag1, sw2TX, sw2Idle,
             "PONG FROM R2 #" + String(counter), "R2 -> R1");
  }
  sw1Idle();
  radio1.standby();

  delay(700);
}
