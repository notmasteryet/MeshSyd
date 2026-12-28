// MeshCore companion-protocol client (host side: Linux, macOS, Android NDK).
//
// One command is in flight at a time (the protocol has no request ids: responses come back in
// order); everything else waits in a queue. Push frames (code >= 0x80) can arrive at any time and
// are delivered through `events`. When the node signals PUSH_MSG_WAITING the client drains the
// node's offline queue with CMD_SYNC_NEXT_MESSAGE by itself.
//
// Single-threaded: call poll() regularly from one thread; callbacks run inside poll().
#pragma once
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>
#include "Framer.h"
#include "Protocol.h"

namespace meshsyd {

class Transport {
public:
  virtual ~Transport() = default;
  virtual bool write(const uint8_t* data, size_t len) = 0;
  // Reads what's available, waiting up to timeout_ms. Returns bytes read, 0 on timeout, -1 if closed.
  virtual int read(uint8_t* buf, size_t cap, int timeout_ms) = 0;
  // Serial ports: raise/drop DTR (nRF52 USB consoles stay silent while it's low). false: not a serial port.
  virtual bool setDtr(bool on) { (void)on; return false; }
  // Could a repeater's text console be on the other end? (Not on Bluetooth: always a companion.)
  virtual bool mayBeConsole() { return true; }
};

using PubKey = std::array<uint8_t, proto::kPubKeySize>;

struct DeviceInfo {
  uint8_t fw_ver = 0, max_contacts = 0, max_channels = 0;
  uint32_t ble_pin = 0;
  std::string build_date, manufacturer, version;
  bool repeat = false;   // client repeat on (firmware v9+)
  uint8_t path_hash_mode = 0;   // bytes per path hop - 1 (firmware v10+)
};

struct SelfInfo {
  uint8_t adv_type = 0, tx_power = 0, max_tx_power = 0;
  PubKey pub{};
  double lat = 0, lon = 0;
  double freq_mhz = 0, bw_khz = 0;
  uint8_t sf = 0, cr = 0;
  uint8_t multi_acks = 0, loc_policy = 0, telem_modes = 0, manual_add = 0;   // telem: env<<4 | loc<<2 | base
  std::string name;
};

// The node's own sensors (CMD_SEND_TELEMETRY_REQ for 'self'): what its Cayenne LPP reply carried.
struct SelfTelemetry {
  bool has_gps = false; double lat = 0, lon = 0, alt = 0;   // GPS on and has a fix
  float volts = NAN, temp_c = NAN;
};

struct Contact {
  PubKey pub{};
  uint8_t type = 0, flags = 0, out_path_len = proto::kOutPathUnknown;
  std::array<uint8_t, proto::kMaxPathSize> out_path{};
  std::string name;
  uint32_t last_advert = 0, lastmod = 0;
  double lat = 0, lon = 0;
  bool hasRoute() const { return out_path_len != proto::kOutPathUnknown; }
};

struct Channel {
  uint8_t idx = 0;
  std::string name;
  std::array<uint8_t, 16> secret{};
};

struct InMessage {
  bool channel = false;
  std::array<uint8_t, 6> pub_prefix{};   // DM sender
  uint8_t chan_idx = 0;                  // channel messages
  uint8_t path_len = 0xFF;               // hops if it came by flood, 0xFF = direct
  uint8_t txt_type = proto::TXT_PLAIN;
  uint32_t sender_ts = 0;
  float snr = 0;
  std::string text;                      // channel: "Sender: text"
  std::array<uint8_t, 4> signer{};       // room posts (TXT_SIGNED_PLAIN): the author's key prefix
};

struct SentInfo { bool flood = false; uint32_t ack = 0; uint32_t timeout_ms = 0; };

struct MemStats { uint32_t free = 0, min_free = 0, largest = 0; };   // MeshSyd firmware only
struct RadioStats { int noise_floor = 0; int last_rssi = 0; float last_snr = 0; uint32_t tx_air_s = 0, rx_air_s = 0; };

class Client {
public:
  using Clock = std::chrono::steady_clock;
  template <class T> using Cb = std::function<void(const T* result, int err)>;   // err 0 = ok
  using DoneCb = std::function<void(int err)>;

