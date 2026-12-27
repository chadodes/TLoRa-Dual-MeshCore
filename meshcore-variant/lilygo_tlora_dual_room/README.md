# MeshCore Room Server + Companion (MeshToy) — v0.1.3

Two independent MeshCore nodes on one LilyGO T-LoRa Dual board.
**No forwarding/bridging between the radios.**

- **Radio 1 — Room server.** Locked to a chosen regional profile,
  room-type adverts with optional location broadcast (zero-hop every
  30 min, flood every 12 h, plus one of each shortly after boot and
  after settings save). Clients log in with a password, post messages
  to the room, and the room syncs posts to other logged-in clients.
  Repeat/forwarding is **off** on this radio (upstream room-server
  semantics) — it is a bulletin board, not a repeater.
- **Radio 2 — Companion.** Normal MeshCore companion node; the phone
  app connects over Wi-Fi IP, TCP port 5000 (not Bluetooth). Repeat is
  forced off on this radio. Post to your own room from the app.

Each role has its own Ed25519 identity, name, profile, TX power and
lat/lon. Companion identity/contacts/channels use the same SPIFFS
files as the MeshCore Companion toy, so they survive switching/OTA.
Room files are `/rep_*` plus `/room_posts` in the same SPIFFS.
Settings survive OTA.

**Get the board:** [T-LoRa Dual at LilyGO](https://www.lilygo.cc/3cbm9h) — *affiliate link: buying through it supports this project at no extra cost to you.*

**Board docs:** [LilyGO T-LoRa Dual wiki](https://wiki.lilygo.cc/products/t-lora-series/t-lora-dual/) — official pinout, specs, and schematic.

<!-- TODO screenshot: docs/images/both-radios-status.png — dashboard status cards for both radios -->
![Both-radio status](docs/images/both-radios-status.png)

## Room passwords

Set in the dashboard settings (PIN-gated):

- **Admin password** — default `change-me`. **Change it.** Admin login
  gets full permissions.
- **Guest password** — blank by default, and blank means **anyone
  can post** (upstream/app semantics). Set one to require that
  password to post; blank-password logins then read only.
  Admin login can always post and manage. Passwords can also be
  changed from the MeshCore app's Room Admin screen (admin login
  required), same as upstream.

Passwords are max 15 characters, stored in the room prefs on SPIFFS.

## Dashboard

`http://<board-ip>/` (no mDNS in this toy — it did not fit; use the IP
from the Improv result, serial log, or your router). Status cards for
both radios plus room stats (posts stored, clients, posted, pushes),
PIN-gated settings (default PIN 1234; Enter submits): per-radio name,
profile (32 regional presets), TX power -9..+22 dBm, lat/lon,
location-share toggle, room admin/guest passwords.
Marketplace/switching and OTA upload retained.

<!-- TODO screenshot: docs/images/settings.png — PIN-gated per-radio + room password settings -->
![Settings](docs/images/settings.png)

<!-- TODO screenshot: docs/images/marketplace.png — the MeshToys marketplace card in the dashboard -->
![The MeshToys marketplace card in the dashboard](docs/images/marketplace.png)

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

- `multipass-room-companion-v0.1.3-app.bin` — 1,298,464 B,
  SHA-256 995dacc1b5dc5d652001310d2e72996bde6cd6664c4271ec3550db1e51080c0c
  (OTA / app-slot flash; headroom 1,536 B under the 1,300,000 B cap)
- `multipass-room-companion-v0.1.3.bin` — 1,364,000 B,
  SHA-256 e7691df70b330be9ff7608940daddff87718f2d6ba50b9808f12d4b843010af9
  (flash at 0x0; wipes NVS — Wi-Fi, settings, identities)

Marker `meshtoy:multipass-room-companion rev:0.1.3` (once).
v0.1.3 is a rev-string fix only (dashboard/Improv still said 0.1.0);
marker, dashboard, Improv and CLI `ver` now derive from one define
(`variants/lilygo_tlora_dual_room/meshtoy_rev.h`).
Partitions identical to other MeshToys (partitions.bin MD5
a039c66cd3488176037b616b7595fe72).

## Known limits vs upstream simple_room_server

Lean core for the size cap: login/ACL, 32-post cyclic queue
(151 chars/post, persisted to SPIFFS), signed-plain push with ACK
sync. Minimal admin CLI over the mesh (passwords, name, radio/tx
query — enough for the app Room Admin screens); no regions/scopes,
no telemetry or
status/access-list requests, no neighbour list. Contacts capped at 80
(shared cap; room clients live in the room instance's contacts table).
The two radios never transmit simultaneously (TX mutex defers via CAD
retry).

Source: MeshCore tree, env `LilyGO_TLoRa_Dual_room_companion_toy`,
variant `variants/lilygo_tlora_dual_room/`.
