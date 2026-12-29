// MeshToys web interface for the MeshCore companion toy.
//
// A compact port of the MultipassRelayStation-MC dashboard's proven
// blocks (MeshToys SPEC v0.1 section 6): the toys.json catalog client
// (fetch + SPIFFS cache) and the firmware Switch (boot-flip to a toy in
// the idle slot, else flash the stored image into it). Differences from
// the station version: no settings PIN (v1 simplification - the page is
// open on the LAN, like the stations' stats), and the "partner" is any
// MeshToys toy, not one fixed protocol sibling.
//
// v0.1.3: marketplace downloads stream DIRECTLY into the idle app slot
// via the Update library instead of staging through the SPIFFS store -
// this build's SPIFFS tops out around 1.21 MB usable on the shared
// partition, below every catalog image (~1.28 MB), so store staging
// always failed with "store write failed". The store is now read-only
// here (a legacy /partner.bin may still be scanned and switch-flashed).
// Also new: the /flash manual OTA page (SPEC 6.8), the WiFi credential
// escrow + pre-switch prompt (SPEC 6.7), and the running-toy update
// callout on the marketplace card (SPEC 6.9).
//
// The companion's own DataStore also lives on the same "spiffs"
// partition (identity, contacts, prefs). The store file /partner.bin
// and the catalog cache /toys.json simply share the filesystem with it.

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <SPIFFS.h>
#include <FS.h>
#include "esp_ota_ops.h"
#include "esp_image_format.h"
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include "mbedtls/sha256.h"

#include "meshtoy_web.h"
#include <MyMesh.h>

#define FW_REV "0.1.6"

const char *meshtoyMarker();  // meshtoy_marker.cpp - keeps the marker linked

static WebServer webServer(80);
static MyMesh* gMesh = nullptr;
void meshtoyWebSetMesh(MyMesh* m) { gMesh = m; }
static bool webStarted = false;
static uint32_t gRebootDueMs = 0;

// Firmware-write state, shared by the download state machine, the
// /flash upload and /switch, so only one of them owns the Update
// library at a time. (Declared up here: /switch sits above the
// download section in this file.)
enum DlState : uint8_t { DL_IDLE, DL_START, DL_STREAM, DL_DONE, DL_ERROR };
static DlState gDlState = DL_IDLE;
static bool gUpActive = false;

static String jsonEscape(const String &in)
{
  String out;
  for (size_t i = 0; i < (size_t)in.length(); i++) {
    char c = in[i];
    if (c == '"' || c == '\\')
      out += '\\';
    if (c >= 32 && c < 127)
      out += c;
  }
  return out;
}

// ---- OTA slot helpers (from the stations) -------------------------------
static const esp_partition_t *otherAppPartition()
{
  const esp_partition_t *cur = esp_ota_get_running_partition();
  if (!cur)
    return nullptr;
  esp_partition_subtype_t want =
      cur->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0
          ? ESP_PARTITION_SUBTYPE_APP_OTA_1
          : ESP_PARTITION_SUBTYPE_APP_OTA_0;
  return esp_partition_find_first(ESP_PARTITION_TYPE_APP, want, nullptr);
}

static bool otherSlotValid()
{
  const esp_partition_t *o = otherAppPartition();
  if (!o)
    return false;
  esp_image_header_t hdr;
  if (esp_partition_read(o, 0, &hdr, sizeof(hdr)) != ESP_OK)
    return false;
  return hdr.magic == ESP_IMAGE_HEADER_MAGIC;
}

// ---- binary-safe marker scanners (from the stations) --------------------
// memcmp scans with a carry-overlap so a marker straddling a read
// boundary is still found, and the revision after the marker must look
// like a dotted version - a firmware must not match the search-string
// literal embedded in its own image.
static bool scanPartitionFor(const esp_partition_t *part, const String &prefix,
                             String &revOut)
{
  const size_t mlen = prefix.length();
  const size_t CH = 4096, KEEP = 64;
  static uint8_t buf[4096 + 64];
  size_t overlap = 0;
  for (uint32_t off = 0; off < part->size; off += CH) {
    size_t want = part->size - off;
    if (want > CH) want = CH;
    if (esp_partition_read(part, off, buf + overlap, want) != ESP_OK)
      return false;
    size_t total = overlap + want;
    size_t limit = (off + want >= part->size) ? total : (total > KEEP ? total - KEEP : 0);
    for (size_t i = 0; i + mlen <= limit; i++) {
      if (memcmp(buf + i, prefix.c_str(), mlen) == 0) {
        char v[20];
        size_t n = 0;
        for (size_t k = i + mlen; k < total && n < 19; k++) {
          char c = (char)buf[k];
          if ((c >= '0' && c <= '9') || c == '.') v[n++] = c; else break;
        }
        v[n] = 0;
        if (n > 0 && strchr(v, '.')) { revOut = v; return true; }
      }
    }
    overlap = total > KEEP ? KEEP : total;
    memmove(buf, buf + total - overlap, overlap);
  }
  return false;
}

static bool scanFileFor(File &f, const String &prefix, String &revOut)
{
  const size_t mlen = prefix.length();
  const size_t CH = 4096, KEEP = 64;
  static uint8_t buf[4096 + 64];
  size_t overlap = 0;
  uint32_t fsize = f.size();
  f.seek(0);
  while (f.position() < fsize) {
    size_t want = fsize - f.position();
    if (want > CH) want = CH;
    size_t got = f.read(buf + overlap, want);
    if (got == 0) return false;
    size_t total = overlap + got;
    size_t limit = (f.position() >= fsize) ? total : (total > KEEP ? total - KEEP : 0);
    for (size_t i = 0; i + mlen <= limit; i++) {
      if (memcmp(buf + i, prefix.c_str(), mlen) == 0) {
        char v[20];
        size_t n = 0;
        for (size_t k = i + mlen; k < total && n < 19; k++) {
          char c = (char)buf[k];
          if ((c >= '0' && c <= '9') || c == '.') v[n++] = c; else break;
        }
        v[n] = 0;
        if (n > 0 && strchr(v, '.')) { revOut = v; return true; }
      }
    }
    overlap = total > KEEP ? KEEP : total;
    memmove(buf, buf + total - overlap, overlap);
  }
  return false;
}

