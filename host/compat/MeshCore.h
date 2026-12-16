// Host stand-in: the MeshCore constants and types MeshSyd's UI uses. Values match meshcore/src.
#pragma once
#include <stdint.h>
#include <string.h>
#include <stddef.h>

#define PUB_KEY_SIZE        32
#define PATH_HASH_SIZE      1
#define MAX_PATH_SIZE       64
#define OUT_PATH_UNKNOWN    0xFF
#define PAYLOAD_TYPE_TXT_MSG 0x02
#define PAYLOAD_TYPE_ACK     0x03
#define PAYLOAD_TYPE_ADVERT  0x04
#define PAYLOAD_TYPE_GRP_TXT 0x05
#define PAYLOAD_TYPE_TRACE   0x09
#define ROUTE_TYPE_DIRECT            0x02
#define ROUTE_TYPE_TRANSPORT_DIRECT  0x03

namespace mesh {
class Identity {
public:
  uint8_t pub_key[PUB_KEY_SIZE];
  Identity() { memset(pub_key, 0, sizeof(pub_key)); }
  explicit Identity(const uint8_t* k) { memcpy(pub_key, k, PUB_KEY_SIZE); }
};
class GroupChannel {
public:
  uint8_t hash[PATH_HASH_SIZE];
  uint8_t secret[PUB_KEY_SIZE];
};
// Only what the UI reads from received packets.
class Packet {   // what the UI reads of a received packet: SNR and how it came (from the message frame)
public:
  float snr = 0;
  int8_t rssi = 0;                     // echoes (raw rx log)
  bool direct = false;
  uint8_t path_len = 0;                // encoded: hops & 63, hash size (bits 6-7) + 1; messages: hops only
  uint8_t path[64] = {};
  bool remote = false;                 // from the MQTT feed (another observer heard it), not our radio
  uint32_t sent_ts = 0;                // remote: the sender's timestamp
  bool first = true;                   // remote: the first copy of it (other observers may send it too)
  char origin[24] = {};                // remote: the observer that heard it
  bool has_sig = false;                // remote: snr/rssi are the observer's
  bool has_hash = false; uint8_t hash[8] = {};   // remote: the packet's ID (MeshCore packet hash)
  float getSNR() const { return snr; }
  bool isRouteDirect() const { return direct; }
  uint8_t getPathHashSize() const { return (path_len >> 6) + 1; }
  uint8_t getPathHashCount() const { return path_len & 63; }
};
class MainBoard {
public:
  virtual ~MainBoard() {}
  virtual uint16_t getBattMilliVolts() = 0;
};
struct Utils {
  static void sha256(uint8_t* hash, size_t hash_len, const uint8_t* msg, int msg_len);
  static void sha256(uint8_t* hash, size_t hash_len, const uint8_t* a, int a_len, const uint8_t* b, int b_len);
  // MeshCore's encryptThenMAC: 2-byte HMAC-SHA256(secret32) + AES-128-ECB(secret[0..16], zero-padded). Returns length.
  static int encryptThenMAC(const uint8_t* secret, uint8_t* dest, const uint8_t* src, int src_len);
  // The reverse: checks the 2-byte MAC, then decrypts (len - 2 bytes, a multiple of 16). Returns length or 0.
  static int MACThenDecrypt(const uint8_t* secret, uint8_t* dest, const uint8_t* src, int src_len);
};
}  // namespace mesh
