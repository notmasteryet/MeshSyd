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
#define PAYLOAD_TYPE_ADVERT  0x04
#define PAYLOAD_TYPE_GRP_TXT 0x05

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
class Packet {
public:
  float snr = 0;
  float getSNR() const { return snr; }
};
class MainBoard {
public:
  virtual ~MainBoard() {}
  virtual uint16_t getBattMilliVolts() = 0;
};
struct Utils {
  static void sha256(uint8_t* hash, size_t hash_len, const uint8_t* msg, int msg_len);
  static void sha256(uint8_t* hash, size_t hash_len, const uint8_t* a, int a_len, const uint8_t* b, int b_len);
};
}  // namespace mesh
