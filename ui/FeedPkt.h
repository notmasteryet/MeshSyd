// A packet another observer heard, from the MQTT feed: what the UI reads of it. The host's mesh::Packet has these
// fields itself; the firmware's is MeshCore's own class, so the feed gets this one.
#pragma once
#include <MeshCore.h>
#ifdef MESHSYD_HOST
using FeedPkt = mesh::Packet;
#else
struct FeedPkt {
  float snr = 0;
  int8_t rssi = 0;
  uint8_t path_len = 0;                // encoded: hops & 63, hash size (bits 6-7) + 1
  uint8_t path[64] = {};
  uint32_t sent_ts = 0;                // channel message: the sender's timestamp
  bool first = true;                   // the first copy of it (other observers may send it too)
  char origin[24] = {};                // the observer that heard it
  bool has_sig = false;                // snr/rssi are the observer's
  bool has_hash = false; uint8_t hash[8] = {};   // the packet's ID (MeshCore packet hash)
  uint8_t getPathHashSize() const { return (path_len >> 6) + 1; }
  uint8_t getPathHashCount() const { return path_len & 63; }
};
#endif
