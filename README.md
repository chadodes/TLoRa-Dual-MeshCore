# TLoRa-Dual-MeshCore

**MeshCore for the LilyGO T-LoRa Dual** — repeater and companion firmware
for a board that was never meant to run it.

The **LILYGO T-LoRa Dual (T-ELRS)** is an ExpressLRS drone RC board
(Gemini / True Diversity) that LilyGO never targeted at Meshtastic or
MeshCore. This repo contains a working **MeshCore port** — repeater and
companion (BLE and Wi-Fi) firmware, plus a MeshToys companion build —
the RadioLib test sketches that proved the hardware out, and the bench
notes behind every non-obvious setting. Everything below was measured
on the actual board, not assumed from datasheets.

> **Meshtastic version of this project:**
> https://github.com/chadodes/TLoRa-Dual-Meshtastic

**Web flasher** (flash from the browser, no toolchain):
https://chadodes.github.io/TLoRa-Dual-MeshCore/

## Screenshots

The [Repeater + Companion toy](meshcore-variant/lilygo_tlora_dual_rc/README.md)
— two MeshCore nodes on one board, repeater on Radio 1 and a Wi-Fi
companion on Radio 2:

[![Repeater + Companion dashboard — both radio cards](meshcore-variant/lilygo_tlora_dual_rc/docs/images/both-radios-status.png)](meshcore-variant/lilygo_tlora_dual_rc/README.md)

[![MeshToys marketplace in the dashboard — switch firmware on-device](meshcore-variant/lilygo_tlora_dual_rc/docs/images/marketplace.png)](meshcore-variant/lilygo_tlora_dual_rc/README.md)