// A standalone app image is self-delimiting: walk the segment table
// and confirm the computed length matches the image size. A factory
// image fails (its first image is the ~40 KB bootloader). Same walk as
// the stations' fileImageOk, but reading back from a flash partition -
// used to verify a direct-to-slot download after Update.end().
static bool partitionImageOk(const esp_partition_t *part, uint32_t imgSize)
{
  if (!part || imgSize < 64 || imgSize > part->size) return false;
  uint8_t hdr[24];
  if (esp_partition_read(part, 0, hdr, sizeof(hdr)) != ESP_OK) return false;
  if (hdr[0] != 0xE9) return false;
  int segs = hdr[1];
  if (segs < 1 || segs > 32) return false;
  uint32_t len = 24, off = 24;
  for (int i = 0; i < segs; i++) {
    uint8_t sh[8];
    if (esp_partition_read(part, off, sh, sizeof(sh)) != ESP_OK) return false;
    uint32_t slen = sh[4] | (sh[5] << 8) | (sh[6] << 16) | ((uint32_t)sh[7] << 24);
    len += 8 + slen;
    if (len > imgSize) return false;
    off += 8 + slen;
  }
  len += 1;
  len = (len + 15) & ~15u;
  if (hdr[23]) len += 32;
  return imgSize >= len && imgSize - len <= 64;
}

// Incremental version of the same segment walk, fed chunk by chunk -
// used by the /flash upload so the image structure is fully validated
// BEFORE Update.end() commits the slot.
struct ImgWalk {
  uint8_t hdr[24];
  size_t hdrHave = 0;
  int segsLeft = -1;  // -1 while the 24-byte header is incomplete
  uint8_t sh[8];
  size_t shHave = 0;
  uint32_t segLeft = 0;  // payload bytes left in the current segment
  uint32_t computed = 0;
  bool hashAppended = false;
  bool bad = false;

  void feed(const uint8_t *p, size_t n)
  {
    while (n > 0 && !bad) {
      if (segsLeft < 0) {
        size_t take = sizeof(hdr) - hdrHave;
        if (take > n) take = n;
        memcpy(hdr + hdrHave, p, take);
        hdrHave += take; p += take; n -= take;
        if (hdrHave == sizeof(hdr)) {
          if (hdr[0] != 0xE9 || hdr[1] < 1 || hdr[1] > 32) { bad = true; return; }
          segsLeft = hdr[1];
          hashAppended = hdr[23] != 0;
          computed = sizeof(hdr);
        }
      } else if (segLeft > 0) {
        size_t take = segLeft;
        if (take > n) take = n;
        segLeft -= (uint32_t)take; p += take; n -= take;
      } else if (segsLeft > 0) {
        size_t take = sizeof(sh) - shHave;
        if (take > n) take = n;
        memcpy(sh + shHave, p, take);
        shHave += take; p += take; n -= take;
        if (shHave == sizeof(sh)) {
          segLeft = sh[4] | (sh[5] << 8) | (sh[6] << 16) | ((uint32_t)sh[7] << 24);
          computed += 8 + segLeft;
          if (computed > 1310720) { bad = true; return; }
          segsLeft--;
          shHave = 0;
        }
      } else {
        return;  // trailing bytes (checksum/alignment/hash): length-checked in valid()
      }
    }
  }

  bool valid(uint32_t received) const
  {
    if (bad || segsLeft != 0 || segLeft != 0 || shHave != 0) return false;
    uint32_t len = computed + 1;
    len = (len + 15) & ~15u;
    if (hashAppended) len += 32;
    return received >= len && received - len <= 64;
  }
};

// Update.end() points the boot config at the freshly written slot.
// Installs here are two-step by design (write, then Switch), so put
// the boot config back on the running firmware right away; /switch
// flips it again when the user asks.
static void restoreBootToRunning()
{
  const esp_partition_t *run = esp_ota_get_running_partition();
  if (run) esp_ota_set_boot_partition(run);
}

// ---- WiFi credential escrow (SPEC 6.7) -------------------------------------
static bool escrowPresent()
{
  Preferences p;
  if (!p.begin("meshtoy", true)) return false;
  bool has = p.getString("wssid", "").length() > 0;
  p.end();
  return has;
}

static void escrowWrite(const String &ssid, const String &pass)
{
  Preferences p;
  if (!p.begin("meshtoy", false)) return;
  p.putString("wssid", ssid);
  p.putString("wpass", pass);
  p.end();
}

void meshtoyEscrowMirror(const char *ssid, const char *pass)
{
  static bool done = false;
  if (done) return;
  done = true;
  if (!ssid || !ssid[0]) return;
  Preferences p;
  if (!p.begin("meshtoy", false)) return;
  String curS = p.getString("wssid", "");
  String curP = p.getString("wpass", "");
  if (curS != ssid || curP != (pass ? pass : "")) {
    p.putString("wssid", ssid);
    p.putString("wpass", pass ? pass : "");
    Serial.println("WiFi creds escrowed");
  }
  p.end();
}

// ---- MeshToys catalog state ----------------------------------------------
static const char kToyId[] = "meshcore-companion";
static const char kManifestUrl[] =
    "https://raw.githubusercontent.com/chadodes/MeshToys/main/toys.json";
static const char kProfileName[] = "tlora-dual-1280";
#define MAX_TOYS 12
#define PARTNER_FILE "/partner.bin"
#define MANIFEST_FILE "/toys.json"

struct ToyEntry {
  String id, name, desc, version, url, sha, marker;
  uint32_t size = 0;
  bool base = false;
};

static ToyEntry gToys[MAX_TOYS];
static int gToyCount = -1;  // -1 = not parsed yet
static String gManifestError;
static String gManifestUpdated;
static String gSlotRev[MAX_TOYS];
static String gStoreToyId, gStoreToyRev;
static uint32_t gToyScanMs = 0;

static bool parseManifest();
static void toysScan(bool force);

// ---- switch state ---------------------------------------------------------
// "Partner" here means any switchable MeshToys image: the founding
// stations carry multipass-proto: markers, toys carry meshtoy: markers.
// The catalog scan identifies either; the built-in prefix table is the
// fallback when no catalog is cached yet.
static const char *const kSwitchPrefixes[] = {
    "multipass-proto:meshtastic rev:",
    "multipass-proto:meshcore rev:",
    "meshtoy:meshcore-companion rev:",
};

static bool pSlotPartner = false, pStored = false;
static String pSlotRev, pStoredRev;
static uint32_t pStoredSize = 0;
static uint32_t pScanMs = 0;

