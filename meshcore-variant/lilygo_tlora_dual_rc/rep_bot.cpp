// Repeater admin login/CLI + MeshBud-style offline bot for the
// Repeater+Companion toy (v0.2.0). Radio 1 only; the companion on
// Radio 2 is untouched.
//
// Admin: ANON_REQ login with the admin password (NodePrefs.password,
// persisted in /rep_prefs.json, default "change-me", dashboard-settable),
// sticky admin flag (0x20, same bit the room toy uses, so an admin
// contact stays admin across a room<->repeater switch), then
// TXT_TYPE_CLI_DATA / CLI_COMMAND admin CLI. Adapted from room_core.cpp.
//
// Bot: listens on the Public channel, the #test hashtag channel and
// DMs to the repeater identity. Channel keys: Public is the well-known
// 16-byte PSK; hashtag channels use the first 16 bytes of
// sha256("#test") (docs/companion_protocol.md, verified against the
// doc's example key 9cd8fcf2...). Replies flood back on the same
// channel / as a DM. Rate limit: 1 reply / 10 s / source (Public,
// #test, DM) plus a 3 s global floor. Own messages and non-command
// chatter are ignored.
#include <Arduino.h>
#include <Mesh.h>
#include <helpers/TxtDataHelpers.h>
#include <MyMesh.h>
#include "rep_bot.h"
#include "meshtoy_rev.h"

#define FLAG_ADMIN 0x20
#define FLAG_READONLY 0x40  // room toy's read-only bit: auto-added chat
                            // contacts carry it so they cannot post to
                            // the room toy without logging in first
#define BOT_ON 1
#define BOT_PUBLIC 2
#define BOT_TEST 4

static uint32_t answered = 0;
static uint32_t lastReplyMs[3] = {(uint32_t)-10000, (uint32_t)-10000, (uint32_t)-10000};  // Public, #test, DM
static uint32_t lastAnyMs = (uint32_t)-3000;
static int8_t lastRssi = 0;  // from logRxRaw: RSSI of most recent RX

uint32_t repBotAnswered() { return answered; }
void repNoteRxRssi(float rssi) { lastRssi = (int8_t)rssi; }

void repBegin(MyMesh* m) {
  // Public channel (well-known PSK, docs/companion_protocol.md)
  static const uint8_t pubKey[16] = {0x8b,0x33,0x87,0xe9,0xc5,0xcd,0xea,0x6a,
                                     0xc9,0xe5,0xed,0xba,0xa1,0x15,0xcd,0x72};
  ChannelDetails ch;
  memset(&ch, 0, sizeof(ch));
  strcpy(ch.name, "Public");
  memcpy(ch.channel.secret, pubKey, 16);
  m->setChannel(0, ch);
  // #test hashtag channel: secret = first 16 bytes of sha256("#test")
  memset(&ch, 0, sizeof(ch));
  strcpy(ch.name, "#test");
  mesh::Utils::sha256(ch.channel.secret, 16, (const uint8_t*)"#test", 5);
  m->setChannel(1, ch);
}

