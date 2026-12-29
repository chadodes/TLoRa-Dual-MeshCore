#pragma once
#include <Arduino.h>
class MyMesh;
struct ContactInfo;
namespace mesh { struct Packet; struct Identity; }
// Lean room-server core (upstream simple_room_server semantics):
// login via ANON_REQ + password, posts cyclic queue, signed-plain push.
// Dual Room toy: TWO independent instances (one per radio), each with
// its own posts queue, pending-push table and SPIFFS file. State is
// keyed by the MyMesh pointer; roomBegin() registration order assigns
// slot 0 = Room 1 (/room_posts), slot 1 = Room 2 (/room2_posts) -
// main.cpp begins Radio 1's mesh first, so the order is deterministic.
void roomBegin(MyMesh* m);
void roomLoop(MyMesh* m);
void roomOnAnon(MyMesh* m, mesh::Packet* pkt, const uint8_t* secret,
                const mesh::Identity& sender, uint8_t* data, size_t len);
void roomOnMessage(MyMesh* m, const ContactInfo& from, const char* text);
void roomOnCLI(MyMesh* m, const ContactInfo& from, const char* cmd, char* reply);
bool roomOnAck(MyMesh* m, const uint8_t* data);
int roomPostCount(MyMesh* m);
int roomClientCount(MyMesh* m);
uint32_t roomLastPostTs(MyMesh* m);
uint16_t roomNumPosted(MyMesh* m);
uint16_t roomNumPushes(MyMesh* m);