static void partnerScan(bool force)
{
  if (!force && pScanMs && millis() - pScanMs < 30000) return;
  pScanMs = millis();
  pSlotPartner = false;
  pStored = false;
  pStoredSize = 0;
  pSlotRev = "";
  pStoredRev = "";
  const esp_partition_t *other = otherAppPartition();
  if (gToyCount < 0) parseManifest();
  if (gToyCount > 0) {
    toysScan(true);
    for (int i = 0; i < gToyCount; i++)
      if (gSlotRev[i].length()) { pSlotPartner = true; pSlotRev = gSlotRev[i]; break; }
    if (gStoreToyId.length()) { pStored = true; pStoredRev = gStoreToyRev; }
  }
  if (other && otherSlotValid() && !pSlotPartner) {
    for (size_t p = 0; p < sizeof(kSwitchPrefixes) / sizeof(kSwitchPrefixes[0]); p++)
      if (scanPartitionFor(other, kSwitchPrefixes[p], pSlotRev)) { pSlotPartner = true; break; }
  }
  if (SPIFFS.exists(PARTNER_FILE)) {
    File f = SPIFFS.open(PARTNER_FILE, "r");
    if (f) {
      pStoredSize = f.size();
      if (!pStored) {
        for (size_t p = 0; p < sizeof(kSwitchPrefixes) / sizeof(kSwitchPrefixes[0]); p++) {
          f.seek(0);
          if (scanFileFor(f, kSwitchPrefixes[p], pStoredRev)) { pStored = true; break; }
        }
      }
      f.close();
    }
  }
}

static void handleSwitch()
{
  if (gUpActive || gDlState == DL_START || gDlState == DL_STREAM) {
    webServer.send(409, "application/json",
                   "{\"error\":\"a firmware write is in progress\"}");
    return;
  }
  partnerScan(true);
  const esp_partition_t *other = otherAppPartition();
  if (other && pSlotPartner) {
    if (esp_ota_set_boot_partition(other) == ESP_OK) {
      webServer.send(200, "application/json", "{\"ok\":true}");
      gRebootDueMs = millis() + 1200;
    } else {
      webServer.send(500, "application/json", "{\"error\":\"boot flip failed\"}");
    }
    return;
  }
  if (pStored) {
    File f = SPIFFS.open(PARTNER_FILE, "r");
    if (f) {
      size_t sz = f.size();
      bool ok = Update.begin(sz, U_FLASH);
      static uint8_t buf[1024];
      while (ok && f.available()) {
        size_t n = f.read(buf, sizeof(buf));
        if (Update.write(buf, n) != n) ok = false;
      }
      f.close();
      if (ok && Update.end(true)) {
        webServer.send(200, "application/json", "{\"ok\":true}");
        gRebootDueMs = millis() + 1500;
        return;
      }
      Update.abort();
    }
    webServer.send(500, "application/json",
                   "{\"error\":\"flash from store failed - current firmware untouched\"}");
    return;
  }
  if (other && otherSlotValid()) {
    if (esp_ota_set_boot_partition(other) == ESP_OK) {
      webServer.send(200, "application/json", "{\"ok\":true}");
      gRebootDueMs = millis() + 1200;
    } else {
      webServer.send(500, "application/json", "{\"error\":\"boot flip failed\"}");
    }
    return;
  }
  webServer.send(400, "application/json",
                 "{\"error\":\"no toy firmware in the other slot\"}");
}

// ---- catalog parsing (from the stations) ----------------------------------
static int verCmp(const String &a, const String &b)
{
  int pa[4] = {0, 0, 0, 0}, pb[4] = {0, 0, 0, 0};
  int n = 0;
  for (size_t i = 0; i <= a.length() && n < 4; i++) {
    if (i == a.length() || a[i] == '.') n++;
    else if (a[i] >= '0' && a[i] <= '9') pa[n] = pa[n] * 10 + (a[i] - '0');
  }
  n = 0;
  for (size_t i = 0; i <= b.length() && n < 4; i++) {
    if (i == b.length() || b[i] == '.') n++;
    else if (b[i] >= '0' && b[i] <= '9') pb[n] = pb[n] * 10 + (b[i] - '0');
  }
  for (int i = 0; i < 4; i++)
    if (pa[i] != pb[i]) return pa[i] > pb[i] ? 1 : -1;
  return 0;
}

static String jsonStr(const String &obj, const char *key)
{
  String pat = String("\"") + key + "\"";
  int p = obj.indexOf(pat);
  if (p < 0) return "";
  int c = obj.indexOf(':', p + pat.length());
  if (c < 0) return "";
  int q1 = obj.indexOf('"', c);
  if (q1 < 0) return "";
  int q2 = obj.indexOf('"', q1 + 1);
  if (q2 < 0) return "";
  return obj.substring(q1 + 1, q2);
}

static long jsonInt(const String &obj, const char *key)
{
  String pat = String("\"") + key + "\"";
  int p = obj.indexOf(pat);
  if (p < 0) return 0;
  int c = obj.indexOf(':', p + pat.length());
  if (c < 0) return 0;
  size_t i = c + 1;
  while (i < obj.length() && obj[i] == ' ') i++;
  long v = 0;
  while (i < obj.length() && obj[i] >= '0' && obj[i] <= '9') {
    v = v * 10 + (obj[i] - '0');
    i++;
  }
  return v;
}

static bool parseManifest()
{
  gToyCount = 0;
  gManifestError = "";
  File f = SPIFFS.open(MANIFEST_FILE, "r");
  if (!f) {
    gManifestError = "no catalog cached yet - Refresh needs internet";
    return false;
  }
  String s = f.readString();
  f.close();
  if (s.indexOf("\"schema\":1") < 0 && s.indexOf("\"schema\": 1") < 0) {
    gManifestError = "unsupported catalog schema";
    return false;
  }
  if (s.indexOf(kProfileName) < 0) {
    gManifestError = "catalog targets a different partition profile";
    return false;
  }
  gManifestUpdated = jsonStr(s, "updated");
  int pos = s.indexOf("\"toys\"");
  if (pos < 0) {
    gManifestError = "catalog has no toys list";
    return false;
  }
  int i = pos;
  while (gToyCount < MAX_TOYS) {
    int open = s.indexOf('{', i);
    if (open < 0) break;
    int depth = 0, close = -1;
    for (int k = open; k < (int)s.length(); k++) {
      if (s[k] == '{') depth++;
      else if (s[k] == '}' && --depth == 0) { close = k; break; }
    }
    if (close < 0) break;
    String obj = s.substring(open, close + 1);
    ToyEntry &t = gToys[gToyCount];
    t.id = jsonStr(obj, "id");
    t.name = jsonStr(obj, "name");
    t.desc = jsonStr(obj, "description");
    t.version = jsonStr(obj, "version");
    t.url = jsonStr(obj, "url");
    t.sha = jsonStr(obj, "sha256");
    t.marker = jsonStr(obj, "marker");
    t.size = (uint32_t)jsonInt(obj, "size");
    t.base = obj.indexOf("\"base\":true") >= 0 || obj.indexOf("\"base\": true") >= 0;
    if (t.id.length() && t.url.length() && t.marker.length()) gToyCount++;
    i = close + 1;
  }
  if (!gToyCount) gManifestError = "catalog parsed but lists no usable toys";
  return gToyCount > 0;
}

