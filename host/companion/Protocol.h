// MeshCore companion protocol: the subset MeshSyd uses.
// Source of truth: meshcore/examples/companion_radio/MyMesh.cpp (handleCmdFrame, write*Frame, queueMessage).
// All multi-byte integers are little-endian.
#pragma once
#include <cstddef>
#include <cstdint>

namespace meshsyd::proto {

// Serial framing (ArduinoSerialInterface): app -> node  '<' len_lo len_hi payload
//                                          node -> app  '>' len_lo len_hi payload
constexpr uint8_t  FRAME_TO_NODE   = '<';
constexpr uint8_t  FRAME_FROM_NODE = '>';
constexpr size_t   kMaxFrame       = 176;   // node's MAX_FRAME_SIZE
constexpr size_t   kPubKeySize    = 32;
constexpr size_t   kMaxPathSize   = 64;
constexpr uint8_t  APP_TARGET_VER  = 3;     // >= 3: message frames carry SNR (…_RECV_V3)
constexpr uint8_t  kOutPathUnknown = 0xFF; // contact has no route: flood

enum Cmd : uint8_t {
  CMD_APP_START = 1, CMD_SEND_TXT_MSG = 2, CMD_SEND_CHANNEL_TXT_MSG = 3, CMD_GET_CONTACTS = 4,
  CMD_GET_DEVICE_TIME = 5, CMD_SET_DEVICE_TIME = 6, CMD_SEND_SELF_ADVERT = 7, CMD_SET_ADVERT_NAME = 8, CMD_ADD_UPDATE_CONTACT = 9,
  CMD_SYNC_NEXT_MESSAGE = 10, CMD_RESET_PATH = 13, CMD_REMOVE_CONTACT = 15, CMD_GET_BATT_AND_STORAGE = 20,
  CMD_DEVICE_QUERY = 22, CMD_SEND_LOGIN = 26, CMD_SEND_STATUS_REQ = 27, CMD_GET_CHANNEL = 31,
  CMD_SET_CHANNEL = 32, CMD_SEND_TRACE_PATH = 36, CMD_GET_STATS = 56,
  // MeshSyd firmware only (stock answers ERR_UNSUPPORTED_CMD): a conversation was read here
  // [0xC0, kind (0 contact, 1 channel), id[6] (contact: pub key prefix; channel: [index, 0...])]
  CMD_MESHSYD_READ = 0xC0,
  CMD_SET_RADIO_PARAMS = 11, CMD_SET_RADIO_TX_POWER = 12, CMD_EXPORT_PRIVATE_KEY = 23, CMD_IMPORT_PRIVATE_KEY = 24, CMD_SEND_BINARY_REQ = 50, CMD_SEND_TELEMETRY_REQ = 39, CMD_SET_OTHER_PARAMS = 38, CMD_GET_CUSTOM_VARS = 40, CMD_SET_CUSTOM_VAR = 41, CMD_SIGN_START = 33, CMD_SIGN_DATA = 34, CMD_SIGN_FINISH = 35, CMD_SET_PATH_HASH_MODE = 61, CMD_SET_DEFAULT_FLOOD_SCOPE = 63, CMD_GET_DEFAULT_FLOOD_SCOPE = 64,
};

enum Resp : uint8_t {
  RESP_OK = 0, RESP_ERR = 1, RESP_CONTACTS_START = 2, RESP_CONTACT = 3, RESP_END_OF_CONTACTS = 4,
  RESP_SELF_INFO = 5, RESP_SENT = 6, RESP_CONTACT_MSG_RECV = 7, RESP_CHANNEL_MSG_RECV = 8,
  RESP_CURR_TIME = 9, RESP_NO_MORE_MESSAGES = 10, RESP_BATT_AND_STORAGE = 12, RESP_DEVICE_INFO = 13,
  RESP_PRIVATE_KEY = 14, RESP_DISABLED = 15, RESP_CONTACT_MSG_RECV_V3 = 16, RESP_CHANNEL_MSG_RECV_V3 = 17, RESP_CHANNEL_INFO = 18,
  RESP_SIGN_START = 19, RESP_SIGNATURE = 20, RESP_CUSTOM_VARS = 21, RESP_STATS = 24, RESP_DEFAULT_FLOOD_SCOPE = 28,
};

enum Push : uint8_t {
  PUSH_ADVERT = 0x80, PUSH_PATH_UPDATED = 0x81, PUSH_SEND_CONFIRMED = 0x82, PUSH_MSG_WAITING = 0x83,
  PUSH_RAW_DATA = 0x84, PUSH_LOGIN_SUCCESS = 0x85, PUSH_LOGIN_FAIL = 0x86, PUSH_STATUS_RESPONSE = 0x87,
  PUSH_LOG_RX_DATA = 0x88, PUSH_TRACE_DATA = 0x89, PUSH_NEW_ADVERT = 0x8A, PUSH_CONTACT_DELETED = 0x8F,
  PUSH_BINARY_RESPONSE = 0x8C, PUSH_TELEMETRY_RESPONSE = 0x8B, PUSH_CONTACTS_FULL = 0x90,
  PUSH_MESHSYD_READ = 0xC1,   // MeshSyd firmware: a conversation was read on the device (as CMD_MESHSYD_READ)
  PUSH_MESHSYD_SENT = 0xC3,   // MeshSyd firmware: the device's screen sent a text [kind, id6, ts u32, text]
};
constexpr bool isPush(uint8_t code) { return code >= 0x80; }

enum Err : uint8_t { ERR_UNSUPPORTED_CMD = 1, ERR_NOT_FOUND = 2, ERR_TABLE_FULL = 3, ERR_BAD_STATE = 4,
                     ERR_FILE_IO = 5, ERR_ILLEGAL_ARG = 6, ERR_TIMEOUT = 0xFE /* client-side */ };

enum TxtType : uint8_t { TXT_PLAIN = 0, TXT_CLI_DATA = 1, TXT_SIGNED_PLAIN = 2, TXT_CLI_COMMAND = 3 };
enum StatsType : uint8_t { STATS_CORE = 0, STATS_RADIO = 1, STATS_PACKETS = 2,
                           STATS_MESHSYD_MEM = 0x80 };   // MeshSyd firmware: heap free, lowest, largest block
enum AdvType : uint8_t { ADV_NONE = 0, ADV_CHAT = 1, ADV_REPEATER = 2, ADV_ROOM = 3, ADV_SENSOR = 4 };

}  // namespace meshsyd::proto
