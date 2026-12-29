// Improv Wi-Fi + serial 'w' scan-and-pick + text CLI on UART0.
// The CLI/WiFi prefs owner is Room 2's mesh (its /rm2_* prefs hold the
// WiFi credentials); escrow mirrors them for the other toys.
// Adapted from MultipassRelayStation-MC 0.9.4 (proven live 2026-12-22).
#include <Arduino.h>
#include <WiFi.h>
#include "rc_serial.h"
#include "meshtoy_rev.h"
#include "meshtoy_web.h"
#include <MyMesh.h>

static MyMesh* gCompanion = nullptr;

// ---- WiFi trial (save only after successful connect) --------------------
static bool trialPending = false;
static bool trialSawDown = false;
static bool trialFromImprov = false;
static uint32_t trialDeadlineMs = 0;
static String trialSsid, trialPass, oldSsid, oldPass;

bool rcWifiTrialActive() { return trialPending; }

static void wifiTrialStart(const String& ssid, const String& pass, bool fromImprov);
static void improvSendState(uint8_t s);
static void improvSendError(uint8_t e);
static void improvSendUrlResult();

static void wifiTrialStart(const String& ssid, const String& pass, bool fromImprov) {
  if (!trialPending) {
    NodePrefs* p = gCompanion->getNodePrefs();
    oldSsid = p->wifi_ssid;
    oldPass = p->wifi_pwd;
  }
  trialSsid = ssid;
  trialPass = pass;
  trialFromImprov = fromImprov;
  trialPending = true;
  trialSawDown = false;
  trialDeadlineMs = millis() + 15000;
  WiFi.disconnect();
  WiFi.begin(trialSsid.c_str(), trialPass.c_str());
}

static void wifiTrialService() {
  if (!trialPending) return;
  if (WiFi.status() != WL_CONNECTED) trialSawDown = true;
  if (trialSawDown && WiFi.status() == WL_CONNECTED &&
      WiFi.SSID() == trialSsid && (uint32_t)WiFi.localIP() != 0) {
    trialPending = false;
    NodePrefs* p = gCompanion->getNodePrefs();
    strncpy(p->wifi_ssid, trialSsid.c_str(), sizeof(p->wifi_ssid) - 1);
    p->wifi_ssid[sizeof(p->wifi_ssid) - 1] = 0;
    strncpy(p->wifi_pwd, trialPass.c_str(), sizeof(p->wifi_pwd) - 1);
    p->wifi_pwd[sizeof(p->wifi_pwd) - 1] = 0;
    p->wifi_enabled = 1;
    gCompanion->savePrefs();
    meshtoyEscrowWrite(trialSsid, trialPass);
    Serial.print(F("Wi-Fi connected: "));
    Serial.print(trialSsid);
    Serial.print(F(" "));
    Serial.println(WiFi.localIP());
    if (trialFromImprov) {
      improvSendState(0x04);   // provisioned
      improvSendUrlResult();
    }
    trialSsid = trialPass = oldSsid = oldPass = "";
    return;
  }
  if ((int32_t)(millis() - trialDeadlineMs) >= 0) {
    trialPending = false;
    Serial.println(F("Wi-Fi connect failed - previous network restored, nothing saved"));
    if (trialFromImprov) {
      improvSendError(0x03);   // unable to connect
      improvSendState(oldSsid.length() ? 0x04 : 0x02);
    }
    WiFi.disconnect();
    if (oldSsid.length()) WiFi.begin(oldSsid.c_str(), oldPass.c_str());
    trialSsid = trialPass = oldSsid = oldPass = "";
  }
}

// ---- scan list -----------------------------------------------------------
struct ScanEnt { char ssid[33]; int16_t rssi; bool auth; };
static ScanEnt scanList[15];
static uint8_t scanCount = 0;