static void toysScan(bool force)
{
  if (!force && gToyScanMs && (int32_t)(millis() - gToyScanMs) < 30000) return;
  gToyScanMs = millis();
  const esp_partition_t *other = otherAppPartition();
  for (int i = 0; i < gToyCount; i++) {
    gSlotRev[i] = "";
    if (other && gToys[i].marker.length())
      scanPartitionFor(other, gToys[i].marker + " rev:", gSlotRev[i]);
  }
  gStoreToyId = "";
  gStoreToyRev = "";
  File f = SPIFFS.open(PARTNER_FILE, "r");
  if (f) {
    for (int i = 0; i < gToyCount; i++) {
      f.seek(0);
      String r;
      if (scanFileFor(f, gToys[i].marker + " rev:", r)) {
        gStoreToyId = gToys[i].id;
        gStoreToyRev = r;
        break;
      }
    }
    f.close();
  }
}

// ---- verified download state machine ---------------------------------------
// v0.1.3: the stream goes straight into the idle app slot via Update
// (no SPIFFS staging - see the header comment). Verification order:
// size + incremental SHA-256 BEFORE Update.end() is called, then the
// written slot is read back for the structure walk and the identity
// marker. Update.end() flips the boot config, so it is restored to
// the running firmware immediately; /switch performs the real flip.
// (DlState and gDlState are declared at the top of this file.)
static String gDlId, gDlError;
static uint32_t gDlReceived = 0, gDlTotal = 0, gDlLastMs = 0;
static ToyEntry *gDlToy = nullptr;
static WiFiClientSecure gDlSec;
static HTTPClient gDlHttp;
static WiFiClient *gDlStream = nullptr;
static mbedtls_sha256_context gDlSha;

static void dlFail(const String &why)
{
  if (gDlState == DL_STREAM) {
    mbedtls_sha256_free(&gDlSha);
    if (Update.isRunning()) Update.abort();
  }
  gDlError = why;
  gDlState = DL_ERROR;
  gDlHttp.end();
  gDlStream = nullptr;
}

static void dlFinish()
{
  gDlHttp.end();
  gDlStream = nullptr;
  unsigned char digest[32];
  mbedtls_sha256_finish(&gDlSha, digest);
  mbedtls_sha256_free(&gDlSha);
  char hex[65];
  for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", digest[i]);
  hex[64] = 0;
  String why;
  if (gDlReceived != gDlToy->size) why = "size mismatch";
  else if (gDlToy->sha != hex) why = "SHA-256 mismatch";
  if (why.length()) {  // never commit a slot write that failed checks
    if (Update.isRunning()) Update.abort();
    gDlState = DL_ERROR;
    gDlError = why;
    return;
  }
  if (!Update.end(true)) {
    restoreBootToRunning();
    gDlState = DL_ERROR;
    gDlError = "slot commit failed";
    return;
  }
  restoreBootToRunning();  // Update.end() armed the new slot; Switch decides
  const esp_partition_t *other = otherAppPartition();
  String rev;
  if (!partitionImageOk(other, gDlToy->size)) why = "image structure check failed";
  else if (!scanPartitionFor(other, gDlToy->marker + " rev:", rev) ||
           rev != gDlToy->version)
    why = "identity marker mismatch";
  if (why.length()) {
    gDlState = DL_ERROR;
    gDlError = why;
    return;
  }
  partnerScan(true);
  gToyScanMs = 0;
  toysScan(true);
  gDlState = DL_DONE;
}

static void dlService()
{
  if (gDlState == DL_START) {
    if (!gDlToy) {
      gDlState = DL_ERROR;
      gDlError = "internal error";
      return;
    }
    gDlSec.setInsecure();
    if (!gDlHttp.begin(gDlSec, gDlToy->url)) {
      gDlState = DL_ERROR;
      gDlError = "bad download URL";
      return;
    }
    gDlHttp.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    gDlHttp.addHeader("User-Agent", "MeshToys-Base/1.0");
    int code = gDlHttp.GET();
    if (code != 200) {
      gDlHttp.end();
      gDlState = DL_ERROR;
      gDlError = "HTTP " + String(code);
      return;
    }
    int len = gDlHttp.getSize();
    if (len > 0 && (uint32_t)len != gDlToy->size) {
      gDlHttp.end();
      gDlState = DL_ERROR;
      gDlError = "size mismatch";
      return;
    }
    gDlTotal = gDlToy->size;
    gDlStream = gDlHttp.getStreamPtr();
    const esp_partition_t *other = otherAppPartition();
    const esp_partition_t *upd = esp_ota_get_next_update_partition(nullptr);
    if (!other || !upd || upd != other || gDlToy->size > other->size) {
      gDlHttp.end();
      gDlState = DL_ERROR;
      gDlError = "no idle slot for the install";
      return;
    }
    if (!Update.begin(gDlToy->size, U_FLASH)) {
      gDlHttp.end();
      gDlState = DL_ERROR;
      gDlError = "cannot start the slot write";
      return;
    }
    mbedtls_sha256_init(&gDlSha);
    mbedtls_sha256_starts(&gDlSha, 0);
    gDlReceived = 0;
    gDlLastMs = millis();
    gDlState = DL_STREAM;
    return;
  }
  if (gDlState == DL_STREAM) {
    static uint8_t buf[2048];
    int avail = gDlStream ? gDlStream->available() : 0;
    if (avail > 0) {
      int want = avail > (int)sizeof(buf) ? (int)sizeof(buf) : avail;
      int n = gDlStream->read(buf, want);
      if (n > 0) {
        if (Update.write(buf, (size_t)n) != (size_t)n) {
          dlFail("slot write failed");
          return;
        }
        mbedtls_sha256_update(&gDlSha, buf, n);
        gDlReceived += n;
        gDlLastMs = millis();
      }
    }
    if (gDlReceived >= gDlToy->size) {
      dlFinish();
      return;
    }
    if ((int32_t)(millis() - gDlLastMs) > 20000) {
      dlFail("download stalled");
      return;
    }
    if (!gDlHttp.connected() && (!gDlStream || gDlStream->available() <= 0))
      dlFail("connection lost");
  }
}

