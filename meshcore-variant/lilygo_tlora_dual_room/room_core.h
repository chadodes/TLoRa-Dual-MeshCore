#pragma once
#include <Arduino.h>
class MyMesh;
struct ContactInfo;
namespace mesh { struct Packet; struct Identity; }
// Lean room-server core (upstream simple_room_server semantics):
// login via ANON_REQ + password, posts cyclic queue, signed-plain push.
void roomBegin(MyMesh* m);
void roomLoop(MyMesh* m);
void roomOnAnon(MyMesh* m, mesh::Packet* pkt, const uint8_t* secret,
                const mesh::Identity& sender, uint8_t* data, size_t len);
void roomOnMessage(MyMesh* m, const ContactInfo& from, const char* text);
void roomOnCLI(MyMesh* m, const ContactInfo& from, const char* cmd, char* reply);
bool roomOnAck(MyMesh* m, const uint8_t* data);
int roomPostCount();
int roomClientCount(MyMesh* m);
uint32_t roomLastPostTs();
uint16_t roomNumPosted();
uint16_t roomNumPushes();
