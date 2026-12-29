# MeshCore Companion — MeshToys toy v0.1.6

A fully functional MeshCore **companion** node for the LilyGO T-LoRa Dual,
packaged as a [MeshToys](https://github.com/chadodes/MeshToys) toy: it is
built on the MeshToys partition profile `tlora-dual-1280`, carries the
`meshtoy:meshcore-companion rev:0.1.6` identity marker, and has the
MeshToys marketplace web interface built in — so a MeshToys base (either
Multipass station) can download it from the catalog, verify it, and
install it into the idle app slot, and the companion itself can browse
the catalog and switch back.

It is Chad's stock Wi-Fi companion for this board (MeshCore tree,
`variants/lilygo_tlora_dual`, env `LilyGO_TLoRa_Dual_companion_toy`),
with the changes below. The companion protocol runs over Wi-Fi on TCP
port 5000, exactly as stock; the MeshCore phone/desktop apps talk to it
the usual way.

**Get the board:** [T-LoRa Dual at LilyGO](https://www.lilygo.cc/3cbm9h) — *affiliate link: buying through it supports this project at no extra cost to you.*

**Board docs:** [LilyGO T-LoRa Dual wiki](https://wiki.lilygo.cc/products/t-lora-series/t-lora-dual/) — official pinout, specs, and schematic.

<!-- TODO screenshot: docs/images/marketplace-switch.png — marketplace / Switch card at meshtoy.local -->
![MeshToys marketplace and Switch](docs/images/marketplace-switch.png)

<!-- TODO screenshot: docs/images/app-tcp5000.png — MeshCore app connected over Wi-Fi TCP 5000 -->
![MeshCore app connected over TCP 5000](docs/images/app-tcp5000.png)

## Files

| File | Size | SHA-256 |
|---|---|---|
| `meshcore-companion-v0.1.6-app.bin` | 1,239,776 B | `fd809c31a805236bcb5c7d85cbed2d0999f4bdb9da9fc419164d1c22e9462089` |
| `meshcore-companion-v0.1.6.bin` (factory) | 1,305,312 B | `1bff7caef800ec6e8d0d2784bd125b60fb42b12e0afeddacf1c15120d2b75fc8` |

The app image fits the 1,310,720 B toy slot and is under the
1,300,000 B cap the bases' download verifier enforces by 60,224 B
(v0.1.6 builds with `-Os -fno-exceptions -fno-rtti`; needs a board
soak before publishing). The
generated `partitions.bin` hashes to MD5
`a039c66cd3488176037b616b7595fe72` — the `tlora-dual-1280` profile.

## Changes in v0.1.6 — automatic adverts

**Automatic adverts (companion):** dashboard checkbox + interval
minutes (default off, 60 min, clamped 5-1440), persisted in the
companion prefs — the same store the other companion toys share, so
the setting follows the companion identity across a switch. When on:
first flood advert ~1 min after boot/enable, then every interval;
location included per the location-share setting.
Dashboard card is on the (PIN-less) main page, like the rest of
this toy's page. Unpublished — board test first.

## Changes in v0.1.5 — Launch button

- **Launch button in the Marketplace:** a toy whose status is
  "installed" now gets a Launch button beside Download (same
  pattern as the stations and the scanner): confirm, escrow
  check, and the board reboots into it. Page copy trimmed in a
  few places to stay under the 1,300,000 B staging cap
  (128 B of headroom).

## Changes in v0.1.4 — the marketplace post fix

- **Marketplace posts no longer use multipart form data.** All
  page action posts (refresh, download, escrow, switch) now use
  urlencoded bodies — the ESP32 web server's multipart parser
  intermittently choked on desktop Chrome's FormData bodies,
  silently killing the request (the switch button most visibly).
- **Switch verdict:** the page watches for the device to go
  down and come back before claiming a switch, and surfaces the
  server's real error when there is one. Known limitation: on a
  fast reboot the check can report a false failure even though
  the switch took — fixing that needs a size trade this build
  doesn't have room for yet, so treat a failure verdict right
  after a quick reboot with suspicion and reload the page. The
  refresh failure label no longer blames "(needs internet)" for
  every failure.
- **Auto-reload after a switch:** once the page confirms
  the other firmware is up, it reloads itself into the new
  interface (fixed 2.5 s beat — no countdown, to save bytes).
- Page copy trimmed to hold the 1,300,000 B catalog cap
  (the v0.1.3 image had only 192 B of headroom; v0.1.4 has
  96 B — the page stays on a diet).

## Changes in v0.1.3 — installs bypass the store; /flash; credential escrow

v0.1.2 worked as a companion but could not install anything from its
own marketplace: downloads staged through the SPIFFS store, and this
build's SPIFFS tops out around 1.21 MB usable on the shared partition —
below every catalog image (~1.28 MB) — so every download died with
"store write failed" at ~1.18–1.21 MB. v0.1.3 fixes that and adds the
three MeshToys SPEC additions Chad asked for (§6.7–§6.9):

1. **Direct-to-slot downloads.** The marketplace download now streams
   the HTTPS image straight into the idle app slot via the Update
   library — no SPIFFS staging. Verification keeps the catalog's
   discipline: size and the incremental SHA-256 are checked *before*
   `Update.end()` is called, then the written slot is read back for
   the segment-walk structure check and the identity marker + rev.
   Any failure leaves the boot configuration untouched; on success the
   toy shows as "installed" in the marketplace and the existing Switch
   boots it. (The store is now read-only here: a legacy `/partner.bin`
   is still scanned, and Switch can still flash one into the slot.)
2. **`/flash` — manual OTA back door** (SPEC §6.8). A small page with
   a file chooser that writes any ESP32 app image directly to the
   idle slot: first-byte magic and an incremental segment-walk are
   checked while streaming, size is capped at the slot size, and there
   is deliberately no marker/profile requirement — the page says so,
   and names the slot it will write. Booting the image is Switch's
   job, never the upload's.
3. **WiFi credential escrow** (SPEC §6.7). The companion mirrors the
   credentials it is running on into the shared NVS namespace
   `meshtoy` (`wssid`/`wpass`), and first-boot adoption now tries the
   escrow *before* the stations' legacy namespaces (boot log names the
   source). `/json` exposes `"escrow":true/false`; if the escrow is
   empty when you press Switch or Update, the page first asks for the
   SSID/password and stores them via `POST /escrow`, so the incoming
   firmware can adopt them instead of booting stranded.
4. **Running-toy update callout** (SPEC §6.9). The Marketplace card
   leads with "Currently running MeshCore Companion (T-LoRa Dual)
   vX.X — update available (vY.Y)" and a single **Update** button that
   chains download → verify → install → Switch. When current, it says
   "— up to date" and shows no button.
5. **Quiet 404s.** Unmatched web requests now get a bare 404 handler,
   so a leftover dashboard tab from another firmware polling this
   address no longer spams the serial log with "request handler not
   found" dozens of times a second.

Everything from v0.1.2 is preserved: both interface services per loop,
the serial text CLI, NVS adoption, no BLE, debug logging off, and the
radio 1/2 switcher is untouched.

## Changes in v0.1.2 — app interface servicing restored

v0.1.1's always-on serial CLI came at a hidden cost: in the toy build,
`MyMesh::loop()` served the text CLI *instead of* `checkSerialInterface()`
— but that function is the only path that polls the interface manager
for received app frames. The companion would accept the MeshCore app's
TCP 5000 connection and then never answer its device-info query, so the
app timed out while the web UI and serial CLI responded instantly
(confirmed on-device with a raw protocol probe).

v0.1.2 services **both** every loop iteration: `checkSerialInterface()`
first (app traffic over Wi-Fi), then the serial text CLI. The two
coexist without contention — no USB serial interface is compiled into
this build, so the interface manager carries only the Wi-Fi interface,
while the text CLI reads the bare hardware UART. (The fix also shows in
the image size: with the servicing path reachable again, the linker
keeps the app-frame handler code that v0.1.1 had discarded as dead.)

## Changes in v0.1.1 — provisioning fixed

v0.1.0 had a provisioning trap: with BLE compiled out, the serial port
still spoke the *binary* companion protocol, and the stock text CLI
("CLI Rescue") could only be entered via a display long-press this
headless board can't deliver — so there was no working way to give the
companion its Wi-Fi credentials. v0.1.1 fixes that, two ways:

1. **Automatic credential adoption.** At first boot, if the companion
   has no Wi-Fi credentials of its own, it looks in the board's NVS for
   the ones a Multipass base station saved (both stations share the
   NVS partition with this toy): the Meshtastic station's namespace
   `multipass` (keys `wssid` / `wpass`) first, then the MeshCore
   station's namespace `multipassmc` (keys `ssid` / `pass`). Found
   credentials are copied into the companion's own prefs and saved, so
   adoption happens once; the boot log prints the adopted SSID (never
   the password). On a board that has run a station with Wi-Fi set up,
   the companion joins the same network with no manual step at all.
2. **The serial port is a plain-text CLI, always on.** In this build
   the UART does **not** speak the binary companion interface — it
   serves the stock rescue command set as typed text lines
   (`set wifi.ssid …`, `set wifi.pwd …`, `reboot`, `radio 1`, …).
   The boot log announces it:
   `MeshToy companion: serial CLI active - type commands (set wifi.ssid ...)`.
   The app transport is Wi-Fi only; the serial port is for setup and
   rescue.

Both changes are compiled only into the toy env
(`#ifdef MESHTOY_COMPANION`); all stock envs build and behave exactly
as before.

## Differences from the stock Wi-Fi companion

Only what the toy format forced:

1. **Partition profile** — `tlora-dual-1280` (dual 1,280 KiB OTA slots +
   the shared 1,408 KiB SPIFFS store) instead of `min_spiffs`.
2. **No Bluetooth.** The BLE interface is not compiled (no
   `BLE_PIN_CODE`, no `SerialBLEInterface`): the Bluedroid stack is
   what kept the stock build (~1.85 MB) out of the toy slot. The board
   code treats BLE as permanently off, which puts the node in Wi-Fi
   mode — the BOOT-button transport toggle has nothing to toggle.
3. **Debug logging off.** `MESH_DEBUG`, `MESH_PACKET_LOGGING` and
   `WIFI_DEBUG_LOGGING` are off. With them on, the image was
   1,300,432 B — inside the slot but 432 B over the bases' 1,300,000 B
   verification cap, so no base could have installed it. Side effect:
   the serial log loses the debug TX/RX packet lines the stock build
   prints. (The board's own `DEBUG: TLora …` boot/radio lines remain.)
4. **Serial port is a text CLI** instead of the binary companion
   interface, and **NVS credential adoption** (see "Changes in
   v0.1.1" above).
5. **Added:** the toy identity marker, and the MeshToys web module
   (`variants/lilygo_tlora_dual_toy/meshtoy_web.cpp`, hooked into the
   companion's `main.cpp` under `#ifdef MESHTOY_COMPANION` — all other
   envs build unchanged).

Everything else is stock: contacts 120, group channels 8, offline
queue 32, USA/Canada preset 910.525 MHz / BW 62.5 / SF7 / CR5, TX
22 dBm (HP PA + LDO forced, as this board requires), and the
`${esp32_ota.lib_deps}` set is unchanged.

## First boot / Wi-Fi provisioning

**There is no Improv provisioning in this toy** (unlike its sibling
toys and the base stations, which have it — it did not fit here).
Wi-Fi comes from credential adoption/escrow, the MeshCore app, or
the serial text CLI below.

Credentials are **not** compiled in — same as stock. In the usual
case (a board that has run one of the Multipass stations, or any
firmware that filled the MeshToys escrow) there is nothing to do: the
companion adopts the saved credentials at first boot — escrow first,
then the stations' namespaces — and joins the LAN (see above).
Otherwise, use the serial text CLI (UART, 115200), then reboot:

```
set wifi.ssid <your-ssid>
set wifi.pwd <your-password>
reboot
```

(and `set wifi on` if Wi-Fi is disabled in prefs). The node joins the
LAN, serves the companion protocol on TCP 5000, and starts the web
interface. The companion's identity, contacts and prefs live in its
DataStore on the shared SPIFFS partition, alongside the MeshToys store
file — switching to another toy and back keeps them.

## Radio 1 / Radio 2

Unchanged from the variant: the antenna switcher CLI commands work in
the companion app console and the serial CLI —

```
radio 1      (indoor antenna)
radio 2      (outdoor antenna)
get radio    (report which is active)
```

The selection persists in NVS across reboots.

## Web marketplace

Once Wi-Fi is up: **http://meshtoy.local** (mDNS + DHCP hostname
`meshtoy`). Status line, a **Switch** card (boots the toy in the other
slot, or installs a toy staged in the store — fully offline), and the
**Marketplace** card: it leads with the running toy's own update
callout (one-click Update when the catalog is newer), Refresh pulls
the MeshToys catalog, and each toy shows its status (running / in the
other slot / staged / not installed) with a Download button; downloads
are verified (size, SHA-256, image structure, identity marker + rev)
and installed directly into the idle slot, ready for Switch. Before a
Switch or Update, an empty credential escrow triggers a Wi-Fi form so
the incoming firmware is never stranded. There is also a manual
**/flash** page (file chooser → idle slot, no catalog checks) for
out-of-catalog builds and recovery. JSON endpoints: `/json`, `/toys`.

## Known v1 simplifications

- **No Improv** — Wi-Fi provisioning is via the app, credential
  escrow/adoption, or the serial CLI (siblings have Improv; this
  build has no room for it).
- **No BLE** (see above) — Wi-Fi is the only companion transport, and
  the only way a host app can reach the companion: the serial port is
  a text CLI in this build, not the binary companion interface.
- **No PIN/lock on the web page** — unlike the stations' dashboards,
  the marketplace, Switch and /flash are open to anyone on the LAN.
- The web interface starts only when the companion's Wi-Fi connects;
  with Wi-Fi unconfigured or disabled there is no web page (the
  serial text CLI still works).

## Related toys

- **[Multipass Repeater + Companion (MeshCore)](https://github.com/chadodes/TLoRa-Dual-MeshCore/releases)** —
  the two-radios-at-once sibling: Radio 1 is a repeater node,
  Radio 2 is a companion like this one, sharing the same companion
  identity/contacts files, so switching between the two toys keeps
  them. It does have Improv provisioning and a dashboard by IP.
- **[MeshToys](https://github.com/chadodes/MeshToys)** — the
  catalog/marketplace this toy installs from and switches through.
- Base stations: [Multipass Relay Station (Meshtastic)](https://github.com/chadodes/MultiPassRelayStation-MT)
  and [Multipass Relay Station (MeshCore)](https://github.com/chadodes/MultiPassRelayStation-MC).

## Building

```
cd ~/workspace/lora/MeshCore
pio run -e LilyGO_TLoRa_Dual_companion_toy
pio run -e LilyGO_TLoRa_Dual_companion_toy -t mergebin   # factory image
```

Source: the env in `variants/lilygo_tlora_dual/platformio.ini`; the toy
additions (partitions, marker, web module) in
`variants/lilygo_tlora_dual_toy/`; the provisioning hooks in
`examples/companion_radio/main.cpp` and `MyMesh.cpp`, all guarded by
`MESHTOY_COMPANION`.