// ---- HTTP handlers ----------------------------------------------------------
static void handleToys()
{
  if (gToyCount < 0) parseManifest();
  toysScan(false);
  String j = "{\"ok\":true";
  if (gManifestError.length())
    j += ",\"error\":\"" + jsonEscape(gManifestError) + "\"";
  j += ",\"updated\":\"" + jsonEscape(gManifestUpdated) + "\"";
  j += ",\"fetched\":";
  j += SPIFFS.exists(MANIFEST_FILE) ? "true" : "false";
  j += ",\"download\":{\"state\":\"";
  switch (gDlState) {
    case DL_START: j += "start"; break;
    case DL_STREAM: j += "stream"; break;
    case DL_DONE: j += "done"; break;
    case DL_ERROR: j += "error"; break;
    default: j += "idle";
  }
  j += "\",\"id\":\"" + jsonEscape(gDlId) + "\",\"received\":" + String(gDlReceived) +
       ",\"total\":" + String(gDlTotal) + ",\"error\":\"" + jsonEscape(gDlError) + "\"}";
  j += ",\"store\":{\"toy\":\"" + jsonEscape(gStoreToyId) + "\",\"rev\":\"" +
       jsonEscape(gStoreToyRev) + "\"}";
  j += ",\"toys\":[";
  for (int i = 0; i < gToyCount; i++) {
    ToyEntry &t = gToys[i];
    if (i) j += ",";
    j += "{\"id\":\"" + jsonEscape(t.id) + "\",\"name\":\"" + jsonEscape(t.name) +
         "\",\"desc\":\"" + jsonEscape(t.desc) + "\",\"version\":\"" + t.version +
         "\",\"size\":" + String(t.size) + ",\"base\":" + (t.base ? "true" : "false");
    String st = "none";
    if (t.id == kToyId) st = "running";
    else if (gSlotRev[i].length()) st = "installed";
    j += ",\"status\":\"" + st + "\",\"installedRev\":\"" + gSlotRev[i] + "\"";
    j += ",\"staged\":";
    j += (gStoreToyId == t.id) ? "true" : "false";
    j += ",\"update\":";
    bool upd = false;
    if (t.id == kToyId) upd = verCmp(t.version, FW_REV) > 0;
    else if (gSlotRev[i].length()) upd = verCmp(t.version, gSlotRev[i]) > 0;
    j += upd ? "true" : "false";
    j += "}";
  }
  j += "]}";
  webServer.send(200, "application/json", j);
}

static void handleToysRefresh()
{
  if (gDlState == DL_START || gDlState == DL_STREAM) {
    webServer.send(409, "application/json", "{\"error\":\"a download is running\"}");
    return;
  }
  WiFiClientSecure sec;
  sec.setInsecure();
  HTTPClient http;
  if (!http.begin(sec, kManifestUrl)) {
    webServer.send(500, "application/json", "{\"error\":\"bad catalog URL\"}");
    return;
  }
  http.addHeader("User-Agent", "MeshToys-Base/1.0");
  int code = http.GET();
  if (code != 200) {
    http.end();
    webServer.send(502, "application/json",
                   "{\"error\":\"catalog fetch failed, HTTP " + String(code) + "\"}");
    return;
  }
  String body = http.getString();
  http.end();
  File f = SPIFFS.open("/toys.tmp", "w");
  if (!f) {
    webServer.send(500, "application/json", "{\"error\":\"cannot cache the catalog\"}");
    return;
  }
  f.print(body);
  f.close();
  SPIFFS.remove(MANIFEST_FILE);
  SPIFFS.rename("/toys.tmp", MANIFEST_FILE);
  gToyCount = -1;
  gToyScanMs = 0;
  if (parseManifest()) {
    webServer.send(200, "application/json", "{\"ok\":true}");
  } else {
    webServer.send(200, "application/json",
                   "{\"error\":\"" + jsonEscape(gManifestError) + "\"}");
  }
}

static void handleToyDownload()
{
  if (gToyCount < 0) parseManifest();
  if (gUpActive) {
    webServer.send(409, "application/json", "{\"error\":\"a flash upload is running\"}");
    return;
  }
  if (gDlState == DL_START || gDlState == DL_STREAM) {
    webServer.send(409, "application/json", "{\"error\":\"a download is already running\"}");
    return;
  }
  String id = webServer.arg("id");
  for (int i = 0; i < gToyCount; i++) {
    if (gToys[i].id == id) {
      gDlToy = &gToys[i];
      gDlId = id;
      gDlError = "";
      gDlReceived = 0;
      gDlTotal = gToys[i].size;
      gDlState = DL_START;
      webServer.send(200, "application/json", "{\"ok\":true}");
      return;
    }
  }
  webServer.send(404, "application/json", "{\"error\":\"unknown toy\"}");
}

// ---- /flash: manual OTA back door (SPEC 6.8) --------------------------------
static bool gUpOk = false;
static String gUpError;
static uint32_t gUpReceived = 0;
static ImgWalk gUpWalk;

static void flashAbort(const String &why)
{
  if (Update.isRunning()) Update.abort();
  gUpActive = false;
  if (!gUpError.length()) gUpError = why;
}

static void handleFlashUploadData()
{
  HTTPUpload &up = webServer.upload();
  if (up.status == UPLOAD_FILE_START) {
    gUpOk = false;
    gUpError = "";
    gUpReceived = 0;
    gUpWalk = ImgWalk();
    gUpActive = false;
    if (gDlState == DL_START || gDlState == DL_STREAM) {
      gUpError = "a marketplace download is running";
      return;
    }
    const esp_partition_t *other = otherAppPartition();
    const esp_partition_t *upd = esp_ota_get_next_update_partition(nullptr);
    if (!other || !upd || upd != other) {
      gUpError = "no idle slot available";
      return;
    }
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      gUpError = "cannot start the slot write";
      return;
    }
    gUpActive = true;
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (!gUpActive) return;
    const esp_partition_t *other = otherAppPartition();
    if (gUpReceived == 0 && up.currentSize > 0 && up.buf[0] != 0xE9) {
      flashAbort("not an ESP32 app image (bad magic byte)");
      return;
    }
    if (!other || gUpReceived + up.currentSize > other->size) {
      flashAbort("image is larger than the idle slot");
      return;
    }
    gUpWalk.feed(up.buf, up.currentSize);
    if (gUpWalk.bad) {
      flashAbort("image structure check failed");
      return;
    }
    if (Update.write(up.buf, up.currentSize) != up.currentSize) {
      flashAbort("slot write failed");
      return;
    }
    gUpReceived += up.currentSize;
  } else if (up.status == UPLOAD_FILE_END) {
    if (!gUpActive) return;
    gUpActive = false;
    if (!gUpWalk.valid(gUpReceived)) {
      flashAbort("image structure check failed");
      return;
    }
    if (!Update.end(true)) {
      restoreBootToRunning();
      gUpError = "slot commit failed";
      return;
    }
    restoreBootToRunning();  // booting it is /switch's job, not the upload's
    gUpOk = true;
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    flashAbort("upload aborted");
  }
}

