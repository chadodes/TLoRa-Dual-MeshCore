# lilygo-dual-mesh

Getting real mesh firmware running on the **LILYGO T-LoRa Dual (T-ELRS)** —
a board built for ExpressLRS drone RC links (Gemini / True Diversity) that
LilyGO never targeted at Meshtastic or MeshCore.

This repo contains a working **MeshCore repeater port** (Radio 1 only), the
RadioLib test sketches that proved the hardware out, and the bench notes
behind every non-obvious setting. Everything below was measured on the
actual board, not assumed from datasheets.

## The board

| | |
|---|---|
| Board | LILYGO T-LoRa Dual (T-ELRS), variant **915 MHz [H757-03]** (order LILYGO-95460) |
| MCU | **One** ESP32-PICO-D4 (rev v1.1), 4 MB embedded flash, Wi-Fi + BT 4.2/BLE |
| Radios | **Two** Semtech LR1121 (sub-GHz + 2.4 GHz), shared SPI bus |
| Front end | AT2401 switch/FEM, driven from ESP32 GPIOs |
| Interface | 4 pins only: GND, +5V, TX, RX — **no USB** |
| MAC | f0:24:f9:b0:88:e0 |
| Antennas | 2× dual-band T-antennas stamped "2.4G / 915M", U.FL/I-PEX |

There is only one microcontroller. The original idea — MeshCore on "half"
the board and Meshtastic on the other half — is not possible; one firmware
image drives both radios. This port uses Radio 1 and parks Radio 2.

### Pin map (from LilyGO docs, bench-verified)

Shared SPI: SCK 25, MOSI 32, MISO 33

| Radio 1 | GPIO | Radio 2 | GPIO |
|---|---|---|---|
| CS | 27 | CS | 13 |
| DIO9 / IRQ | 37 | DIO9 / IRQ | 34 |
| RST | 26 | RST | 21 |
| BUSY | 36 | BUSY | 39 |

AT2401 control: TX1 = GPIO 14, RX1 = GPIO 10, TX2 = GPIO 15, RX2 = GPIO 9.
Status LED = GPIO 5 per docs (see open items — it has never blinked for us).

## The one critical hardware finding

**The antenna path is wired to the LR1121's high-power PA only. The
low-power PA output is not routed anywhere.**

RadioLib (and therefore MeshCore/Meshtastic) selects the LP PA by default
at ≤ 14 dBm. On this board that means transmitting into a dead end.
Bench A/B test, Radio 1 → Radio 2 across a few centimetres, same switch
states, alternating packets:

| Setting | Result |
|---|---|
| LP PA, 10 dBm | RSSI −111…−115 dBm, SNR −8…−11, occasional drops — leakage only |
| **HP PA forced, 22 dBm** | **RSSI −43 dBm, SNR +12…+13.5, 46/46 packets, rock stable** |

Any firmware for this board **must** force the high-power PA
(MeshCore: `LR1121_FORCE_HP_PA`; RadioLib: `setOutputPower(power, true)`).
This matches the Waveshare ESP32-S3-LR1121 board, whose MeshCore variant
carries the same flag with the note "RFO_LP_LF is not fitted".

Other proven facts:

- **TCXO = 1.6 V.** The wrong crystal setting makes `begin()` hang.
- **AT2401 states:** TX pin HIGH to transmit, RX pin HIGH to receive, both
  LOW idle — works. A full 16-state sweep at LP power was flat (all
  −107…−109 dBm), which is what pointed the investigation at the PA.
- The switch is **not** controlled by radio DIO pins on this board, so
  RadioLib `setRfSwitchTable()` / `setRfSwitchPins()` do not apply
  (the latter isn't even exposed on the LR1121 class in current RadioLib
  releases). Drive the GPIOs from the host, e.g. in MeshCore's board
  `onBeforeTransmit` / `onAfterTransmit` hooks, as this port does.

## Flashing (no USB on the board)

Bench setup: a spare ESP32-C6 dev board with its ESP32 held in reset
(bodge wire RST→GND) so its **CH343** USB-serial talks straight through.
Wiring is straight, label-to-label: adapter TX→board TX, RX→RX, GND→GND,
+5V→+5V (one power source only). The CH343 side is 3.3 V logic.

- Port: **COM4** ("USB enhanced serial CH343"), baud **460800**
- The adapter has no reset/boot wiring to the target, so enter download
  mode by **holding BOOT while powering the board up** — every time.
- Board selection (Arduino IDE): **ESP32 PICO-D4**
- **Always connect the antennas before powering / transmitting.**

## Stock firmware backup (do this before your first write)

```
py -m esptool --chip esp32 --port COM4 --baud 460800 read-flash 0x0 0x400000 tlora-dual-stock.bin
```

Our backup, taken before any writes: `tlora-dual-stock.bin`, 4,194,304
bytes, SHA256
`9DF0B878566DF380CB4A9D382408E51D86454633D8A085CC4EAA4341B747DCB4`.
(The binary itself is not in this repo; it lives with the board's owner.
Restore any time with `write-flash 0x0` of that file after an
`erase-flash`.)

## RadioLib test sketches (`radiolib-tests/`)

Stage 1 of the port — each sketch has full instructions in its header.