static void collectScan() {
  scanCount = 0;
  int n = WiFi.scanNetworks();
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (!s.length()) continue;
    int16_t rssi = (int16_t)WiFi.RSSI(i);
    bool auth = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    int dup = -1;
    for (int j = 0; j < scanCount; j++)
      if (strcmp(scanList[j].ssid, s.c_str()) == 0) { dup = j; break; }
    if (dup >= 0) {
      if (rssi <= scanList[dup].rssi) continue;
      scanList[dup].rssi = rssi;
      scanList[dup].auth = auth;
      while (dup > 0 && scanList[dup].rssi > scanList[dup - 1].rssi) {
        ScanEnt t = scanList[dup];
        scanList[dup] = scanList[dup - 1];
        scanList[--dup] = t;
      }
      continue;
    }
    int pos = 0;
    while (pos < scanCount && scanList[pos].rssi >= rssi) pos++;
    if (pos >= 15) continue;
    for (int j = (scanCount < 15 ? scanCount : 14); j > pos; j--)
      scanList[j] = scanList[j - 1];
    strncpy(scanList[pos].ssid, s.c_str(), 32);
    scanList[pos].ssid[32] = 0;
    scanList[pos].rssi = rssi;
    scanList[pos].auth = auth;
    if (scanCount < 15) scanCount++;
  }
  WiFi.scanDelete();
}

// ---- Improv --------------------------------------------------------------
static const char kImprovHdr[] = "IMPROV";
static uint8_t impState = 0, impMatch = 0, impLen = 0, impPos = 0, impSum = 0;
static bool impBad = false;
static uint8_t impBuf[128];
static uint32_t impLastMs = 0;
static void serialChar(char ch);

static void improvSend(uint8_t type, const uint8_t* data, uint8_t len) {
  uint8_t sum = 0;
  for (int i = 0; i < 6; i++) { Serial.write((uint8_t)kImprovHdr[i]); sum += (uint8_t)kImprovHdr[i]; }
  Serial.write((uint8_t)0x01); sum += 0x01;
  Serial.write(type); sum += type;
  Serial.write(len); sum += len;
  for (int i = 0; i < len; i++) { Serial.write(data[i]); sum += data[i]; }
  Serial.write(sum);
}
static void improvSendState(uint8_t s) { improvSend(0x01, &s, 1); }
static void improvSendError(uint8_t e) { improvSend(0x02, &e, 1); }
static uint8_t improvState() {
  if (trialPending) return 0x03;                       // provisioning
  if (WiFi.status() == WL_CONNECTED) return 0x04;      // provisioned
  return 0x02;                                         // authorized, awaiting credentials
}
static void improvSendResult(uint8_t cmd, const char* const* strs, int n) {
  uint8_t buf[200];
  int pos = 0;
  buf[pos++] = cmd;
  for (int i = 0; i < n; i++) {
    int l = strlen(strs[i]);
    if (pos + 1 + l > (int)sizeof(buf)) break;
    buf[pos++] = (uint8_t)l;
    memcpy(buf + pos, strs[i], l);
    pos += l;
  }
  improvSend(0x04, buf, (uint8_t)pos);
}
static void improvSendUrlResult() {
  String url = "http://" + WiFi.localIP().toString() + "/";
  const char* s[1] = { url.c_str() };
  improvSendResult(0x01, s, 1);
}

