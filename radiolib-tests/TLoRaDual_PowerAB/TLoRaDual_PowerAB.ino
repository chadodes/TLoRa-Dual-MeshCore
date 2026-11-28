/*
  TLoRaDual_PowerAB.ino
  ---------------------
  Diagnostic for the LILYGO T-LoRa Dual (T-ELRS) [H757-03, 915 MHz].

  WHY: The AT2401 switch-state sweep was FLAT - all 16 combinations received
  at RSSI -107..-109 dBm. The switch control lines have no measurable effect
  on the 915 MHz path, so the weak signal is probably not the switch at all.

  Next suspect: WHICH of the LR1121's power amplifiers RadioLib is using.
  At the default 10 dBm, RadioLib selects the LOW-power PA. If this board's
  sub-GHz antenna path is wired to the HIGH-power PA output (common on
  ExpressLRS boards, which transmit at 100 mW and up), the LP output goes
  nowhere and only leakage couples across the board - exactly what we see.

  This sketch A/B tests that in one run, Radio 1 -> Radio 2, switch states
  fixed at the originals (TX = state 2, RX = state 1):
    even packets: setOutputPower(10)        -> LP PA (as in all earlier tests)
    odd  packets: setOutputPower(22, true)  -> HP PA forced, 22 dBm
  If the HP packets land tens of dB stronger, the PA path was the problem.

  Radios: 915.0 MHz, 125 kHz BW, SF9, CR 4/7, sync 0x12, TCXO 1.6 V.
  KEEP BOTH ANTENNAS CONNECTED - 22 dBm into a missing antenna is how
  front ends get hurt. Short test packets only, as before.

  Arduino IDE: RadioLib, Board = ESP32 Pico Kit, Port = COM4, Upload 460800,
  hold BOOT + power up to upload, power-cycle without BOOT, Monitor 115200.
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

// Original states from the Stage 1 / loopback tests
void sw1TX(void)   { digitalWrite(SW1_RX, LOW);  digitalWrite(SW1_TX, HIGH); }
void sw1Idle(void) { digitalWrite(SW1_TX, LOW);  digitalWrite(SW1_RX, LOW); }
void sw2RX(void)   { digitalWrite(SW2_TX, LOW);  digitalWrite(SW2_RX, HIGH); }
void sw2Idle(void) { digitalWrite(SW2_TX, LOW);  digitalWrite(SW2_RX, LOW); }

void haltBlink(const char* which, int code) {
  Serial.print(which);
  Serial.print(F(" failed, code "));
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

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println(F("=== T-LoRa Dual - PA A/B test (LP 10 dBm vs HP 22 dBm) ==="));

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

  radio2.setIrqAction(setFlag2);
  Serial.println(F("Starting A/B loop. Even = LP 10 dBm, odd = HP 22 dBm."));
}

void loop() {
  static uint32_t counter = 0;
  counter++;
  bool hp = (counter % 2) == 1;

  // Set Radio 1's PA for this packet
  int state;
  if (hp) {
    state = radio1.setOutputPower(22, true);   // force high-power PA
  } else {
    state = radio1.setOutputPower(10);         // default low-power PA
  }
  if (state != RADIOLIB_ERR_NONE) {
    Serial.print(F("setOutputPower failed, code "));
    Serial.println(state);
    delay(1000);
    return;
  }

  // Radio 2 listens
  sw2RX();
  rxFlag2 = false;
  state = radio2.startReceive();
  if (state != RADIOLIB_ERR_NONE) {
    Serial.print(F("R2 startReceive failed, code "));
    Serial.println(state);
    delay(1000);
    return;
  }

  // Radio 1 transmits
  String msg = String(hp ? "HP22 #" : "LP10 #") + String(counter);
  Serial.print(msg);
  Serial.print(F("  ->  "));
  sw1TX();
  digitalWrite(LED_PIN, HIGH);
  state = radio1.transmit(msg);
  digitalWrite(LED_PIN, LOW);
  sw1Idle();
  if (state != RADIOLIB_ERR_NONE) {
    Serial.print(F("TX failed, code "));
    Serial.println(state);
    radio2.standby();
    sw2Idle();
    delay(500);
    return;
  }

  uint32_t start = millis();
  bool done = false;
  while (millis() - start < 1500) {
    if (rxFlag2) {
      rxFlag2 = false;
      String str;
      int rxState = radio2.readData(str);
      if (rxState == RADIOLIB_ERR_NONE) {
        Serial.print(F("RSSI "));
        Serial.print(radio2.getRSSI());
        Serial.print(F(" dBm  SNR "));
        Serial.print(radio2.getSNR());
        Serial.println(F(" dB"));
      } else if (rxState == RADIOLIB_ERR_CRC_MISMATCH) {
        Serial.println(F("packet heard, CRC failed"));
      } else {
        Serial.print(F("readData failed, code "));
        Serial.println(rxState);
      }
      done = true;
      break;
    }
    delay(5);
  }
  if (!done) Serial.println(F("no packet"));

  radio2.standby();
  sw2Idle();
  delay(600);
}