// ---- admin login (ANON_REQ) ----------------------------------------------
void repOnAnon(MyMesh* m, mesh::Packet* pkt, const mesh::Identity& sender,
               uint8_t* data, size_t len) {
  if (pkt->getPayloadType() != PAYLOAD_TYPE_ANON_REQ || len < 9) return;
  uint32_t senderTs;
  memcpy(&senderTs, data, 4);
  data[len] = 0;
  const char* pw = (const char*)&data[8];
  NodePrefs* prefs = m->getNodePrefs();
  ContactInfo* client = m->lookupContactByPubKey(sender.pub_key, PUB_KEY_SIZE);
  bool admin = (prefs->password[0] && strcmp(pw, prefs->password) == 0) ||
               (pw[0] == 0 && client && (client->flags & FLAG_ADMIN));
  if (!admin) return;  // wrong password: no response (upstream behaviour)
  if (!client) {
    ContactInfo c;
    memset(&c, 0, sizeof(c));
    c.id = sender;
    c.type = ADV_TYPE_CHAT;
    c.out_path_len = OUT_PATH_UNKNOWN;
    if (!m->addContact(c)) return;
    client = m->lookupContactByPubKey(sender.pub_key, PUB_KEY_SIZE);
    if (!client) return;
  }
  if (pw[0] == 0 && senderTs < client->last_advert_timestamp) return;  // replay guard (blank/sticky login only; password is proof)
  client->last_advert_timestamp = senderTs;
  client->flags = (client->flags | FLAG_ADMIN | 0x01) & ~FLAG_READONLY;  // sticky + favourite (never evicted)
  client->lastmod = m->getRTCClock()->getCurrentTime();
  if (pkt->isRouteFlood()) client->out_path_len = OUT_PATH_UNKNOWN;
  m->markContactsDirty();

  uint8_t reply[13];
  uint32_t now = m->getRTCClock()->getCurrentTimeUnique();
  memcpy(reply, &now, 4);
  reply[4] = 0;  // RESP_SERVER_LOGIN_OK
  reply[5] = 0;
  reply[6] = 1;  // admin
  reply[7] = 3;  // permissions
  m->getRNG()->random(&reply[8], 4);
  reply[12] = 1;  // FIRMWARE_VER_LEVEL
  const uint8_t* sec = client->getSharedSecret(m->self_id);
  if (pkt->isRouteFlood()) {
    mesh::Packet* path = m->createPathReturn(sender, sec, pkt->path, pkt->path_len,
                                             PAYLOAD_TYPE_RESPONSE, reply, 13);
    if (path) m->sendFlood(path, 300, pkt->getPathHashSize());
  } else {
    mesh::Packet* r = m->createDatagram(PAYLOAD_TYPE_RESPONSE, sender, sec, reply, 13);
    if (r) {
      if (client->out_path_len != OUT_PATH_UNKNOWN)
        m->sendDirect(r, client->out_path, client->out_path_len, 300);
      else
        m->sendFlood(r, 300, pkt->getPathHashSize());
    }
  }
}

// ---- admin CLI -------------------------------------------------------------
void repOnCLI(MyMesh* m, const ContactInfo& from, const char* cmd, char* reply) {
  if (!(from.flags & FLAG_ADMIN)) return;
  while (*cmd == ' ') cmd++;
  if (strlen(cmd) > 4 && cmd[2] == '|') { memcpy(reply, cmd, 3); reply += 3; cmd += 3; }
  NodePrefs* prefs = m->getNodePrefs();
  if (strncmp(cmd, "password ", 9) == 0) {
    strncpy(prefs->password, cmd + 9, 15); prefs->password[15] = 0;
    m->savePrefs();
    sprintf(reply, "password now: %s", prefs->password);
  } else if (strncmp(cmd, "set name ", 9) == 0) {
    strncpy(prefs->node_name, cmd + 9, sizeof(prefs->node_name) - 1);
    prefs->node_name[sizeof(prefs->node_name) - 1] = 0;
    m->savePrefs(); strcpy(reply, "OK");
  } else if (strncmp(cmd, "get name", 8) == 0)
    sprintf(reply, "> %s", prefs->node_name);
  else if (strncmp(cmd, "get radio", 9) == 0)
    sprintf(reply, "> %.3f,%g,%u,%u", prefs->freq, prefs->bw, prefs->sf, prefs->cr);
  else if (strncmp(cmd, "get tx", 6) == 0)
    sprintf(reply, "> %d", prefs->tx_power_dbm);
  else if (strncmp(cmd, "ver", 3) == 0)
    strcpy(reply, "Repeater+Companion v" MESHTOY_FW_REV);
  else
    strcpy(reply, "Unknown command");
}