static String flashPageHead()
{
  return String(
      "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
      "<title>Manual flash - MeshToys</title><style>"
      "body{margin:0;font-family:system-ui,sans-serif;background:#0A1120;color:#E8EEF7}"
      ".w{max-width:640px;margin:0 auto;padding:18px 14px}"
      ".c{background:#101A30;border:1px solid #24457F;border-radius:14px;padding:14px 16px}"
      "p{color:#8FA3C8;line-height:1.55}"
      ".btn{background:#A9D92B;color:#0A1120;border:0;font-weight:800;padding:8px 16px;border-radius:8px}"
      "a{color:#2BB7C6}</style></head><body><div class=\"w\">");
}

static void handleFlashPage()
{
  const esp_partition_t *other = otherAppPartition();
  String slot = other ? String(other->label) : String("?");
  String kb = other ? String(other->size / 1024) : String("0");
  String h = flashPageHead();
  h += "<section class=\"c\"><h2 style=\"margin-top:0\">Manual flash (back door)</h2>"
       "<p>Writes the file <b>directly into the idle app slot (" +
       slot + ", " + kb +
       " KB)</b> - a back door past the marketplace: no marker checks, "
       "only a valid image that fits. Running firmware untouched; boot "
       "it with Switch on the "
       "<a href=\"/\">main page</a>.</p>"
       "<form method=\"POST\" action=\"/flash-upload\" enctype=\"multipart/form-data\">"
       "<p><input type=\"file\" name=\"firmware\" accept=\".bin\"></p>"
       "<p><button class=\"btn\" type=\"submit\">Upload &amp; write idle slot</button></p>"
       "</form></section></div></body></html>";
  webServer.send(200, "text/html", h);
}

static void handleFlashUploadDone()
{
  const esp_partition_t *other = otherAppPartition();
  String slot = other ? String(other->label) : String("?");
  String h = flashPageHead();
  if (gUpOk) {
    h += "<section class=\"c\"><h2 style=\"margin-top:0\">Written to " + slot +
         "</h2><p>" + String(gUpReceived) +
         " bytes written and structure-checked. Boot it with "
         "Switch on the <a href=\"/\">main page</a>.</p></section>";
  } else {
    h += "<section class=\"c\"><h2 style=\"margin-top:0\">Flash failed</h2><p>" +
         jsonEscape(gUpError.length() ? gUpError : String("no file received")) +
         ". The running firmware is untouched.</p>"
         "<p><a href=\"/flash\">Try again</a></p></section>";
  }
  h += "</div></body></html>";
  webServer.send(200, "text/html", h);
}

