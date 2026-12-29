# MeshCore Repeater + Companion (MeshToy) — v0.2.3

Two independent MeshCore nodes on one LilyGO T-LoRa Dual board.
**No forwarding/bridging between the radios.**

- **Radio 1 — Repeater.** Locked to a chosen regional profile, repeat
  (flood/direct forwarding) always on, repeater-type adverts with
  optional location broadcast (zero-hop every 30 min, flood every 12 h,
  plus one of each shortly after boot and after settings save).
  Since v0.2.0 it also answers admin login/CLI and MeshBud-style bot
  commands (below).
- **Radio 2 — Companion.** Normal MeshCore companion node; the phone
  app connects over Wi-Fi IP, TCP port 5000 (not Bluetooth). Repeat is
  forced off on this radio.

Each role has its own Ed25519 identity, name, profile, TX power and
lat/lon. Companion identity/contacts/channels use the same SPIFFS
files as the MeshCore Companion toy, so they survive switching/OTA.
Repeater files are `/rep_*` in the same SPIFFS. Settings survive OTA.

**Get the board:** [T-LoRa Dual at LilyGO](https://www.lilygo.cc/3cbm9h) — *affiliate link: buying through it supports this project at no extra cost to you.*

**Board docs:** [LilyGO T-LoRa Dual wiki](https://wiki.lilygo.cc/products/t-lora-series/t-lora-dual/) — official pinout, specs, and schematic.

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
crash. v0.1.5 makes Enter submit the PIN unlock in the dashboard.
v0.2.0 adds the repeater admin login/CLI and bot; PIN-gated settings
gain the admin password field and bot/Public/#test toggles, and
`/json` reports bot stats (`bot.answered`, toggles). v0.2.1 fixes a
dashboard JavaScript syntax error (missing quote in the switch
timeout message) that left the page stuck at "starting…". v0.2.2
PIN-gates `/flash`, `/flash-upload` and `/switch` behind the same
unlocked session as settings (unauthenticated requests get 401;
unlock on the dashboard first), and labels Radio 1 "Repeater / Bot"
in settings. v0.2.3 adds companion automatic adverts (below) and
builds with `-fno-exceptions -fno-rtti` (~68 KB smaller; needs a
board soak before publishing).

![Settings](docs/images/settings.png)

<!-- TODO screenshot: docs/images/map-advert.png — repeater advert with location on the map -->
![Repeater map advert](docs/images/map-advert.png)

![The MeshToys marketplace card in the dashboard](docs/images/marketplace.png)

Do not transmit on 433/868 MHz profiles into the 915 MHz antenna path.
On serial-adapter power keep TX at 11 dBm or lower; 22 dBm needs a
real 5 V supply. Antennas before power.

**Automatic adverts (companion):** dashboard checkbox + interval
minutes (default off, 60 min, clamped 5-1440), persisted in the
companion prefs — the same store the other companion toys share, so
the setting follows the companion identity across a switch. When on:
first flood advert ~1 min after boot/enable, then every interval;
location included per the location-share setting.

## Repeater admin + bot (v0.2.0)

**Admin login/CLI.** Log in to the repeater from the MeshCore app like
a room server: admin password default `change-me` (change it in the
dashboard settings or with the CLI `password <new>`; persisted in the
repeater prefs — the same `/rep_*` store the Room toy uses, so the
password and sticky-admin contacts carry across a room/repeater
switch). Admin is sticky per identity. CLI (CLI_DATA/CLI_COMMAND,
`XX|` prefix reflected): `password <new>`, `set name <name>`,
`get name`, `get radio`, `get tx`, `ver`.

**Bot.** Listens on the **Public** channel, the **#test** hashtag
channel and **DMs to the repeater identity**; replies flood back on
the same channel/DM. Prefix `!` or `/` is optional, first word is
case-insensitive:

- `!test [phrase]` / `!t` — `<name> test ok hops=N path=AB>CD SNR x.x RSSI -xx`
- `!path` / `!decode` / `!route` — full path hashes + last-hop SNR/RSSI
- `!ping` — Pong + hops/SNR; `!hello`; `!help`
- `!dice [XdN]` (default 1d6), `!roll [max]` (default 100),
  `!magic8 <question>`

Rate limit: 1 reply / 10 s per source (Public, #test, DM) plus a 3 s
global floor; own messages and non-command chatter are ignored.
Dashboard toggles (PIN-gated, persisted): bot on/off, Public on/off,
#test on/off — DMs follow the bot toggle. DM senders must be in the
repeater's contacts: chat adverts auto-add (oldest non-favourite
evicted when full; admins are favourites and never evicted), so send
an advert first if a DM gets no reply. No `multitest` (did not fit
the 1,300,000 B cap alongside everything else).

## Wi-Fi setup

Improv (web flasher) or serial `w` scan-and-pick at 115200. Credentials
are saved only after a successful connect; a wrong password restores
the previous network and saves nothing. Serial also accepts companion
CLI commands (`h` for help). Escrow (`meshtoy` NVS) is shared with the
other MeshToys.

## Bins

- `multipass-repeater-companion-v0.2.3-app.bin` — 1,234,448 B,
  SHA-256 b33c4d875bb340bc6df52067b803e9d311d9c5ec27ed9bc9b469ec6cdd5b4381
  (OTA / app-slot flash; headroom 65,552 B under the 1,300,000 B cap)
- `multipass-repeater-companion-v0.2.3.bin` — 1,299,984 B,
  SHA-256 3569030442da2a13a433d87dee884bd93bfdea3baf1b00b152ec52ac9e2f4423
  (flash at 0x0; wipes NVS — Wi-Fi, settings, identities)

Marker `meshtoy:multipass-repeater-companion rev:0.2.3` (once).
Unpublished — board test first.
Partitions identical to other MeshToys (partitions.bin MD5
a039c66cd3488176037b616b7595fe72).

## Known limits vs a dedicated repeater

Admin login/CLI is the lean subset above (no neighbour list, region
scopes, stats replies or discovery responses) — it is a
companion-class node with repeat enabled and repeater adverts, not
the `simple_repeater` app. Bot replies are rate-limited (above) and
the last-hop RSSI is the most recent RX reading, so it can lag the
SNR (which is per-packet) if another packet lands first.
Contacts capped at 80, group channels 8, offline queue 16. The two
radios never transmit simultaneously (TX mutex defers via CAD retry).

Published 2026-12-24 as a MeshToys catalog toy — see the
[MeshToys catalog](https://github.com/chadodes/MeshToys) and the
[releases](https://github.com/chadodes/TLoRa-Dual-MeshCore/releases)
(companion sibling: the MeshCore Companion toy in the same repo).

Source: MeshCore tree, env `LilyGO_TLoRa_Dual_repeater_companion_toy`,
variant `variants/lilygo_tlora_dual_rc/`.
