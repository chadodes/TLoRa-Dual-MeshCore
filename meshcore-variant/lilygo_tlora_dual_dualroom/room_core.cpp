// Lean MeshCore room server for the Dual Room toy (two instances).
// Semantics adapted from upstream examples/simple_room_server:
//  - login: PAYLOAD_TYPE_ANON_REQ, data = ts(4) sync_since(4) password
//    admin password -> admin, guest password -> read/write, EMPTY
//    guest password -> anyone may post (upstream/app semantics);
//    guest password set + blank login -> read-only. Reply LOGIN_OK.
//  - posts: plain TXT_MSG from a logged-in read/write client, stored in
//    a 32-entry cyclic queue (151 chars), persisted to SPIFFS.
//  - push: signed-plain TXT_MSG to each client for posts newer than
//    their sync_since (never to the author), ACK advances sync_since.
// Deviations for size: no CommonCLI/regions/telemetry/status requests,
// contacts table doubles as the ACL (flags 0x20 admin, 0x40 read-only).
#include <Arduino.h>
#include <SPIFFS.h>
#include <Mesh.h>
#include <helpers/TxtDataHelpers.h>
#include <MyMesh.h>
#include "room_core.h"
#include "meshtoy_rev.h"

#define MAX_POSTS 32
#define MAX_POST_LEN 151
#define FLAG_ADMIN 0x20
#define FLAG_READONLY 0x40

struct Post { uint8_t author[4]; uint32_t ts; char text[MAX_POST_LEN + 1]; };
struct Pending { uint8_t pub[4]; uint32_t ack; uint32_t postTs; unsigned long timeout; uint8_t fails; };

// One state block per room. The two rooms share NOTHING: separate
// posts, pending pushes, counters and SPIFFS files, and no code path
// forwards a post (or anything else) from one room to the other.
struct RoomState {
  MyMesh* mesh = nullptr;
  const char* file = "/room_posts";
  Post posts[MAX_POSTS];
  int nextPost = 0;
  uint16_t numPosted = 0, numPushes = 0;
  uint32_t lastPostTs = 0;
  unsigned long nextPushMs = 0;
  int nextClient = 0;
  Pending pending[16];
};
static RoomState rooms[2];

static RoomState* stateFor(MyMesh* m) {
  for (auto& r : rooms) if (r.mesh == m) return &r;
  return &rooms[0];   // unregistered (should not happen): Room 1 state
}

