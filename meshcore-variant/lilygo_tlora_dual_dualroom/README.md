# MeshCore Dual Room Server (MeshToy) — v0.1.0

Two independent MeshCore room servers on one LilyGO T-LoRa Dual board.
**No companion node, and no forwarding/bridging between the rooms.**

- **Radio 1 — Room 1.** Room-type adverts with optional location
  broadcast (zero-hop every 30 min, flood every 12 h, plus one of each
  shortly after boot and after a settings save). Clients log in with a
  password, post messages to the room, and the room syncs posts to
  other logged-in clients. Repeat/forwarding is **off**.
- **Radio 2 — Room 2.** Exactly the same, as a second, separate room:
  its own Ed25519 identity, name, regional profile, TX power, lat/lon,
  admin/guest passwords, client list and 32-post queue. Repeat is off
  here too. Put the rooms on different profiles (e.g. two regional
  presets) or the same one — they never relay for each other or for
  anyone else; each is a bulletin board, not a repeater.

Post to either room from the MeshCore app over the mesh (log in to the
room as you would any MeshCore room server). There is no app
connection to this board itself: no Bluetooth, no TCP 5000 companion
interface. Wi-Fi on the board is only for the dashboard, marketplace
and OTA below.

**Get the board:** [T-LoRa Dual at LilyGO](https://www.lilygo.cc/3cbm9h) — *affiliate link: buying through it supports this project at no extra cost to you.*

**Board docs:** [LilyGO T-LoRa Dual wiki](https://wiki.lilygo.cc/products/t-lora-series/t-lora-dual/) — official pinout, specs, and schematic.

<!-- TODO screenshot: docs/images/both-rooms-status.png — dashboard status cards for both rooms -->
![Both-room status](docs/images/both-rooms-status.png)

## Room passwords (per room)

Set in the dashboard settings (PIN-gated), independently for Room 1
and Room 2:

- **Admin password** — default `change-me` on both rooms. **Change
  both.** Admin login gets full permissions, including the Room Admin
  screens in the app. Leaving the dashboard field blank keeps the
  current admin password.
- **Guest password** — blank by default, and blank means **anyone
  can post** (upstream/app semantics). Set one to require that
  password to post; blank-password logins then read only.
  Admin login can always post and manage. Passwords can also be
  changed from the MeshCore app's Room Admin screen (admin login
  required), same as upstream — each room separately.

Passwords are max 15 characters, stored in each room's prefs on SPIFFS.

## Dashboard

`http://<board-ip>/` (no mDNS in this toy — it did not fit; use the IP
from the Improv result, serial log, or your router). Status cards for
both radios plus per-room stats (posts stored, clients, posted,
pushes), PIN-gated settings (default PIN 1234; Enter submits):
per-room name, profile (32 regional presets), TX power -9..+22 dBm,
lat/lon, location-share toggle, admin/guest passwords.
Marketplace/switching and OTA upload retained. `/json` reports both
rooms (`rooms[0]`/`rooms[1]`, `radios[0]`/`radios[1]`).

<!-- TODO screenshot: docs/images/settings.png — PIN-gated per-room settings incl. passwords -->
![Settings](docs/images/settings.png)

<!-- TODO screenshot: docs/images/marketplace.png — the MeshToys marketplace card in the dashboard -->
![The MeshToys marketplace card in the dashboard](docs/images/marketplace.png)

Do not transmit on 433/868 MHz profiles into the 915 MHz antenna path.
On serial-adapter power keep TX at 11 dBm or lower; 22 dBm needs a
real 5 V supply. Antennas before power.

## Wi-Fi setup

Improv (web flasher) or serial `w` scan-and-pick at 115200. Credentials
are saved only after a successful connect; a wrong password restores
the previous network and saves nothing. Serial also accepts text CLI
commands (`h` for help) acting on Room 2, which owns the Wi-Fi prefs.
Escrow (`meshtoy` NVS) is shared with the other MeshToys, so switching
to another toy carries the network with it.

## Identity files and switching toys

All files live on the shared SPIFFS partition and survive
switching/OTA (a factory flash at 0x0 wipes them):

- **Room 1** uses the `/rep_*` files (prefs, contacts; identity
  `/identity/_rep.id`) plus `/room_posts` — the same files as the Room+Companion toy's room and
  the Repeater+Companion toy's repeater. Switching between those toys
  and this one keeps Room 1's identity, name, profile, passwords and
  posts (coming from the repeater toy, its admin password field starts
  at the `change-me` default; the name/profile carry over).
- **Room 2** uses its own `/rm2_*` files (identity
  `/identity/_rm2.id`) plus `/room2_posts`, used by no other toy. The
  companion toys' identity/contacts (`/identity/_main.id`, prefs and
  contacts without a prefix) are untouched by this toy, so
  switching back to a companion toy finds them as you left them.
- Wi-Fi credentials are stored in Room 2's prefs and mirrored to the
  shared escrow; a companion toy switched in later adopts them from
  escrow if its own prefs have none.
- The dashboard PIN is this toy's own (NVS `multipass-dual-room`,
  default 1234) and does not carry over from the other toys.

## Bins

- `multipass-dual-room-v0.1.0-app.bin` — 1,298,976 B,
  SHA-256 07421e93d95be2beaeaed4422cd8e40c904d12f53a5638bb064e9ed0774bd7d1
  (OTA / app-slot flash; headroom 1,024 B under the 1,300,000 B cap)
- `multipass-dual-room-v0.1.0.bin` — 1,364,512 B,
  SHA-256 b06d99945316b03cf31994987237d6f7c0f441dc5d5ba4f10ad258d65516d9d2
  (flash at 0x0; wipes NVS — Wi-Fi, settings, identities)

Marker `meshtoy:multipass-dual-room rev:0.1.0` (once). The rev string
derives from one define (`variants/lilygo_tlora_dual_dualroom/meshtoy_rev.h`)
shared by the marker, dashboard, Improv and the admin CLI `ver`.
Partitions identical to other MeshToys (partitions.bin MD5
a039c66cd3488176037b616b7595fe72).

## Known limits vs upstream simple_room_server

Lean core for the size cap, per room: login/ACL, 32-post cyclic queue
(151 chars/post, persisted to SPIFFS), signed-plain push with ACK
sync. Minimal admin CLI over the mesh (passwords, name, radio/tx
query — enough for the app Room Admin screens); no regions/scopes,
no telemetry or status/access-list requests, no neighbour list.
Contacts capped at 80 per room (room clients live in that room's
contacts table). No group channels and no companion offline queue
(both trimmed to fit the second room's posts queue in DRAM — neither
is used without a companion). No mDNS. The two radios never transmit
simultaneously (TX mutex defers via CAD retry).

Source: MeshCore tree, env `LilyGO_TLoRa_Dual_dual_room_toy`,
variant `variants/lilygo_tlora_dual_dualroom/`.