// ---- bot -------------------------------------------------------------------
static uint32_t randBelow(MyMesh* m, uint32_t n) {
  uint32_t v;
  m->getRNG()->random((uint8_t*)&v, 4);
  return n ? v % n : 0;
}
// "AB>CD" path hashes (truncated with ".." to fit), or "direct"
static void fmtPath(mesh::Packet* pkt, char* out, int cap) {
  int hops = pkt->getPathHashCount(), hs = pkt->getPathHashSize();
  if (!pkt->isRouteFlood() || hops == 0) { strcpy(out, "direct"); return; }
  int pos = 0;
  for (int i = 0; i < hops; i++) {
    if (pos + hs * 2 + 4 > cap) { strcpy(out + pos, ".."); return; }
    if (i) out[pos++] = '>';
    for (int b = 0; b < hs; b++)
      pos += sprintf(out + pos, "%02X", pkt->path[i * hs + b]);
  }
  out[pos] = 0;
}
static void fmtSnr(mesh::Packet* pkt, char* out) {  // pkt->_snr is SNR*4
  int s = pkt->_snr;
  sprintf(out, "%s%d.%d", s < 0 ? "-" : "", abs(s) / 4, (abs(s) % 4) * 25 / 10);
}

// Build a bot reply for a command, or return false if not a command.
// text is the message body (sender prefix already stripped for channels).
static bool botReply(MyMesh* m, mesh::Packet* pkt, const char* text, char* out, int cap) {
  while (*text == ' ') text++;
  if (*text == '!' || *text == '/') text++;
  char tok[12];
  int ti = 0;
  while (text[ti] && ti < 11 && text[ti] != ' ')
    { tok[ti] = tolower((uint8_t)text[ti]); ti++; }
  tok[ti] = 0;
  const char* arg = text + ti;
  while (*arg == ' ') arg++;
  int hops = pkt->isRouteFlood() ? pkt->getPathHashCount() : 0;
  char path[96], snr[12];
  fmtPath(pkt, path, sizeof(path));
  fmtSnr(pkt, snr);
  const char* name = m->getNodePrefs()->node_name;

  if (!strcmp(tok, "t") || !strcmp(tok, "test")) {
    if (*arg)
      snprintf(out, cap, "%s test ok \"%.40s\" hops=%d path=%s SNR %s RSSI %d",
               name, arg, hops, path, snr, lastRssi);
    else
      snprintf(out, cap, "%s test ok hops=%d path=%s SNR %s RSSI %d",
               name, hops, path, snr, lastRssi);
  } else if (!strcmp(tok, "path") || !strcmp(tok, "decode") || !strcmp(tok, "route")) {
    snprintf(out, cap, "%s path hops=%d %s SNR %s RSSI %d",
             name, hops, path, snr, lastRssi);
  } else if (!strcmp(tok, "ping")) {
    snprintf(out, cap, "Pong from %s hops=%d SNR %s", name, hops, snr);
  } else if (!strcmp(tok, "hello")) {
    snprintf(out, cap, "Hello from %s! hops=%d (!help)", name, hops);
  } else if (!strcmp(tok, "help")) {
    snprintf(out, cap, "%s: !test !path !ping !dice [XdN] !roll [max] !magic8 <q> !hello", name);
  } else if (!strcmp(tok, "dice")) {
    int n = 1, sides = 6;
    const char* d = strchr(arg, 'd');
    if (!d) d = strchr(arg, 'D');
    if (d) { n = atoi(arg); sides = atoi(d + 1); }
    else if (*arg) sides = atoi(arg);
    if (n < 1) n = 1; if (n > 10) n = 10;
    if (sides < 2) sides = 6; if (sides > 1000) sides = 1000;
    int pos = snprintf(out, cap, "%dd%d:", n, sides), total = 0;
    for (int i = 0; i < n; i++) {
      int r = 1 + (int)randBelow(m, sides);
      total += r;
      pos += snprintf(out + pos, cap - pos, " %d", r);
    }
    snprintf(out + pos, cap - pos, " = %d", total);
  } else if (!strcmp(tok, "roll")) {
    long mx = atol(arg);
    if (mx < 2) mx = 100;
    if (mx > 1000000) mx = 1000000;
    snprintf(out, cap, "Rolled %lu (1-%ld)", 1 + (unsigned long)randBelow(m, mx), mx);
  } else if (!strcmp(tok, "magic8")) {
    static const char* ans[] = {"Yes, definitely", "Most likely", "Signs point to yes",
      "Ask again later", "Cannot predict now", "Don't count on it", "My reply is no",
      "Very doubtful"};
    if (!*arg) snprintf(out, cap, "!magic8 <question>");
    else snprintf(out, cap, "Magic 8: %s", ans[randBelow(m, 8)]);
  } else {
    return false;
  }
  return true;
}

