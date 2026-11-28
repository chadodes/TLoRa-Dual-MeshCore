#pragma once

#include <helpers/radiolib/CustomLR1121Wrapper.h>
#include "TLoraDualBoard.h"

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
class TLoraDualWrapper : public CustomLR1121Wrapper {
  bool _txPending = false;

public:
  TLoraDualWrapper(CustomLR1121& radio, mesh::MainBoard& board)
      : CustomLR1121Wrapper(radio, board) { }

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