static void improvRpc(const uint8_t* d, uint8_t len) {
  improvSendError(0x00);
  if (len < 1) { improvSendError(0x01); return; }
  uint8_t cmd = d[0];
  if (cmd == 0x01) {           // send Wi-Fi settings: [cmd][ssidLen][ssid][passLen][pass]
    if (len < 2) { improvSendError(0x01); return; }
    uint8_t sl = d[1];
    if (2 + sl + 1 > len) { improvSendError(0x01); return; }
    uint8_t pl = d[2 + sl];
    if (2 + sl + 1 + pl > len) { improvSendError(0x01); return; }
    String ssid, pass;
    for (int i = 0; i < sl; i++) ssid += (char)d[2 + i];
    for (int i = 0; i < pl; i++) pass += (char)d[3 + sl + i];
    improvSendState(0x03);
    Serial.println(F("improv: Wi-Fi settings received, connecting"));
    wifiTrialStart(ssid, pass, true);
  } else if (cmd == 0x02) {    // request current state
    uint8_t st = improvState();
    improvSendState(st);
    if (st == 0x04) improvSendUrlResult();
  } else if (cmd == 0x03) {    // device info
    const char* s[4] = {
      "MeshCore Dual Room Server (T-LoRa Dual)",
      MESHTOY_FW_REV,
      "ESP32-PICO-D4",
      gCompanion ? gCompanion->getNodeName() : "Multipass Room 2"
    };
    improvSendResult(0x03, s, 4);
  } else if (cmd == 0x04) {    // scan networks
    collectScan();
    for (int i = 0; i < scanCount; i++) {
      char rssi[8];
      snprintf(rssi, sizeof(rssi), "%d", scanList[i].rssi);
      const char* s[3] = { scanList[i].ssid, rssi, scanList[i].auth ? "YES" : "NO" };
      improvSendResult(0x04, s, 3);
    }
    improvSendResult(0x04, nullptr, 0);
  } else {
    improvSendError(0x02);     // unknown RPC
  }
}

static void impReset() { impState = 0; impMatch = 0; impPos = 0; impBad = false; }

static void improvFeed(uint8_t b) {
  impLastMs = millis();
  switch (impState) {
    case 0:
      if (b == (uint8_t)kImprovHdr[impMatch]) {
        if (impMatch == 0) impSum = 0;
        impSum += b;
        if (++impMatch == 6) impState = 1;
        return;
      }
      if (impMatch == 0) { serialChar((char)b); return; }
      {
        uint8_t m = impMatch;
        impReset();
        for (int i = 0; i < m; i++) serialChar(kImprovHdr[i]);
        improvFeed(b);
      }
      return;
    case 1:
      if (b == 0x01) { impSum += b; impState = 2; }
      else if ((b >= 0x20 && b < 0x7f) || b == '\r' || b == '\n') {
        impReset();
        for (int i = 0; i < 6; i++) serialChar(kImprovHdr[i]);
        serialChar((char)b);
      } else { impBad = true; impState = 2; }
      return;
    case 2:
      if (!impBad && b == 0x03) impSum += b; else impBad = true;
      impState = 3;
      return;
    case 3:
      impLen = b; impPos = 0;
      if (impBad || b > sizeof(impBuf)) impState = 6;
      else { impSum += b; impState = b ? 4 : 5; }
      return;
    case 4:
      impBuf[impPos++] = b;
      impSum += b;
      if (impPos >= impLen) impState = 5;
      return;
    case 5: {
      uint8_t sum = impSum, len = impLen;
      impReset();
      if (b == sum) improvRpc(impBuf, len);
      else improvSendError(0x01);
      return;
    }
    default:
      if (++impPos > impLen) { impReset(); improvSendError(0x01); }
      return;
  }
}

static void improvService() {
  if ((impState || impMatch) && millis() - impLastMs > 1000) {
    uint8_t st = impState, m = impMatch;
    impReset();
    if (st <= 1) {
      int n = (st == 1) ? 6 : m;
      for (int i = 0; i < n; i++) serialChar(kImprovHdr[i]);
    } else {
      improvSendError(0x01);
    }
  }
  wifiTrialService();
}

// ---- 'w' scan-and-pick + CLI line ----------------------------------------
static uint8_t wifiPrompt = 0;   // 1 = pick SSID, 2 = password
static String promptLine, npSsid;
static bool promptSwallowLf = false;
static String cliLine;

static bool promptLineChar(char ch, bool star) {
  if (ch == '\n') {
    if (promptSwallowLf) { promptSwallowLf = false; return false; }
    Serial.println();
    return true;
  }
  if (ch == '\r') { promptSwallowLf = true; Serial.println(); return true; }
  promptSwallowLf = false;
  if (ch == 0x08 || ch == 0x7f) {
    if (promptLine.length()) promptLine.remove(promptLine.length() - 1);
    return false;
  }
  promptLine += ch;
  if (star) Serial.print('*');
  return false;
}