// ---- credential escrow endpoint (SPEC 6.7) -----------------------------------
static void handleEscrow()
{
  String ssid = webServer.arg("ssid");
  String pass = webServer.arg("pass");
  if (!ssid.length()) {
    webServer.send(400, "application/json", "{\"error\":\"ssid required\"}");
    return;
  }
  escrowWrite(ssid, pass);
  webServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleAutoAdv() {
  if (gMesh && webServer.hasArg("aa")) {
    NodePrefs* p = gMesh->getNodePrefs();
    p->auto_advert = webServer.arg("aa") == "1" ? 1 : 0;
    p->auto_advert_min = constrain(webServer.arg("aam").toInt(), 5, 1440);
    gMesh->savePrefs();
  }
  webServer.send(200, "application/json", "{\"ok\":true}");
}

static void handleJson()
{
  String j = "{";
  j += "\"rev\":\"" FW_REV "\",";
  j += "\"toy\":\"" + String(kToyId) + "\",";
  j += "\"escrow\":";
  j += escrowPresent() ? "true," : "false,";
  uint32_t up = millis() / 1000;
  j += "\"uptimeSec\":" + String(up) + ",";
  char upBuf[32];
  snprintf(upBuf, sizeof(upBuf), "%ud %02u:%02u:%02u", up / 86400,
           (up / 3600) % 24, (up / 60) % 60, up % 60);
  j += "\"uptime\":\"" + String(upBuf) + "\",";
  uint32_t heapFree = ESP.getFreeHeap(), heapTotal = ESP.getHeapSize();
  j += "\"freeHeap\":" + String(heapFree) + ",";
  j += "\"heapTotal\":" + String(heapTotal) + ",";
  j += "\"wifi\":{\"ssid\":\"" + jsonEscape(WiFi.SSID()) + "\",\"ip\":\"";
  j += WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("");
  j += "\",\"rssi\":" + String(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0) + "},";
  const esp_partition_t *run = esp_ota_get_running_partition();
  j += "\"ota\":{\"slot\":\"" + String(run ? run->label : "?") +
       "\",\"otherValid\":" + String(otherSlotValid() ? "true" : "false") +
       "},";
  if (gMesh) j += "\"aa\":" + String(gMesh->getNodePrefs()->auto_advert) +
                   ",\"aam\":" + String(gMesh->getNodePrefs()->auto_advert_min) + ",";
  partnerScan(false);
  j += "\"partner\":{\"slotPartner\":" +
       String(pSlotPartner ? "true" : "false") + ",\"slotRev\":\"" + pSlotRev +
       "\",\"slotValid\":" + String(otherSlotValid() ? "true" : "false") +
       ",\"stored\":" + String(pStored ? "true" : "false") +
       ",\"storedRev\":\"" + pStoredRev + "\",\"storedSize\":" +
       String(pStoredSize) + "}";
  j += "}";
  webServer.send(200, "application/json", j);
}

// ---- the page ----------------------------------------------------------------
static const char kPage[] PROGMEM = R"PAGE(<!DOCTYPE html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>MeshCore Companion</title>
<style>
:root{--lime:#A9D92B;--cyan:#2BB7C6;--ink:#E8EEF7;--mut:#8FA3C8;--bg:#0A1120;--card:#101A30;--line:#24457F}
*{box-sizing:border-box}
body{margin:0;font-family:system-ui,sans-serif;background:var(--bg);color:var(--ink)}
.wrap{max-width:860px;margin:0 auto;padding:18px 14px 40px}
header{display:flex;align-items:center;gap:10px;flex-wrap:wrap}
h1{font-size:1.35rem;margin:0}
.badge,.pill{border:1px solid var(--lime);color:var(--lime);border-radius:999px;padding:2px 10px}
.badge{font-size:.72rem;font-weight:700}
.pill{font-size:.78rem}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:14px 16px;margin-top:14px}
.card h2{margin:0 0 8px;font-size:1.05rem}
.ex{color:var(--mut);font-size:.86rem;line-height:1.5}
.btn{background:var(--lime);color:#0A1120;border:0;font-weight:800;padding:8px 16px;border-radius:8px;cursor:pointer;font-size:.9rem}
.btn.ghost{background:transparent;color:var(--cyan);border:1px solid var(--cyan)}
.btn:disabled{opacity:.45;cursor:default}
.row{display:flex;gap:10px;align-items:center;flex-wrap:wrap}
input{background:var(--bg);border:1px solid var(--line);color:var(--ink);border-radius:8px;padding:8px 10px;font-size:.9rem}
.bar{height:8px;background:var(--line);border-radius:4px;margin-top:8px}
.bar i{display:block;height:100%;width:0%;background:var(--lime);border-radius:4px}
footer{margin-top:26px;color:var(--mut);font-size:.8rem}
a{color:var(--cyan)}
</style></head><body>
<div class="wrap">
<header><h1>MeshCore Companion</h1><span class="badge">MESHTOY</span>
<span class="pill" id="stLine">starting&hellip;</span></header>

<section class="card">
<h2>Automatic adverts</h2>
<div class="row"><label class="ex"><input id="aa" type="checkbox"> Automatic adverts every
<input id="aam" type="number" min="5" max="1440" value="60" style="width:70px"> min</label>
<button id="aasave" class="btn">Save</button><span id="aamsg" class="ex"></span></div>
<p class="ex">Flood advert with location per app location-share setting; first ~1 min after boot/enable.</p>
</section>

<section class="card">
<h2>Firmware switch</h2>
<p class="ex" id="swinfo">&mdash;</p>
<div class="row"><button id="swbtn" class="btn">Switch</button><span id="swmsg" class="ex"></span></div>
<p class="ex">Switching boots the firmware in the other app slot, fully
offline. No lock in v1; this page is open to the LAN.</p>
</section>

<section class="card" id="escard" style="display:none">
<h2>WiFi credentials needed</h2>
<p class="ex">The firmware you switch to may have no WiFi credentials of
its own. Enter the network - it adopts these from the shared escrow
on first boot.</p>
<div class="row"><input id="esid" type="text" placeholder="WiFi SSID" autocomplete="off">
<input id="espw" type="password" placeholder="WiFi password"></div>
<div class="row" style="margin-top:10px"><button id="essave" class="btn">Save &amp; continue</button>
<button id="escancel" class="btn ghost">Cancel</button><span id="esmsg" class="ex"></span></div>
</section>

<section class="card">
<h2>Marketplace</h2>
<p class="ex" id="ownline"></p>
<div class="row"><button id="ownbtn" class="btn" style="display:none">Update</button></div>
<p class="ex" id="mpinfo"></p>
<div id="mptoys"></div>
<div class="row" style="margin-top:10px"><button id="mprefresh" class="btn ghost">Refresh catalog</button><span id="mpmsg" class="ex"></span></div>
<div id="mpbarwrap" style="display:none" class="bar"><i id="mpbar"></i></div>
</section>

<footer>MeshCore companion toy rev <span id="revV">&mdash;</span> &middot; JSON at <a href="/json">/json</a> &middot; manual flash at <a href="/flash">/flash</a> &middot; MeshToys by Chad Ringstrom 2026</footer>
</div>
<script>
function $(i){return document.getElementById(i)}
function poll(){
fetch("/json").then(function(r){return r.json()}).then(function(j){
$("revV").textContent=j.rev;
window.gEscrow=j.escrow; window.gOwnRev=j.rev;
$("stLine").textContent="rev "+j.rev+" \u00B7 up "+j.uptime+" \u00B7 "+(j.wifi.ip?("WiFi "+j.wifi.ip+" \u00B7 "+j.wifi.rssi+" dBm"):"WiFi \u2014")+" \u00B7 heap "+Math.round(j.freeHeap/1024)+" KB";
var p=j.partner, t="";
if(p.slotPartner) t="Other slot: MeshToys firmware rev "+(p.slotRev||"?")+". Switch boots it.";
else if(p.slotValid) t="Other slot: unmarked firmware. Switch boots it.";
else t="Nothing to switch to yet - download a toy below.";
$("swinfo").textContent=t;
if(j.aa!=null&&!window.aaSet){window.aaSet=1;$("aa").checked=!!j.aa;$("aam").value=j.aam||60;}
}).catch(function(){});
}
let gPending=null;
function withEscrow(fn){
if(window.gEscrow){ fn(); return; }
gPending=fn; $("escard").style.display=""; $("esmsg").textContent="";
}
$("essave").onclick=async function(){
const s=$("esid").value.trim(); if(!s){ $("esmsg").textContent="Enter an SSID first."; return; }
$("esmsg").textContent="Saving\u2026";
try{ const r=await mpPost("/escrow",{ssid:s,pass:$("espw").value});
if(r.ok){ window.gEscrow=true; $("escard").style.display="none"; const f=gPending; gPending=null; if(f) f(); }
else $("esmsg").textContent=r.error||"Could not save the credentials.";
}catch(e){ $("esmsg").textContent="Request failed."; }
};
$("escancel").onclick=function(){ $("escard").style.display="none"; gPending=null; };
function doSwitch(){
$("swmsg").textContent="Switching\u2026";
fetch("/switch",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:""})
.then(r=>r.text().then(t=>({st:r.status,t:t})))
.catch(()=>({st:0,t:""}))
.then(res=>{
if(res.st>=400){var m="Switch failed (HTTP "+res.st+").";try{m=JSON.parse(res.t).error||m;}catch(e){}$("swmsg").textContent=m;return;}
$("swmsg").textContent="Switch sent - waiting\u2026";
var n=0,dn=false,iv=setInterval(()=>{
n++;
fetch("/json").then(r=>r.json()).then(j=>{
if(dn){clearInterval(iv);$("swmsg").textContent="Switched - now running "+(j.toy||j.station||"the other firmware")+" rev "+(j.rev||"?")+". Reloading\u2026";setTimeout(()=>location.reload(),2500);}
else if(n>=12){clearInterval(iv);$("swmsg").textContent="Switch did not take. Try again.";}
}).catch(()=>{dn=true;if(n>=16){clearInterval(iv);$("swmsg").textContent="Device did not come back - check the serial console.";}});
},1500);
});
}
$("swbtn").onclick=function(){
if(!confirm("Switch firmware now? The device reboots into it.")) return;
withEscrow(doSwitch);
};
let mpTimer=null;
let gAutoSwitch=false;
async function mpPost(u,o){ const r=await fetch(u,{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:new URLSearchParams(o).toString()}); return r.json(); }
async function loadToys(){ try{ const j=await (await fetch("/toys")).json(); renderToys(j); }catch(e){} }
function renderToys(j){
const info=$("mpinfo"), box=$("mptoys"); if(!info||!box) return;
if(j.error) info.textContent="Catalog: "+j.error;
else if(j.fetched) info.textContent="Catalog from the MeshToys repo"+(j.updated?(" (updated "+j.updated+")"):"")+".";
else info.textContent="No catalog cached yet - tap Refresh catalog.";
const dl=j.download||{state:"idle"};
const busy=(dl.state==="start"||dl.state==="stream");
const own=(j.toys||[]).filter(function(t){return t.status==="running"})[0];
const ol=$("ownline"), ob=$("ownbtn");
if(own){
ol.textContent="Currently running "+own.name+" v"+(window.gOwnRev||own.version)+(own.update?(" \u2014 update available (v"+own.version+")"):" \u2014 up to date");
ob.style.display=own.update?"":"none"; ob.disabled=busy;
ob.textContent="Update to v"+own.version;
ob.onclick=function(){ if(!confirm("Download v"+own.version+", then reboot into it?")) return; withEscrow(function(){ gAutoSwitch=true; dlToy(own.id); }); };
}
box.innerHTML="";
(j.toys||[]).forEach(function(t){
const d=document.createElement("div");
d.style.cssText="border:1px solid var(--line);border-radius:10px;padding:10px 12px;margin-top:8px";
const h=document.createElement("div");
const nm=document.createElement("b"); nm.textContent=t.name+" v"+t.version+" \u00B7 "+(t.size/1024).toFixed(0)+" KB"; h.appendChild(nm);
const st=document.createElement("span"); st.style.cssText="float:right;font-weight:700";
if(t.status==="running"){ st.textContent=t.update?"Running \u00B7 update v"+t.version+" available":"Running now \u00B7 up to date"; st.style.color="var(--lime)"; }
else if(t.status==="installed"){ st.textContent="In the other slot (rev "+t.installedRev+")"+(t.update?" \u00B7 update v"+t.version:""); st.style.color="var(--cyan)"; }
else { st.textContent="Not installed"; st.style.color="var(--mut)"; }
h.appendChild(st); d.appendChild(h);
const ds=document.createElement("p"); ds.className="ex"; ds.textContent=t.desc; d.appendChild(ds);
const b=document.createElement("button"); b.className="btn"; b.textContent=(t.status==="installed"&&t.update)?"Download update":"Download";
b.disabled=busy;
b.onclick=function(){ dlToy(t.id); };
d.appendChild(b);
if(t.status==="installed"){const lb=document.createElement("button");lb.className="btn";lb.textContent="Launch";lb.style.marginLeft="8px";lb.disabled=busy;lb.onclick=function(){if(confirm("Launch "+t.name+" v"+t.installedRev+"?"))withEscrow(function(){$("mpmsg").textContent="Launching\u2026";doSwitch();});};d.appendChild(lb);}
box.appendChild(d);
});
const bw=$("mpbarwrap"), bar=$("mpbar");
if(busy){ bw.style.display=""; const pct=dl.total?Math.floor(100*dl.received/dl.total):0; bar.style.width=pct+"%"; $("mpmsg").textContent="Downloading "+(dl.id||"")+" \u2026 "+pct+"%"; if(!mpTimer) mpTimer=setInterval(loadToys,2000); }
else { bw.style.display="none"; if(mpTimer){ clearInterval(mpTimer); mpTimer=null; }
if(dl.state==="error"){ $("mpmsg").textContent="Download failed: "+(dl.error||"unknown"); gAutoSwitch=false; }
else if(dl.state==="done"){ if(gAutoSwitch){ gAutoSwitch=false; $("mpmsg").textContent="Installed - switching\u2026"; doSwitch(); } else $("mpmsg").textContent="Installed in the other slot - Launch boots it."; } }
}
async function dlToy(id){ $("mpmsg").textContent="Starting download\u2026"; try{ const r=await mpPost("/toy-download",{id:id}); if(r.ok){ if(!mpTimer) mpTimer=setInterval(loadToys,2000); loadToys(); } else $("mpmsg").textContent=r.error||"Could not start the download."; }catch(e){ $("mpmsg").textContent="Request failed."; } }
$("mprefresh").onclick=async function(){ $("mpmsg").textContent="Fetching catalog\u2026"; try{ const r=await mpPost("/toys-refresh",{}); if(r.ok){ $("mpmsg").textContent="Catalog refreshed."; loadToys(); } else $("mpmsg").textContent=r.error||"Refresh failed."; }catch(e){ $("mpmsg").textContent="Request failed. Try again."; } };
$("aasave").onclick=async function(){try{const r=await mpPost("/autoadv",{aa:$("aa").checked?"1":"0",aam:$("aam").value});$("aamsg").textContent=r.ok?"Saved.":"Save failed.";}catch(e){$("aamsg").textContent="Request failed.";}};
poll(); loadToys(); setInterval(poll,5000);
</script>
</body></html>)PAGE";

