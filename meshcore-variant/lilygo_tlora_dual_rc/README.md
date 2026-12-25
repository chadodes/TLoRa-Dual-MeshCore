# MeshCore Repeater + Companion (MeshToy) — v0.1.4

Two independent MeshCore nodes on one LilyGO T-LoRa Dual board.
**No forwarding/bridging between the radios.**

- **Radio 1 — Repeater.** Locked to a chosen regional profile, repeat
  (flood/direct forwarding) always on, repeater-type adverts with
  optional location broadcast (zero-hop every 30 min, flood every 12 h,
  plus one of each shortly after boot and after settings save).
- **Radio 2 — Companion.** Normal MeshCore companion node; the phone
  app connects over Wi-Fi IP, TCP port 5000 (not Bluetooth). Repeat is
  forced off on this radio.

Each role has its own Ed25519 identity, name, profile, TX power and
lat/lon. Companion identity/contacts/channels use the same SPIFFS
files as the MeshCore Companion toy, so they survive switching/OTA.
Repeater files are `/rep_*` in the same SPIFFS. Settings survive OTA.

**Get the board:** [T-LoRa Dual at LilyGO](https://www.lilygo.cc/3cbm9h) — *affiliate link: buying through it supports this project at no extra cost to you.*

**Board docs:** [LilyGO T-LoRa Dual wiki](https://wiki.lilygo.cc/products/t-lora-series/t-lora-dual/) — official pinout, specs, and schematic.

<!-- TODO screenshot: docs/images/both-radios-status.png — dashboard status cards for both radios -->
![Both-radio status](docs/images/both-radios-status.png)

## Dashboard

`http://<board-ip>/` (no mDNS in this toy — it did not fit; use the IP
from the Improv result, serial log, or your router). Status cards for
both radios, PIN-gated settings (default PIN 1234): per-radio name,
profile (32 regional presets), TX power -9..+22 dBm, lat/lon and
location-share toggle. Marketplace/switching and OTA upload retained.
Catalog downloads are validated before they are cached (with verbose
errors when a download or check fails, since v0.1.2), and a switch is
verified before the page claims it took (v0.1.3). v0.1.4 fixes an RX
crash.

<!-- TODO screenshot: docs/images/settings.png — PIN-gated per-radio settings -->
![Settings](docs/images/settings.png)

<!-- TODO screenshot: docs/images/map-advert.png — repeater advert with location on the map -->
![Repeater map advert](docs/images/map-advert.png)

Do not transmit on 433/868 MHz profiles into the 915 MHz antenna path.
On serial-adapter power keep TX at 11 dBm or lower; 22 dBm needs a
real 5 V supply. Antennas before power.

## Wi-Fi setup

Improv (web flasher) or serial `w` scan-and-pick at 115200. Credentials
are saved only after a successful connect; a wrong password restores
the previous network and saves nothing. Serial also accepts companion
CLI commands (`h` for help). Escrow (`meshtoy` NVS) is shared with the
other MeshToys.

## Bins

- `multipass-repeater-companion-v0.1.4-app.bin` — 1,293,248 B,
  SHA-256 96513a5db85e78cac15a9dedf6485cfafdf1ce37efc3b55ebed36480f52995cf
  (OTA / app-slot flash; headroom 6,752 B under the 1,300,000 B cap)
- `multipass-repeater-companion-v0.1.4.bin` — 1,358,784 B,
  SHA-256 fca51268afb5ce5a7db97c0976661393214dcea150e889163071e5057e2da52c
  (flash at 0x0; wipes NVS — Wi-Fi, settings, identities)

Marker `meshtoy:multipass-repeater-companion rev:0.1.4` (once).
Partitions identical to other MeshToys (partitions.bin MD5
a039c66cd3488176037b616b7595fe72).

## Known limits vs a dedicated repeater

No admin login/remote CLI, neighbour list, region scopes, stats
replies or discovery responses — it is a companion-class node with
repeat enabled and repeater adverts, not the `simple_repeater` app.
Contacts capped at 80, group channels 8, offline queue 16. The two
radios never transmit simultaneously (TX mutex defers via CAD retry).

Published 2026-12-24 as a MeshToys catalog toy — see the
[MeshToys catalog](https://github.com/chadodes/MeshToys) and the
[releases](https://github.com/chadodes/TLoRa-Dual-MeshCore/releases)
(companion sibling: the MeshCore Companion toy in the same repo).

Source: MeshCore tree, env `LilyGO_TLoRa_Dual_repeater_companion_toy`,
variant `variants/lilygo_tlora_dual_rc/`.
