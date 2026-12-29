#pragma once
// Serial provisioning for the Dual Room toy: Improv Wi-Fi
// (ESP Web Tools auto-detects it after web-flashing), serial 'w'
// scan-and-pick, and the Room 2 text CLI, all sharing UART0.
// Credentials are saved (Room 2 prefs + meshtoy escrow) only after a
// successful connect; a wrong password restores the previous network.
class MyMesh;
void rcSerialBegin(MyMesh* room2);
void rcSerialLoop();
bool rcWifiTrialActive();