  struct Events {
    std::function<void(const InMessage&)> onMessage;
    std::function<void(uint32_t ack, uint32_t rtt_ms)> onSendConfirmed;
    std::function<void(const Contact&)> onNewContact;            // advert from a node not in contacts
    std::function<void(const PubKey&)> onAdvert;                 // known contact re-advertised
    std::function<void(const PubKey&)> onPathUpdated;
    // its contact table was full: it dropped its oldest contact for a new one (auto-add overwrite) / it couldn't add
    std::function<void(const PubKey&)> onContactDeleted;
    std::function<void()> onContactsFull;
    std::function<void(uint8_t kind, const uint8_t id6[6])> onConvRead;   // PUSH_MESHSYD_READ
    std::function<void(uint8_t kind, const uint8_t id6[6], uint32_t ts, const std::string& text)> onDeviceSent;   // PUSH_MESHSYD_SENT
    std::function<void(const uint8_t pub_prefix6[6], bool ok, uint8_t permissions)> onLoginResult;
    std::function<void(const uint8_t pub_prefix6[6], const uint8_t* data, size_t len)> onStatusResponse;
    // path_hashes: path_len bytes; path_snrs: one per hop (SNR*4); final_snr4: last leg to us (SNR*4)
    std::function<void(uint32_t tag, uint32_t auth, uint8_t flags, uint8_t path_len, const uint8_t* path_hashes,
                       const int8_t* path_snrs, int8_t final_snr4)> onTrace;
    std::function<void(uint32_t tag, const uint8_t* data, size_t len)> onBinaryResponse;   // answer to sendBinaryReq
    std::function<void(int8_t snr4, int8_t rssi, const uint8_t* raw, size_t len)> onRawRx;   // every packet the node hears
    std::function<void(const uint8_t* data, size_t len)> onUnhandled;   // any other frame
  } events;

  explicit Client(Transport& t) : _t(t), _dec([this](const uint8_t* d, size_t n) { onFrame(d, n); }) {}

  // Connection handshake: device query (sets protocol v3) then app start.
  void connect(const std::string& app_name, Cb<SelfInfo> cb);
  void deviceQuery(Cb<DeviceInfo> cb);
  void appStart(const std::string& app_name, Cb<SelfInfo> cb);

  void getContacts(Cb<std::vector<Contact>> cb, uint32_t since = 0);   // since: only contacts changed after
  void addUpdateContact(const Contact& c, DoneCb cb);
  void removeContact(const PubKey& pub, DoneCb cb);
  void setChannel(uint8_t idx, const std::string& name, const uint8_t secret16[16], DoneCb cb);   // empty name + zero key = delete
  void setAdvertName(const std::string& name, DoneCb cb);
  // Requests to repeaters / room servers. RESP_SENT comes back first; the answer arrives as a push.
  void sendLogin(const PubKey& pub, const std::string& password, Cb<SentInfo> cb);
  void sendStatusReq(const PubKey& pub, Cb<SentInfo> cb);
  // A contact's telemetry (Cayenne LPP); the answer is PUSH_TELEMETRY_RESPONSE, via events.onUnhandled.
  void sendTelemetryReq(const PubKey& pub, Cb<SentInfo> cb);
  void sendBinaryReq(const PubKey& pub, const uint8_t* data, size_t len, Cb<SentInfo> cb);   // SentInfo.ack = tag
  // Radio settings + client repeat (the node refuses repeat outside its client-repeat frequencies).
  // Default flood scope (region), v?+: name without '#' and its 16-byte key; empty name = none.
  void getDefaultScope(Cb<std::string> cb);
  void setDefaultScope(const std::string& name, const uint8_t key16[16], DoneCb cb);
  void setRadioParams(uint32_t freq_khz, uint32_t bw_hz, uint8_t sf, uint8_t cr, bool repeat, DoneCb cb);
  void setTxPower(int8_t dbm, DoneCb cb);
  // Identity key, 64 bytes. Firmware built without ENABLE_PRIVATE_KEY_EXPORT/IMPORT answers RESP_DISABLED:
  // err = ERR_UNSUPPORTED_CMD.
  void exportPrivateKey(Cb<std::array<uint8_t, 64>> cb);
  // The node signs 'data' with its identity key (Ed25519, as MeshCore's Identity::sign): CMD_SIGN_START/DATA/FINISH.
  // The key never leaves the node. Used for the MQTT observer's login token.
  void sign(const std::vector<uint8_t>& data, Cb<std::array<uint8_t, 64>> cb);
  void importPrivateKey(const uint8_t key[64], DoneCb cb);
  void sendCli(const uint8_t pub_prefix6[6], const std::string& cmd, Cb<SentInfo> cb);   // reply: InMessage with TXT_CLI_DATA
  void sendTrace(uint32_t tag, uint32_t auth, uint8_t flags, const uint8_t* path, size_t path_len, Cb<SentInfo> cb);
  void getChannel(uint8_t idx, Cb<Channel> cb);   // err ERR_NOT_FOUND for an empty slot
  void sendText(const uint8_t pub_prefix6[6], uint32_t ts, uint8_t attempt, const std::string& text, Cb<SentInfo> cb);
  void sendChannelText(uint8_t idx, uint32_t ts, const std::string& text, DoneCb cb);
  void resetPath(const PubKey& pub, DoneCb cb);
  void sendAdvert(bool flood, DoneCb cb);
  void markRead(uint8_t kind, const uint8_t id6[6]);   // CMD_MESHSYD_READ (a stock node refuses it: ignored)
  void getTime(Cb<uint32_t> cb);
  void setTime(uint32_t epoch, DoneCb cb);
  void getRadioStats(Cb<RadioStats> cb);
  void getMemStats(Cb<MemStats> cb);   // MeshSyd firmware; others answer an error
  void getBattery(Cb<uint16_t> cb);   // millivolts
  void getSelfTelemetry(Cb<SelfTelemetry> cb);   // the node's own sensors (GPS position if on with a fix)
  void getCustomVars(Cb<std::string> cb);       // "name:value,..." (e.g. "gps:1,gps_interval:900")
  void setCustomVar(const std::string& name, const std::string& value, DoneCb cb);   // e.g. "gps", "1"
  void syncMessages();                // drain the node's offline queue (also automatic on MSG_WAITING)

