#pragma once
#include <Arduino.h>
class MyMesh;
struct ContactInfo;
namespace mesh { struct Packet; struct Identity; struct GroupChannel; }
// Repeater admin login/CLI + MeshBud-style offline bot (v0.2.0).
// Only compiled into the repeater+companion toy (MESHTOY_BOT).
void repBegin(MyMesh* m);   // install Public + #test bot channels
void repNoteRxRssi(float rssi);
void repOnAnon(MyMesh* m, mesh::Packet* pkt, const mesh::Identity& sender,
               uint8_t* data, size_t len);
void repOnCLI(MyMesh* m, const ContactInfo& from, const char* cmd, char* reply);
void repOnDM(MyMesh* m, const ContactInfo& from, mesh::Packet* pkt, const char* text);
void repOnChannel(MyMesh* m, const mesh::GroupChannel& channel, mesh::Packet* pkt,
                  const char* text);
uint32_t repBotAnswered();