1. **TLoRaDual_Radio1_Test** — Radio 1 bring-up at 915 MHz + TX loop.
   Passed: `begin()` success, repeated TX success.
2. **TLoRaDual_Loopback_Test** — over-the-air loopback between the two
   radios on the same board. Decoded both directions but at −102 dBm —
   the clue that the RF path was wrong.
3. **TLoRaDual_SwitchSweep** — sweeps all 16 AT2401 control-state
   combinations. Flat result; eliminated the switch as the cause.
4. **TLoRaDual_PowerAB** — LP vs HP PA A/B test. Found the fault above.

## MeshCore variant (`meshcore-variant/lilygo_tlora_dual/`)

A MeshCore variant in the upstream layout (modelled on
`waveshare_esp32s3_lr1121`). To build:

1. Clone https://github.com/meshcore-dev/MeshCore
2. Copy `meshcore-variant/lilygo_tlora_dual/` into MeshCore's `variants/`
3. `pio run -e LilyGO_TLoRa_Dual_repeater`
4. Flash the merged image (bootloader + partitions + app) at `0x0` with
   esptool as above. A full `erase-flash` is only needed when you want a
   factory-fresh node identity; `write-flash` erases what it writes.

Compiled defaults: MeshCore **USA/Canada preset — 910.525 MHz, BW 62.5,
SF 7, CR 5**, TX 22 dBm (HP PA forced), boosted RX gain, advert name
"TLoRa Dual Repeater", admin password `password` (change it after first
boot). Radio 2 is deselected and held in reset in `radio_init()`; its RX
switch line (GPIO 9) is a flash pin on the PICO-D4 and is never driven.

### A note on the default admin password

This build keeps MeshCore's stock repeater admin password, `password`
(the `ADMIN_PASSWORD` flag in `platformio.ini`, which seeds the node on
first init). That is a deliberate choice, with the reasoning recorded
here for anyone deploying this variant:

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

First build (2026-11-28): app 1,136,009 bytes (57.8% of the OTA slot),
merged image 1,208,256 bytes, SHA256
`007c2fafd37261af34ca73425f17340e6b5ba268da5b7c803939cdd9e1d52f66`.

## Status LED

The "status LED" is a **single WS2812 NeoPixel on GPIO 5** (GRB) — not a
plain LED, which is why toggling the GPIO never lit it. The MeshCore
variant drives it with the ESP32's built-in `neopixelWrite`:
**blue blink x3 on boot, breathing white while idle, red while
transmitting, green flash (300 ms) on packet received.**

## TX fault — root cause (found 2026-11-28)

The MeshCore builds at first could not transmit: a TX started, never
completed ("outbound packed send timed out"), and the radio then refused
every `startReceive` with -20 (ERR_WRONG_MODEM) until power-cycled.

**Root cause:** MeshCore's `CustomLR1121::begin()` switches the LR1121 to
its internal **DC-DC regulator** mode. That mode requires the Semtech
reference-design inductor on the DCDC pin; this board is LDO-designed and
does not have it, so the radio's core supply went unstable under PA load —
light work (RX, SPI housekeeping) coped, but TX never raised TX_DONE and
the chip lost its packet type (which is what -20 was reporting). The
RadioLib bench sketches transmitted fine because stock RadioLib stays in
LDO mode.

**Fix:** in the variant's `target.cpp`, call `radio.setRegulatorLDO()`
immediately after `radio.begin(...)`. Verified 2026-11-28: adverts clean
at 2/5/10/15/22 dBm and a two-way direct-message exchange with another
MeshCore node (SNR 13-14, RSSI -38).

Two red herrings worth recording: (1) an SPI-polling TX_DONE fallback in
the wrapper did *not* fix it — the radio genuinely never finished a TX;
(2) powering the board through long thin jumper wires caused a *separate*
failure (`startTransmit` -705, SPI timeout) that a bench supply cured —
use short, decent power leads. The board also runs warm: the ESP32 never
sleeps in MeshCore's loop (~53 C die is normal here), and the board drew
~313 mA in the wedged error state.

Companion build with the fix (2026-11-28): merged image 1,491,312 bytes,
SHA256 `3365dbc2b798651fd73e4298f46cede7584e9d57bf46feea7b751228f7da9add`.
Repeater build with the fix: merged image 1,221,904 bytes, SHA256
`7568a542ac43b5c3f1c551049877259c0f67fef190d3427f2ddbdf0e50ce98b3`.

## Open items

- Off-board range test against separate MeshCore nodes (the repeater's
  first advert heard by another node is the end-to-end proof).
- Radio 2 is unused by the MeshCore port. A dual-radio build (diversity
  RX, or 915 MHz + 2.4 GHz crossband) is unexplored territory.
- A Meshtastic variant would need the same HP-PA forcing; Meshtastic's
  LR1121 driver handles PA selection differently and is untested here.

## Credits

- [MeshCore](https://github.com/meshcore-dev/MeshCore) — the firmware
  this variant plugs into (see upstream for its license).
- [RadioLib](https://github.com/jgromes/RadioLib) by Jan Gromeš — the
  LR1121 driver used for all bench tests.
- LilyGO for the hardware and published pin documentation.