static bool rateOk(int src) {
  uint32_t now = millis();
  if (now - lastReplyMs[src] < 10000 || now - lastAnyMs < 3000) return false;
  lastReplyMs[src] = now;
  lastAnyMs = now;
  return true;
}

void repOnChannel(MyMesh* m, const mesh::GroupChannel& channel, mesh::Packet* pkt,
                  const char* text) {
  uint8_t flags = m->getNodePrefs()->bot_flags;
  int idx = m->findChannelIdx(channel);
  if (!(flags & BOT_ON) || idx < 0 || idx > 1) return;
  if (idx == 0 && !(flags & BOT_PUBLIC)) return;
  if (idx == 1 && !(flags & BOT_TEST)) return;
  // channel text is "<sender>: <msg>"; strip the sender, ignore our own
  const char* colon = strstr(text, ": ");
  if (!colon) return;
  int slen = colon - text;
  const char* name = m->getNodePrefs()->node_name;
  if (slen == (int)strlen(name) && strncmp(text, name, slen) == 0) return;
  char reply[160];
  if (!botReply(m, pkt, colon + 2, reply, sizeof(reply))) return;
  if (!rateOk(idx)) return;
  // flood back on the same channel, "<name>: <reply>" like the app
  uint8_t temp[5 + 192];
  uint32_t ts = m->getRTCClock()->getCurrentTimeUnique();
  memcpy(temp, &ts, 4);
  temp[4] = 0;  // TXT_TYPE_PLAIN
  int len = snprintf((char*)temp + 5, sizeof(temp) - 5, "%s: %s", name, reply);
  mesh::Packet* p = m->createGroupDatagram(PAYLOAD_TYPE_GRP_TXT, channel, temp, 5 + len);
  if (p) {
    m->sendFlood(p, 600, m->getNodePrefs()->path_hash_mode + 1);
    answered++;
  }
}

void repOnDM(MyMesh* m, const ContactInfo& from, mesh::Packet* pkt, const char* text) {
  if (!(m->getNodePrefs()->bot_flags & BOT_ON)) return;
  if (memcmp(from.id.pub_key, m->self_id.pub_key, PUB_KEY_SIZE) == 0) return;
  char reply[160];
  if (!botReply(m, pkt, text, reply, sizeof(reply))) return;
  if (!rateOk(2)) return;
  uint8_t temp[5 + 160];
  uint32_t ts = m->getRTCClock()->getCurrentTimeUnique();
  memcpy(temp, &ts, 4);
  temp[4] = 0;  // TXT_TYPE_PLAIN
  int len = strlen(reply);
  memcpy(temp + 5, reply, len);
  mesh::Packet* p = m->createDatagram(PAYLOAD_TYPE_TXT_MSG, from.id,
                                      from.getSharedSecret(m->self_id), temp, 5 + len);
  if (p) {
    m->sendFlood(p, 600, m->getNodePrefs()->path_hash_mode + 1);
    answered++;
  }
}
