#pragma once

#include <helpers/radiolib/CustomLR1121Wrapper.h>
#include "TLoraDualBoard.h"

#ifndef LORA_CR
  #define LORA_CR 5   // same default as target.cpp (not a build flag)
#endif

// LILYGO T-LoRa Dual — companion/repeater radio wrapper.
//
// Why this exists (bench evidence, 2026-11-28):
// MeshCore's RadioLibWrapper detects TX completion ONLY via the DIO9 pin
// interrupt (the setFlag ISR). On this board that signal does not reliably
// reach the wrapper: a MeshCore transmit starts, the Dispatcher waits,
// reports "outbound packed send timed out!", and the LR1121 is left wedged
// (every startReceive() then fails with -20 / ERR_WRONG_MODEM). The same
// radio transmitted fine all evening under RadioLib's BLOCKING transmit(),
// which polls the IRQ status over SPI instead of trusting the pin, and
// MeshCore reception worked too — the RX path has an SPI-polling fallback
// (isReceivingPacket) that the TX-completion path lacks.
//
// Fix: keep the stock behaviour, but if the pin flag has not arrived, poll
// the radio's IRQ status register over SPI for the TX_DONE bit (the radio
// sets it regardless of DIO routing) and report completion from that.
// If the radio itself never finishes a TX, this changes nothing and the
// timeout still fires — which is itself diagnostic.
//
// Dual-radio support (2026-11-28, Chad's indoor/outdoor antenna idea):
// the board has TWO LR1121s on one SPI bus. RadioLibWrapper holds the
// radio as a pointer (_radio) and every LR1121 override in
// CustomLR1121Wrapper casts that pointer on the fly, so switching radios
// is: park the current chip in standby, repoint _radio, re-apply the
// remembered LoRa params, re-run begin() (re-registers the IRQ action on
// the new chip) and startRecv(). The gating bench test
// (TLoRaDual_Radio2_HP_Test) proved Radio 2 works at 22 dBm HP with its
// AT2401 RX line (GPIO 9, a flash pin) never driven: R1 -> R2 was the
// STRONGER direction (avg RSSI ~-34 vs ~-38 dBm, SNR 12-14 both ways).
// Known limitation: runtime TX-power changes are not intercepted
// (RadioLibWrapper::setTxPower is not virtual), so a switch re-applies
// the compile-time LORA_TX_POWER. The default build runs 22 dBm anyway.
class TLoraDualWrapper : public CustomLR1121Wrapper {
  bool _txPending = false;
  CustomLR1121* _radio1;
  CustomLR1121* _radio2;
  int _active = 1;
  // Remembered LoRa params (setParams below), re-applied on a switch so
  // the newly selected radio runs the identical configuration even if
  // the params were changed at runtime while the other radio was live.
  float _freq = LORA_FREQ;
  float _bw = LORA_BW;
  uint8_t _sf = LORA_SF;
  uint8_t _cr = LORA_CR;

public:
  TLoraDualWrapper(CustomLR1121& radio1, CustomLR1121& radio2, mesh::MainBoard& board)
      : CustomLR1121Wrapper(radio1, board), _radio1(&radio1), _radio2(&radio2) { }

  int activeRadio() const { return _active; }

  // Boot-time selection (called from radio_init, before the mesh begins):
  // just repoint; begin()/startRecv() happen later on the chosen radio.
  void bootSelect(int n) {
    _active = (n == 2) ? 2 : 1;
    _radio = (_active == 2) ? (PhysicalLayer*)_radio2 : (PhysicalLayer*)_radio1;
  }

  // Runtime switch. Refuses while a transmission is in flight.
  bool useRadio(int n) {
    n = (n == 2) ? 2 : 1;
    if (n == _active) return true;
    if (_txPending) return false;
    _radio->standby();                       // park the current radio
    _active = n;
    _radio = (n == 2) ? (PhysicalLayer*)_radio2 : (PhysicalLayer*)_radio1;
    CustomLR1121Wrapper::setParams(_freq, _bw, _sf, _cr);
    setTxPower(LORA_TX_POWER);
    begin();                                 // IRQ action onto the new radio
    startRecv();                             // resume listening immediately
    return true;
  }

  void setParams(float freq, float bw, uint8_t sf, uint8_t cr) override {
    _freq = freq; _bw = bw; _sf = sf; _cr = cr;
    CustomLR1121Wrapper::setParams(freq, bw, sf, cr);
  }

  bool startSendRaw(const uint8_t* bytes, int len) override {
    bool ok = CustomLR1121Wrapper::startSendRaw(bytes, len);
    _txPending = ok;
    return ok;
  }

  bool isSendComplete() override {
    if (CustomLR1121Wrapper::isSendComplete()) {
      _txPending = false;
      return true;
    }
    if (_txPending) {
      uint32_t irq = ((CustomLR1121*)_radio)->getIrqStatus();
      if (irq & RADIOLIB_LR11X0_IRQ_TX_DONE) {
        _txPending = false;
        return true;   // Dispatcher now calls onSendFinished() as usual
      }
    }
    return false;
  }

  void onSendFinished() override {
    _txPending = false;
    CustomLR1121Wrapper::onSendFinished();
  }

  int recvRaw(uint8_t* bytes, int sz) override {
    int len = CustomLR1121Wrapper::recvRaw(bytes, sz);
    if (len > 0) ((TLoraDualBoard*)_board)->noteRx();   // green LED flash
    return len;
  }
};