More variants: the [MeshCore Companion toy](meshcore-variant/lilygo_tlora_dual_toy/README.md)
(stock companion over Wi-Fi TCP 5000 with the radio 1/2 antenna switcher)
and the base [lilygo_tlora_dual](meshcore-variant/lilygo_tlora_dual/) port.
All of them are also in the [MeshToys catalog](https://github.com/chadodes/MeshToys)
alongside the Meshtastic/MeshCore relay stations and scanners.

## The board

![T-LoRa Dual — front and back](images/tlora-dual-front-back.jpg)

![T-LoRa Dual pinout](images/tlora-dual-pinout.jpg)

**Get the board:** [T-LoRa Dual at LilyGO](https://www.lilygo.cc/3cbm9h) — *affiliate link: buying through it supports this project at no extra cost to you.* Images: LilyGO.

**Board docs:** [LilyGO T-LoRa Dual wiki](https://wiki.lilygo.cc/products/t-lora-series/t-lora-dual/) — official pinout, specs, and schematic.

| | |
|---|---|
| Board | LILYGO T-LoRa Dual (T-ELRS), variant **915 MHz [H757-03]** (order LILYGO-95460) |
| MCU | **One** ESP32-PICO-D4 (rev v1.1), 4 MB embedded flash, Wi-Fi + BT 4.2/BLE |
| Radios | **Two** Semtech LR1121 (sub-GHz + 2.4 GHz), shared SPI bus |
| Front end | AT2401 switch/FEM, driven from ESP32 GPIOs |
| Interface | 4 pins only: GND, +5V, TX, RX — **no USB** |
| Antennas | 2× dual-band T-antennas stamped "2.4G / 915M", U.FL/I-PEX |

There is only one microcontroller. The original idea — MeshCore on
"half" the board and Meshtastic on the other half — is not possible;
one firmware image drives both radios. The repeater build uses
Radio 1; the companion builds drive **both** radios and switch between
them (Radio 1 = indoor antenna, Radio 2 = outdoor antenna).

### Pin map (from LilyGO docs, bench-verified)

Shared SPI: SCK 25, MOSI 32, MISO 33

| Radio 1 | GPIO | Radio 2 | GPIO |
|---|---|---|---|
| CS | 27 | CS | 13 |
| DIO9 / IRQ | 37 | DIO9 / IRQ | 34 |
| RST | 26 | RST | 21 |
| BUSY | 36 | BUSY | 39 |

AT2401 control: TX1 = GPIO 14, RX1 = GPIO 10, TX2 = GPIO 15, RX2 =
GPIO 9. Status LED = a WS2812 NeoPixel on GPIO 5 (see "Status LED"
below).

## Why a naive port fails

Three bench-proven facts, in the order they bit:

1. **The antenna path is wired to the LR1121's high-power PA only.**
   The low-power PA output is not routed anywhere. RadioLib (and
   therefore MeshCore/Meshtastic) selects the LP PA by default at
   ≤ 14 dBm — on this board that means transmitting into a dead end.
   Bench A/B test, Radio 1 → Radio 2 across a few centimetres:

   | Setting | Result |
   |---|---|
   | LP PA, 10 dBm | RSSI −111…−115 dBm, SNR −8…−11, occasional drops — leakage only |
   | **HP PA forced, 22 dBm** | **RSSI −43 dBm, SNR +12…+13.5, 46/46 packets, rock stable** |

   Any firmware for this board **must** force the high-power PA
   (MeshCore: `LR1121_FORCE_HP_PA`; RadioLib:
   `setOutputPower(power, true)`). This matches the Waveshare
   ESP32-S3-LR1121 board, whose MeshCore variant carries the same flag
   with the note "RFO_LP_LF is not fitted".

2. **The radio is LDO-designed, not DC-DC.** MeshCore's LR1121 driver
   switches the chip to its internal DC-DC regulator mode, which needs
   an inductor this board doesn't have; under PA load the core supply
   goes unstable and TX never completes. The fix is one call —
   `setRegulatorLDO()` — detailed under "TX fault — root cause" below.

3. **The AT2401 front end hangs off MCU GPIOs, not radio DIO pins**,
   so RadioLib `setRfSwitchTable()` / `setRfSwitchPins()` do not
   apply. Drive the GPIOs from the host, e.g. in MeshCore's board
   `onBeforeTransmit` / `onAfterTransmit` hooks, as this port does.

Other proven facts:

- **TCXO = 1.6 V.** The wrong crystal setting makes `begin()` hang.
- **AT2401 states:** TX pin HIGH to transmit, RX pin HIGH to receive,
  both LOW idle — works. A full 16-state sweep at LP power was flat
  (all −107…−109 dBm), which is what pointed the investigation at
  the PA.
- **Radio 2's RX switch line is GPIO 9 — a flash pin** on the
  PICO-D4 — and is never driven. Radio 2 passes traffic both ways
  with it floating (proven by the gating test below).

## Flashing (no USB on the board)

Bench setup: a spare ESP32-C6 dev board with its ESP32 held in reset
(bodge wire RST→GND) so its **CH343** USB-serial talks straight
through. Wiring is straight, label-to-label: adapter TX→board TX,
RX→RX, GND→GND, +5V→+5V (one power source only). The CH343 side is
3.3 V logic.

- Port: **COM4** ("USB enhanced serial CH343"), baud **460800**
- The adapter has no reset/boot wiring to the target, so enter
  download mode by **holding BOOT while powering the board up** —
  every time.
- Board selection (Arduino IDE): **ESP32 PICO-D4**
- **Always connect the antennas before powering / transmitting.**
- Or use the **web flasher** linked at the top — same BOOT-hold
  dance, no local toolchain.

### Stock firmware backup (do this before your first write)

```
py -m esptool --chip esp32 --port COM4 --baud 460800 read-flash 0x0 0x400000 tlora-dual-stock.bin
```

Our backup, taken before any writes: `tlora-dual-stock.bin`,
4,194,304 bytes, SHA256
`9DF0B878566DF380CB4A9D382408E51D86454633D8A085CC4EAA4341B747DCB4`.
(The binary itself is not in this repo; it lives with the board's
owner. Restore any time with `write-flash 0x0` of that file after an
`erase-flash`.)

## RadioLib test sketches (`radiolib-tests/`)

Stage 1 of the port — each sketch has full instructions in its
header.

1. **TLoRaDual_Radio1_Test** — Radio 1 bring-up at 915 MHz + TX loop.
   Passed: `begin()` success, repeated TX success.
2. **TLoRaDual_Loopback_Test** — over-the-air loopback between the two
   radios on the same board. Decoded both directions but at −102 dBm —
   the clue that the RF path was wrong.
3. **TLoRaDual_SwitchSweep** — sweeps all 16 AT2401 control-state
   combinations. Flat result; eliminated the switch as the cause.
4. **TLoRaDual_PowerAB** — LP vs HP PA A/B test. Found the fault
   above.
5. **TLoRaDual_Radio2_HP_Test** — Radio 2 at HP power with its RX
   switch line (GPIO 9, a flash pin) left completely undriven.
   Passed: every completed exchange succeeded in both directions, and
   Radio 2's receive direction was the stronger of the two. This was
   the gating test for the dual-radio companion build.

## The MeshCore variant (`meshcore-variant/lilygo_tlora_dual/`)

A MeshCore variant in the upstream layout (modelled on
`waveshare_esp32s3_lr1121`). To build:

1. Clone https://github.com/meshcore-dev/MeshCore
2. Copy `meshcore-variant/lilygo_tlora_dual/` into MeshCore's
   `variants/`
3. `pio run -e LilyGO_TLoRa_Dual_repeater`
4. Flash the merged image (bootloader + partitions + app) at `0x0`
   with esptool as above. A full `erase-flash` is only needed when
   you want a factory-fresh node identity; `write-flash` erases what
   it writes.

Compiled defaults: MeshCore **USA/Canada preset — 910.525 MHz,
BW 62.5, SF 7, CR 5**, TX 22 dBm (HP PA forced), boosted RX gain,
advert name "TLoRa Dual Repeater", admin password `password` (change
it after first boot). The repeater listens on Radio 1; Radio 2 is
initialised in `radio_init()` and parked in standby (the companion
builds are the ones that switch between them).

The variant defines three environments:
`LilyGO_TLoRa_Dual_repeater`,
`LilyGO_TLoRa_Dual_companion_radio_ble`, and
`LilyGO_TLoRa_Dual_companion_radio_wifi` — plus the companion toy
below.

### A note on the default admin password

This build keeps MeshCore's stock repeater admin password, `password`
(the `ADMIN_PASSWORD` flag in `platformio.ini`, which seeds the node
on first init). That is a deliberate choice, with the reasoning
recorded here for anyone deploying this variant:

- **What it gates:** remote administration of the repeater only —
  logging in over the mesh (or the serial CLI) to change settings
  (frequency, TX power, node name, …) or reboot it. The node holds no
  data and has no LAN or Wi-Fi connection, so there is nothing to
  pivot into; the worst case is someone retuning or disabling the
  node.
- **Reachability:** an attacker has to be within LoRa range, directly
  or routed through the local mesh. On a quiet mesh the practical
  risk is minimal; in a busy mesh area, a known default is an open
  invitation to tamper.
- **To change it:** from the serial CLI (115200 baud) or a logged-in
  admin session, run `password <new-password>`. On an
  already-initialised node use the command — the build flag only
  seeds a fresh node.

## Current builds

- **Companion (Wi-Fi) v9 — current standalone companion.** Upstream
  MeshCore has Wi-Fi only in the companion firmware (TCP port 5000);
  credentials are runtime-set only (`set wifi.ssid` / `set wifi.pwd`,
  then reboot) — never baked into the image. Getting here took
  several iterations, all documented in the variant source: BLE
  starves Wi-Fi of heap unless the contact / queue limits are
  trimmed; a BOOT-button 2-second hold toggles between Bluetooth and
  Wi-Fi transports (persisted in NVS — the two 2.4 GHz radios are
  mutually exclusive, and Wi-Fi modem sleep must stay on while
  Bluetooth is up or the Wi-Fi driver aborts); and v9 adds
  **dual-radio antenna switching** — both LR1121s initialised
  identically (LDO fix on both), switch with `radio 1` / `radio 2`,
  query with `get radio`, selection persisted in NVS. Merged image
  1,920,176 bytes, SHA256 `60f36573…3cc9b`. Awaiting flash and an A/B
  range test (indoor vs outdoor antenna) against another MeshCore
  node.
- **Companion toy v0.1.5 — current MeshToys build**
  (`meshcore-variant/lilygo_tlora_dual_toy/`). The Wi-Fi companion
  above, rebuilt as a [MeshToys](https://meshtoys.shop) toy: same
  radio 1/2 antenna switcher, plus a marketplace web interface at
  http://meshtoy.local that can download, verify and install other
  MeshToys firmwares (the Multipass relay stations, the scanners)
  into the spare app slot and boot them — and be installed the same
  way from any of them. Wi-Fi-only (no BLE), 120 contacts, companion
  app over TCP 5000. Releases are tagged `companion-toy-v*`.
- **Companion (BLE) v6** — known-good with the LDO fix; BLE name
  `MeshCore-TLoRa Dual`, PIN 123456.
- **Repeater v2** — LDO fix + wrapper + LED behaviour. Merged image
  1,221,904 bytes, SHA256 `7568a542…e50ce98b3`. Built, not yet
  flashed.

First build (2026-11-28): app 1,136,009 bytes (57.8% of the OTA
slot), merged image 1,208,256 bytes, SHA256
`007c2fafd37261af34ca73425f17340e6b5ba268da5b7c803939cdd9e1d52f66`.

## Status LED

The "status LED" is a **single WS2812 NeoPixel on GPIO 5** (GRB) —
not a plain LED, which is why toggling the GPIO never lit it. The
MeshCore variant drives it with the ESP32's built-in `neopixelWrite`:
**blue blink x3 on boot (magenta if Bluetooth is off), breathing
white while idle for the first 3 minutes, then one dim 200 ms blink
per minute, red while transmitting, green flash (300 ms) on packet
received.** On Radio 2 the idle blink is amber instead of white.
Transport switches blink magenta x2 (Wi-Fi) or cyan x2 (Bluetooth);
radio switches blink white x2 (Radio 1) or amber x2 (Radio 2).

## TX fault — root cause (found 2026-11-28)

The MeshCore builds at first could not transmit: a TX started, never
completed ("outbound packed send timed out"), and the radio then
refused every `startReceive` with -20 (ERR_WRONG_MODEM) until
power-cycled.

**Root cause:** MeshCore's `CustomLR1121::begin()` switches the
LR1121 to its internal **DC-DC regulator** mode. That mode requires
the Semtech reference-design inductor on the DCDC pin; this board is
LDO-designed and does not have it, so the radio's core supply went
unstable under PA load — light work (RX, SPI housekeeping) coped,
but TX never raised TX_DONE and the chip lost its packet type (which
is what -20 was reporting). The RadioLib bench sketches transmitted
fine because stock RadioLib stays in LDO mode.

**Fix:** in the variant's `target.cpp`, call
`radio.setRegulatorLDO()` immediately after `radio.begin(...)`.
Verified 2026-11-28: adverts clean at 2/5/10/15/22 dBm and a two-way
direct-message exchange with another MeshCore node (SNR 13-14,
RSSI -38).

Two red herrings worth recording: (1) an SPI-polling TX_DONE fallback
in the wrapper did *not* fix it — the radio genuinely never finished
a TX; (2) powering the board through long thin jumper wires caused a
*separate* failure (`startTransmit` -705, SPI timeout) that a bench
supply cured — use short, decent power leads. The board also runs
warm: the ESP32 never sleeps in MeshCore's loop (~53 C die is normal
here), and the board drew ~313 mA in the wedged error state.

Companion build with the fix (2026-11-28): merged image 1,491,312
bytes, SHA256
`3365dbc2b798651fd73e4298f46cede7584e9d57bf46feea7b751228f7da9add`.
Repeater build with the fix: merged image 1,221,904 bytes, SHA256
`7568a542ac43b5c3f1c551049877259c0f67fef190d3427f2ddbdf0e50ce98b3`.

## Open items

- Flash the Wi-Fi companion v9 and A/B it at range against another
  MeshCore node (indoor vs outdoor antenna, compare SNR/RSSI).
- Flash repeater v2 and hear its first advert from a separate node —
  the end-to-end proof for the repeater build.
- Re-run the Radio 2 HP test on a bench supply for a clean 20-round
  summary (both earlier runs ended early on brownout resets from thin
  power leads — a supply problem, not a radio fault).

## Credits

- [MeshCore](https://github.com/meshcore-dev/MeshCore) — the firmware
  this variant plugs into (see upstream for its license).
- [RadioLib](https://github.com/jgromes/RadioLib) by Jan Gromeš — the
  LR1121 driver used for all bench tests.
- LilyGO for the hardware and published pin documentation.

## Support this project

This is a spare-time hobby project: one board, one bench, and a lot
of serial logs. If the firmware or the notes here saved you time —
or you just enjoy seeing oddball hardware get proper mesh support —
you can sponsor the work:

**[Sponsor @chadodes on GitHub Sponsors](https://github.com/sponsors/chadodes)**

Entirely optional, no strings attached — everything here stays free
either way. Bench reports from your own board are worth just as much.