static void savePosts(RoomState* r) {
  File f = SPIFFS.open(r->file, "w", true);
  if (!f) return;
  uint32_t magic = 0x524F4F4D; // ROOM
  f.write((uint8_t*)&magic, 4);
  f.write((uint8_t*)&r->nextPost, sizeof(r->nextPost));
  f.write((uint8_t*)r->posts, sizeof(r->posts));
  f.close();
}
void roomBegin(MyMesh* m) {
  // Registration order = room number: main.cpp begins Radio 1 first.
  RoomState* r = nullptr;
  for (auto& cand : rooms) if (!cand.mesh) { r = &cand; break; }
  if (!r) r = &rooms[1];
  r->mesh = m;
  r->file = (r == &rooms[0]) ? "/room_posts" : "/room2_posts";
  memset(r->posts, 0, sizeof(r->posts));
  memset(r->pending, 0, sizeof(r->pending));
  File f = SPIFFS.open(r->file, "r");
  if (f) {
    uint32_t magic = 0;
    if (f.read((uint8_t*)&magic, 4) == 4 && magic == 0x524F4F4D) {
      f.read((uint8_t*)&r->nextPost, sizeof(r->nextPost));
      f.read((uint8_t*)r->posts, sizeof(r->posts));
      if (r->nextPost < 0 || r->nextPost >= MAX_POSTS) r->nextPost = 0;
      for (auto& p : r->posts) if (p.ts > r->lastPostTs) r->lastPostTs = p.ts;
    }
    f.close();
  }
}
static void storePost(MyMesh* m, const uint8_t* author4, const char* text) {
  RoomState* r = stateFor(m);
  Post& p = r->posts[r->nextPost];
  memcpy(p.author, author4, 4);
  strncpy(p.text, text, MAX_POST_LEN); p.text[MAX_POST_LEN] = 0;
  p.ts = m->getRTCClock()->getCurrentTimeUnique();
  r->lastPostTs = p.ts;
  r->nextPost = (r->nextPost + 1) % MAX_POSTS;
  r->numPosted++;
  r->nextPushMs = millis() + 2000;
  savePosts(r);
}
void roomOnMessage(MyMesh* m, const ContactInfo& from, const char* text) {
  if (from.flags & FLAG_READONLY) return;
  if (!text || !text[0]) return;
  storePost(m, from.id.pub_key, text);
}
void roomOnAnon(MyMesh* m, mesh::Packet* pkt, const uint8_t* secret,
                const mesh::Identity& sender, uint8_t* data, size_t len) {
  if (pkt->getPayloadType() != PAYLOAD_TYPE_ANON_REQ || len < 9) return;
  uint32_t senderTs, syncSince;
  memcpy(&senderTs, data, 4);
  memcpy(&syncSince, &data[4], 4);
  data[len] = 0;
  const char* pw = (const char*)&data[8];
  NodePrefs* prefs = m->getNodePrefs();
  ContactInfo* client = m->lookupContactByPubKey(sender.pub_key, PUB_KEY_SIZE);
  uint8_t flags = 0;
  if (pw[0] == 0 && client && (client->flags & FLAG_ADMIN)) {
    flags = FLAG_ADMIN;
  } else if (pw[0] == 0 && !prefs->guest_password[0]) {
    flags = 0; // empty guest password: anyone can post
  } else if (prefs->password[0] && strcmp(pw, prefs->password) == 0) {
    flags = FLAG_ADMIN;
  } else if (prefs->guest_password[0] && strcmp(pw, prefs->guest_password) == 0) {
    flags = 0; // read/write
  } else if (pw[0] == 0) {
    flags = FLAG_READONLY; // guest password set: login required to post
  } else {
    return; // wrong password: no response, client times out (upstream)
  }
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
  // A contact that has proven admin (same Ed25519 identity) keeps the
  // admin flag across later guest/blank logins -- otherwise posting to
  // the room as guest silently downgrades it and Room Admin CLI
  // commands get dropped with no reply (app shows "timeout").
  if (client->flags & FLAG_ADMIN) flags = FLAG_ADMIN;
  if (senderTs < client->last_advert_timestamp) return; // replay guard (allow retry ==)
  client->last_advert_timestamp = senderTs;
  client->sync_since = syncSince;
  client->flags = (client->flags & ~(FLAG_ADMIN | FLAG_READONLY)) | flags;
  client->lastmod = m->getRTCClock()->getCurrentTime();
  if (pkt->isRouteFlood()) client->out_path_len = OUT_PATH_UNKNOWN;
  m->markContactsDirty();

  uint8_t reply[13];
  uint32_t now = m->getRTCClock()->getCurrentTimeUnique();
  memcpy(reply, &now, 4);
  reply[4] = 0; // RESP_SERVER_LOGIN_OK
  reply[5] = 0;
  reply[6] = (flags & FLAG_ADMIN) ? 1 : ((flags & FLAG_READONLY) ? 2 : 0);
  reply[7] = (flags & FLAG_ADMIN) ? 3 : ((flags & FLAG_READONLY) ? 0 : 1); // permissions
  m->getRNG()->random(&reply[8], 4);
  reply[12] = 1; // FIRMWARE_VER_LEVEL
  stateFor(m)->nextPushMs = millis() + 2000;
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
  (void)secret;
}
bool roomOnAck(MyMesh* m, const uint8_t* data) {
  RoomState* r = stateFor(m);
  for (auto& pd : r->pending) {
    if (pd.ack && memcmp(data, &pd.ack, 4) == 0) {
      ContactInfo* c = m->lookupContactByPubKey(pd.pub, 4);
      if (c) { c->sync_since = pd.postTs; m->markContactsDirty(); }
      pd.ack = 0; pd.fails = 0;
      r->nextPushMs = millis() + 200;
      return true;
    }
  }
  return false;
}
static Pending* pendingFor(RoomState* r, const uint8_t* pub4) {
  for (auto& pd : r->pending) if (pd.ack && memcmp(pd.pub, pub4, 4) == 0) return &pd;
  for (auto& pd : r->pending) if (!pd.ack) { memcpy(pd.pub, pub4, 4); return &pd; }
  return nullptr;
}
void roomLoop(MyMesh* m) {
  RoomState* r = stateFor(m);
  unsigned long now = millis();
  if ((long)(now - r->nextPushMs) < 0) return;
  r->nextPushMs = now + 1200;
  int total = m->getTotalContactSlots();
  if (total <= 0) return;
  // one client per pass, round-robin
  for (int tries = 0; tries < total; tries++) {
    r->nextClient = (r->nextClient + 1) % total;
    ContactInfo c;
    if (!m->getContactByIdx(r->nextClient, c)) continue;
    if (!c.id.pub_key[0] && !c.id.pub_key[1]) continue;
    Pending* pd = pendingFor(r, c.id.pub_key);
    if (!pd) continue;
    if (pd->ack) {
      if ((long)(now - pd->timeout) < 0) continue;
      if (++pd->fails > 3) { pd->ack = 0; pd->fails = 0; continue; }
      pd->ack = 0; // retry below
    }
    // oldest unsynced post not authored by this client
    Post* best = nullptr;
    for (auto& p : r->posts) {
      if (p.ts > c.sync_since && memcmp(p.author, c.id.pub_key, 4) != 0)
        if (!best || p.ts < best->ts) best = &p;
    }
    if (!best) continue;
    uint8_t buf[4 + 1 + 4 + MAX_POST_LEN];
    int len = 0;
    memcpy(&buf[len], &best->ts, 4); len += 4;
    uint8_t attempt; m->getRNG()->random(&attempt, 1);
    buf[len++] = (TXT_TYPE_SIGNED_PLAIN << 2) | (attempt & 3);
    memcpy(&buf[len], best->author, 4); len += 4;
    int tl = strlen(best->text);
    memcpy(&buf[len], best->text, tl); len += tl;
    mesh::Utils::sha256((uint8_t*)&pd->ack, 4, buf, len, c.id.pub_key, PUB_KEY_SIZE);
    pd->postTs = best->ts;
    mesh::Packet* pkt = m->createDatagram(PAYLOAD_TYPE_TXT_MSG, c.id,
                                          c.getSharedSecret(m->self_id), buf, len);
    if (!pkt) { pd->ack = 0; continue; }
    if (c.out_path_len == OUT_PATH_UNKNOWN) {
      m->sendFlood(pkt, (uint32_t)0, (uint8_t)(m->getNodePrefs()->path_hash_mode + 1));
      pd->timeout = now + 12000;
    } else {
      m->sendDirect(pkt, c.out_path, c.out_path_len);
      pd->timeout = now + 4000 + 2000 * ((c.out_path_len & 63) + 1);
    }
    r->numPushes++;
    return;
  }
}
int roomPostCount(MyMesh* m) { int n = 0; for (auto& p : stateFor(m)->posts) if (p.ts) n++; return n; }
int roomClientCount(MyMesh* m) { return m ? m->getNumContacts() : 0; }
uint32_t roomLastPostTs(MyMesh* m) { return stateFor(m)->lastPostTs; }
uint16_t roomNumPosted(MyMesh* m) { return stateFor(m)->numPosted; }
uint16_t roomNumPushes(MyMesh* m) { return stateFor(m)->numPushes; }