  // Reads the transport (waiting up to timeout_ms), dispatches frames, times out stuck commands and
  // sends the next queued one. Returns false once the transport is closed.
  bool poll(int timeout_ms);
  bool idle() const { return !_inflight && _queue.empty(); }
  const DeviceInfo& device() const { return _dev; }
  void setOtherParams(uint8_t manual_add, uint8_t telem_modes, uint8_t loc_policy, uint8_t multi_acks, DoneCb cb);
  void setPathHashMode(uint8_t mode, DoneCb cb);   // bytes per hop in our floods' paths - 1 (0..2)
  void notePathHashMode(uint8_t mode) { _dev.path_hash_mode = mode; }   // after the node accepted it
  int commandTimeoutMs = 5000;
  Transport& transport() { return _t; }   // raw access (repeater mode: a text console, not frames)

private:
  struct Pending {
    std::vector<uint8_t> payload;
    // Called with each response frame; returns true when the command is complete.
    std::function<bool(const uint8_t* f, size_t n)> onResp;
    std::function<void(int err)> onFail;
    uint8_t push_reply = 0;   // the reply is this push code (e.g. telemetry), not a response
  };
  void enqueue(Pending p);
  static void expectOk(Pending& p, DoneCb cb);
  void pump();
  void onFrame(const uint8_t* f, size_t n);
  void onPush(const uint8_t* f, size_t n);
  void fail(int err);

  Transport& _t;
  FrameDecoder _dec;
  std::deque<Pending> _queue;
  bool _inflight = false;
  Pending _cur;
  Clock::time_point _deadline;
  bool _syncing = false;
  DeviceInfo _dev;
};

// Sends a DM with the same retry policy as the MeshSyd firmware: known route = 3 direct tries then
// reset the route and flood once; no route = 3 flood tries. Every try reuses the timestamp, so the
// recipient shows one message; an ACK for any try confirms it (also a late one, up to linger_ms).
class DmSender {
public:
  enum class State { Sending, Delivered, NotConfirmed, Failed };
  using Progress = std::function<void(State st, int attempt, int total)>;
  DmSender(Client& c) : _c(c) {}
  void send(const Contact& to, const std::string& text, uint32_t ts, Progress cb);
  void tick();                                     // call after every Client::poll()
  bool onAck(uint32_t ack);                        // feed from Client::events.onSendConfirmed
  bool busy() const { return _active && !_done; }
  int lingerMs = 60000, extraWaitMs = 1500;
private:
  void next();
  Client& _c;
  Contact _to;
  std::string _text;
  uint32_t _ts = 0;
  Progress _cb;
  int _attempt = 0, _total = 0;
  std::vector<uint32_t> _acks;
  bool _active = false, _done = false, _waiting = false;
  Client::Clock::time_point _deadline;
};

}  // namespace meshsyd
