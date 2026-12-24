#pragma once
// Serial provisioning for the Repeater+Companion toy: Improv Wi-Fi
// (ESP Web Tools auto-detects it after web-flashing), serial 'w'
// scan-and-pick, and the companion text CLI, all sharing UART0.
// Credentials are saved (companion prefs + meshtoy escrow) only after a
// successful connect; a wrong password restores the previous network.
class MyMesh;
void rcSerialBegin(MyMesh* companion);
void rcSerialLoop();
bool rcWifiTrialActive();