static void wifiPromptPickPrompt() {
  if (scanCount) Serial.print(F("Number, SSID, or blank to cancel: "));
  else Serial.print(F("SSID (blank to cancel): "));
}

static void wifiPromptStart() {
  if (trialPending) {
    Serial.println(F("Wi-Fi setup in progress - try 'w' again shortly"));
    return;
  }
  wifiPrompt = 1;
  promptLine = "";
  promptSwallowLf = false;
  Serial.println(F("\nScanning Wi-Fi networks..."));
  collectScan();
  if (scanCount) {
    for (int i = 0; i < scanCount; i++)
      Serial.printf(" %2d) %s  %d dBm%s\n", i + 1, scanList[i].ssid,
                    scanList[i].rssi, scanList[i].auth ? " *" : "");
    Serial.println(F("(* = password required)"));
  } else {
    Serial.println(F("No networks found."));
  }
  wifiPromptPickPrompt();
}

static void wifiPromptChar(char ch) {
  if (!promptLineChar(ch, wifiPrompt == 2)) return;
  if (wifiPrompt == 1) {
    String line = promptLine;
    promptLine = "";
    if (!line.length()) {
      wifiPrompt = 0;
      Serial.println(F("Wi-Fi setup cancelled."));
      return;
    }
    bool digits = scanCount > 0;
    for (unsigned i = 0; i < line.length(); i++)
      if (!isdigit((unsigned char)line[i])) digits = false;
    if (digits) {
      long pick = line.toInt();
      if (pick < 1 || pick > scanCount) {
        Serial.println(F("No such entry."));
        wifiPromptPickPrompt();
        return;
      }
      npSsid = scanList[pick - 1].ssid;
      Serial.print(F("Selected: "));
      Serial.println(npSsid);
    } else {
      npSsid = line;
    }
    wifiPrompt = 2;
    Serial.print(F("Password (blank = open): "));
    return;
  }
  String pass = promptLine;
  promptLine = "";
  wifiPrompt = 0;
  Serial.print(F("Trying "));
  Serial.print(npSsid);
  Serial.println(F(" - saved only if it connects"));
  wifiTrialStart(npSsid, pass, false);
}

static void serialChar(char ch) {
  if (wifiPrompt) { wifiPromptChar(ch); return; }
  if (ch == '\r' || ch == '\n') {
    if (promptSwallowLf && ch == '\n') { promptSwallowLf = false; return; }
    promptSwallowLf = (ch == '\r');
    Serial.println();
    String line = cliLine;
    cliLine = "";
    line.trim();
    if (!line.length()) return;
    if (line == "w") { wifiPromptStart(); return; }
    if (line == "h" || line == "help") {
      Serial.println(F("w = WiFi setup (scan + pick); CLI commands act on Room 2 (set wifi.ssid ..., get radio, ...)"));
      Serial.println(F("Improv Wi-Fi provisioning is also accepted on this port."));
      return;
    }
    char reply[200];
    reply[0] = 0;
    if (gCompanion && gCompanion->cliCommand(line.c_str(), reply)) {
      if (reply[0]) { Serial.print(F("  -> ")); Serial.println(reply); }
    } else {
      Serial.println(F("  Error: unknown command (h for help)"));
    }
    return;
  }
  promptSwallowLf = false;
  if (ch == 0x08 || ch == 0x7f) {
    if (cliLine.length()) cliLine.remove(cliLine.length() - 1);
    return;
  }
  if (cliLine.length() < 160) cliLine += ch;
  Serial.print(ch);
}

void rcSerialBegin(MyMesh* companion) {
  gCompanion = companion;
  improvSendState(improvState());   // boot state packet for Improv clients
}

void rcSerialLoop() {
  while (Serial.available()) improvFeed((uint8_t)Serial.read());
  improvService();
}
