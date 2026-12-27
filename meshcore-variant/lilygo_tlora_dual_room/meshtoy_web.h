#pragma once

// MeshToys web interface for the MeshCore companion toy: a small web
// server (port 80) with the MeshToys marketplace client and the firmware
// Switch action, ported from the MultipassRelayStation-MC dashboard.
// Only compiled into the companion toy env (MESHTOY_COMPANION).
//
// meshtoyWebBegin() is idempotent - call it once WiFi is connected; it
// sets the "meshtoy" hostname, starts mDNS (meshtoy.local) and the web
// server. meshtoyWebLoop() services HTTP clients, the marketplace
// download state machine and the deferred reboot after a Switch.
class MyMesh;
void rcWebSetMeshes(MyMesh* repeater, MyMesh* companion);
void meshtoyEscrowWrite(const String& ssid, const String& pass);
void meshtoyWebBegin();
void meshtoyWebLoop();

// MeshToys credential escrow (SPEC section 6.7): mirror the companion's
// active WiFi credentials into the shared NVS namespace "meshtoy" so a
// firmware switched in later can adopt them. Called from the companion's
// loop once WiFi is connected; only the first call each boot does work.
void meshtoyEscrowMirror(const char *ssid, const char *pass);