// Minimal admin CLI (upstream CommonCLI formats) so the app's Room
// Admin screens work: guest/admin password change, name, radio query.
// Only for contacts flagged admin at login; others get no reply.
void roomOnCLI(MyMesh* m, const ContactInfo& from, const char* cmd, char* reply) {
  if (!(from.flags & FLAG_ADMIN)) return;
  while (*cmd == ' ') cmd++;
  if (strlen(cmd) > 4 && cmd[2] == '|') { memcpy(reply, cmd, 3); reply += 3; cmd += 3; }
  NodePrefs* prefs = m->getNodePrefs();
  auto setPw = [&](char* dst, const char* val) {
    strncpy(dst, val, 15); dst[15] = 0; m->savePrefs(); strcpy(reply, "OK");
  };
  if (strncmp(cmd, "set guest.password", 18) == 0)
    setPw(prefs->guest_password, cmd[18] == ' ' ? cmd + 19 : "");
  else if (strncmp(cmd, "get guest.password", 18) == 0)
    sprintf(reply, "> %s", prefs->guest_password);
  else if (strncmp(cmd, "password ", 9) == 0) {
    setPw(prefs->password, cmd + 9);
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
    strcpy(reply, "Multipass Dual Room v" MESHTOY_FW_REV);
  else
    strcpy(reply, "Unknown command");
}