static void handleRoot()
{
  webServer.send_P(200, "text/html", kPage);
}

// ---- entry points --------------------------------------------------------------
void meshtoyWebBegin()
{
  if (webStarted) return;
  webStarted = true;
  (void)meshtoyMarker();  // reference the identity marker so it stays linked
  WiFi.setHostname("meshtoy");
  if (MDNS.begin("meshtoy")) {
    MDNS.addService("http", "tcp", 80);
  }
  webServer.on("/", handleRoot);
  webServer.on("/json", handleJson);
  webServer.on("/autoadv", HTTP_POST, handleAutoAdv);
  webServer.on("/toys", handleToys);
  webServer.on("/toys-refresh", HTTP_POST, handleToysRefresh);
  webServer.on("/toy-download", HTTP_POST, handleToyDownload);
  webServer.on("/switch", HTTP_POST, handleSwitch);
  webServer.on("/escrow", HTTP_POST, handleEscrow);
  webServer.on("/flash", handleFlashPage);
  webServer.on("/flash-upload", HTTP_POST, handleFlashUploadDone,
               handleFlashUploadData);
  // Bare 404 for anything else: a leftover dashboard tab from another
  // firmware polling this address otherwise spams the serial log with
  // "request handler not found" dozens of times a second.
  webServer.onNotFound([]() { webServer.send(404, "text/plain", ""); });
  webServer.begin();
  Serial.println("MeshToys web: meshtoy.local");
}

void meshtoyWebLoop()
{
  if (!webStarted) return;
  webServer.handleClient();
  dlService();
  if (gRebootDueMs && (int32_t)(millis() - gRebootDueMs) >= 0) {
    delay(60);
    ESP.restart();
  }
}
