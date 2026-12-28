// Host MyMesh: the subset of the firmware's MyMesh that MeshSyd's UI calls, implemented on top of the
// companion-protocol Client (meshsyd::Client) talking to a real node over USB.
//
// Contacts and channels are cached locally and kept fresh from pushes. Calls the UI expects to be
// synchronous (sendMessage returning the expected ACK, uiSendLogin returning a timeout...) send the
// command and wait for the node's RESP_SENT; while waiting, incoming events are queued and delivered
// from loop(), so UI callbacks never run re-entrantly.
#pragma once
#include <deque>
#include <functional>
#include <MeshCore.h>
#include <helpers/AdvertDataHelpers.h>
#include <helpers/TxtDataHelpers.h>
#include "Client.h"
#include "Console.h"

#ifndef MAX_CONTACTS
  #define MAX_CONTACTS 200
#endif
#ifndef MAX_GROUP_CHANNELS
  #define MAX_GROUP_CHANNELS 16
#endif
#define MAX_ANON_CONTACTS 8   // firmware reserves the first slots; the UI starts iterating after them

#define MSG_SEND_FAILED      0
#define MSG_SEND_SENT_FLOOD  1
#define MSG_SEND_SENT_DIRECT 2

struct ContactInfo {
  mesh::Identity id;
  char name[32];
  uint8_t type, flags, out_path_len;
  uint8_t out_path[MAX_PATH_SIZE];
  uint32_t last_advert_timestamp, lastmod;
  int32_t gps_lat, gps_lon;
  uint32_t sync_since;
};

struct ChannelDetails {
  mesh::GroupChannel channel;
  char name[32];
};

struct AdvertPath {
  uint8_t pubkey_prefix[7];
  uint8_t path_len;
  char name[32];
  uint32_t recv_timestamp;
  uint8_t path[MAX_PATH_SIZE];
};

struct NodePrefs;

class MyMesh {
public:
  class Listener {
  public:
    virtual void onMessageRecv(mesh::Packet* pkt, const ContactInfo& from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) = 0;
    virtual void onChannelMessageRecv(mesh::Packet* pkt, ChannelDetails& channel_details, const char* text) = 0;
    virtual void onQueueSizeChanged(int msgcount) = 0;
    virtual void onDiscoveredContact(ContactInfo& contact, bool is_new, uint8_t path_len, const uint8_t* path) {}
    virtual void onACKRecv(uint32_t ack_crc) {}
    virtual void onTraceRecv(mesh::Packet* pkt, uint32_t tag, uint32_t auth_code, uint8_t flags,
                             const uint8_t* path_snrs, const uint8_t* path_hashes, uint8_t path_len) {}
    virtual void onLoginResult(const ContactInfo& contact, bool ok, uint8_t permissions) {}
    virtual void onStatusResult(const ContactInfo& contact, const uint8_t* data, uint8_t len) {}
    virtual void onEchoHeard(uint32_t ui_tag, uint8_t count) {}
    virtual void onPathUpdated(const ContactInfo& contact) {}
    // a room server's post (TXT_SIGNED_PLAIN) with its author; onMessageRecv doesn't get these
    virtual void onRoomPost(mesh::Packet* pkt, const ContactInfo& room, const uint8_t* author_prefix4, uint32_t sender_timestamp,
                            const char* text) {}
    virtual void onEchoPacket(uint32_t ui_tag, const mesh::Packet* pkt) {}
    // MQTT feed: an observer heard a trace on its way. snrs[0..reached-1] = SNR*4 measured by the first `reached`
    // nodes of hashes (hash size 1 << (flags & 3)); reached 0: our own transmission, before any hop.
    virtual void onTraceObserved(uint32_t tag, uint8_t flags, const uint8_t* hashes, uint8_t hashes_len,
                                 const int8_t* snrs, uint8_t reached, const char* origin) {}   // not on the host (no raw packets)
    virtual void onRxPacket(const mesh::Packet* pkt) {}   // no raw packets on the host
    // MQTT feed, DMs (we can't decrypt them, so matched by their hashes): an observer heard our DM (tag as given
    // to uiTrackNextTx), the ACK of one, or a DM to us from a contact whose key starts with src_hash
    virtual void onFeedEcho(uint32_t ui_tag, const mesh::Packet* pkt) {}
    virtual void onFeedAck(uint32_t ack_crc, const mesh::Packet* pkt) {}
    virtual void onFeedDm(uint8_t src_hash, const mesh::Packet* pkt) {}
    // packet IDs (MeshCore packet hash, 8 bytes): one of ours (tag), or a message packet our radio heard
    // (type GRP_TXT: a = channel index, sts = sender's timestamp; TXT_MSG to us: a = sender's key hash)
    virtual void onSentId(uint32_t ui_tag, const uint8_t* hash) {}
    virtual void onRxId(uint8_t type, uint8_t a, uint32_t sts, const uint8_t* hash, uint8_t path_len, const uint8_t* path) {}
    // MQTT feed, every packet: an observer (name; okey = its key's first 6 bytes, or null) heard it, with this
    // path (path_len as in the header). advert_key: a zero-hop advert's sender (the observer heard it directly).
    virtual void onFeedHeard(const char* origin, const uint8_t* okey, uint8_t path_len, const uint8_t* path,
                             const uint8_t* advert_key, int8_t snr4, int8_t rssi, bool sig) {}
    // An advert or trace the node's radio heard (from its raw rx log); path_len as in the packet header.
    virtual void onOverheard(uint8_t type, uint8_t path_len, const uint8_t* path, const uint8_t* pl, size_t n, int8_t snr4) {}
    virtual bool onUnhandledResponse(const ContactInfo& from, uint32_t tag, const uint8_t* data, uint8_t len) { return false; }
    // MeshSyd firmware: a conversation was read on the device (kind 0 contact: key prefix; 1 channel: id6[0] index)
    virtual void onConvRead(uint8_t kind, const uint8_t* id6) {}
    // MeshSyd firmware: the device's own screen sent a text message (same kinds; ts = the message's timestamp)
    virtual void onDeviceSent(uint8_t kind, const uint8_t* id6, uint32_t ts, const char* text) {}
    virtual ~Listener() {}
  };

  explicit MyMesh(meshsyd::Client& c);
  void setListener(Listener* l) { _listener = l; }
  // Connects and loads self info, contacts and channels. Blocking (seconds at most).
  bool start(const char* app_name, NodePrefs* prefs, std::string* err);
  // Offline: no node; contacts, channels, name and radio settings from the snapshot a connected session keeps
  // in <dir>/node.snap. Read-only: commands fail at once (nothing is sent). The MQTT feed still works.
  bool startOffline(const std::string& dir, NodePrefs* prefs, std::string* err);
  bool uiOffline() const { return _offline; }
  // ---- repeater mode: the link is a repeater's (room server's, sensor's) USB console, not a companion. start()
  // detects it (the console echoes, then answers "ver"). The app then runs offline-style (no companion commands)
  // and talks to it through console() (host/companion/Console.h: the CLI's commands and reply formats).
  bool uiRepeater() const { return _rpt; }
  meshsyd::Console& console() { return _con; }
  // Why the last change failed, in the node's words (repeater mode: e.g. "ERR - repeat now deprecated"); "" if unknown
  const std::string& uiLastError() const { return _err; }
  const std::string& rptVer() const { return _rpt_ver; }
  const std::string& rptRole() const { return _rpt_role; }
  void saveState() { saveSnapshot(); }   // now (it's also saved every 30 s when it changed)
  static bool hasSnapshot(const std::string& dir, std::string* name = nullptr);   // and the node's name
  void loop();                      // dispatch queued events, periodic radio stats / battery
  bool connected() const { return _connected && !(_rpt && _con.dead()); }
  const uint8_t* selfPubKey() const { return _self_pub; }   // valid after start()

  // ---- read side ----
  bool clock_trusted = true;        // host clock is the computer's
  int  getTotalContactSlots() const { return MAX_ANON_CONTACTS + MAX_CONTACTS; }
  int  getNumContacts() const { return _num_contacts; }
  bool getContactByIdx(int idx, ContactInfo& out);
  ContactInfo* lookupContactByPubKey(const uint8_t* key, int len);
  bool getChannel(int idx, ChannelDetails& out);
  int  getRecentlyHeard(AdvertPath dest[], int max_num) { (void)dest; (void)max_num; return 0; }
  uint32_t getBLEPin() const { return 0; }
  const char* getNodeName() const;
  int noiseFloor() const { return _noise; }
  bool uiNodeMemory(uint32_t& free, uint32_t& min_free, uint32_t& largest) const {
    if (!_mem_ok) return false;
    free = _mem[0]; min_free = _mem[1]; largest = _mem[2]; return true;
  }
  float lastRssi() const { return _rssi; }
  uint16_t battMilliVolts() const { return _batt_mv; }

  // ---- actions (same semantics as the firmware helpers) ----
  void savePrefs();                 // pushes the node name
  int  sendMessage(const ContactInfo& to, uint32_t ts, uint8_t attempt, const char* text, uint32_t& expected_ack, uint32_t& est_timeout);
  bool sendGroupMessage(uint32_t ts, mesh::GroupChannel& ch, const char* sender, const char* text, int len);
  bool uiResetPath(const uint8_t* pub_key);
  bool applyPath(const ContactInfo& want);   // the contact's stored path := want's (sendMessage's one-off routes)
  int  uiAddChannel(const char* name, const uint8_t* secret16);
  bool uiRemoveChannel(int idx);
  int  uiAddContact(const char* name, const uint8_t* pub_key, uint8_t type);
  bool uiAdvert(bool flood);
  bool uiSetPath(const uint8_t* pub_key, const uint8_t* path, uint8_t hops, uint8_t hash_size);
  bool uiRemoveContact(const uint8_t* pub_key);
  bool uiSendTrace(const uint8_t* path, uint8_t path_len, uint8_t flags, uint32_t tag, uint32_t& est_timeout);
  int  uiSendLogin(const uint8_t* pub_key, const char* password, uint32_t& est_timeout);
  int  uiSendStatusReq(const uint8_t* pub_key, uint32_t& est_timeout);
  int  uiSendRequest(const uint8_t* pub_key, const uint8_t* data, uint8_t len, uint32_t& tag, uint32_t& est_timeout);
  bool uiSetRepeat(bool en);                      // the node refuses outside its client-repeat frequencies
  bool uiSetPathHashSize(uint8_t bytes);          // 1..3: bytes per hop in our floods' paths
  uint8_t uiTelemetryModes() const { return _self_other[2]; }   // env<<4 | loc<<2 | base: 0 deny, 1 contact flags, 2 all
  bool uiSetTelemetryModes(uint8_t modes);
  bool uiSetContactPerms(const uint8_t* pub_key, uint8_t perms);   // telemetry permission bits: 1 base, 2 location, 4 sensors
  bool uiSetRadio(float freq, float bw, uint8_t sf, uint8_t cr);   // keeps repeat if the node allows it there
  bool uiSetTxPower(int8_t dbm);
  int8_t uiMaxTxPower() const { return _max_tx; }
  // Identity key (64 bytes). Export: 1 ok, -1 the node's firmware doesn't allow it, 0 failed.
  // Import: 1 ok, 0 invalid key, -1 not allowed, -2 failed.
  int uiExportKey(uint8_t out[64]);
  // The node's GPS: 0 = none (no "gps" setting), 1 = off, 2 = on, no fix yet, 3 = fix (lat/lon deg, alt m,
  // age_s since the fix was read).
  int uiGps(double* lat, double* lon, double* alt, uint32_t* age_s) const;
  bool uiSelfPos(double& lat, double& lon) const;   // the node's position: its GPS fix, else the advertised one
  bool uiSetGps(bool on);   // the node's "gps" setting (local to the node; nothing is transmitted)
  int uiImportKey(const uint8_t key[64]);
  bool uiSetDefaultScope(const char* name);       // region; empty = none (node fw with flood scopes)
  bool uiSetFavourite(const uint8_t* pub_key, bool fav);   // contact flags bit 0 (shared with the app)
  // About: the connected node's MeshCore version, build date and board (from DEVICE_INFO)
  const char* uiFwVersion() const { return _offline ? _off_ver.c_str() : _c.device().version.c_str(); }
  const char* uiFwBuildDate() const { return _offline ? _off_date.c_str() : _c.device().build_date.c_str(); }
  const char* uiDeviceName() const { return _offline ? _off_dev.c_str() : _c.device().manufacturer.c_str(); }
  const char* uiDefaultScope() const { return _scope; }
  bool uiRepeatEnabled() const { return _repeat; }
  bool uiRepeatAllowed() const { return true; }   // the node decides (uiSetRepeat fails)
  uint8_t uiPathHashSize() const { return uint8_t((_rpt ? _rpt_phm : _offline ? _off_phm : _c.device().path_hash_mode) + 1); }
  uint32_t ui_fwd_count = 0;                      // not reported over the companion protocol
  int  uiSendCli(const uint8_t* pub_key, const char* text, uint32_t& est_timeout);
  // A conversation was read here: the node's own UI (MeshSyd firmware) clears its unread count too
  void uiMarkRead(uint8_t kind, const uint8_t* id6);
  // Echo counting from the node's raw rx log (PUSH_LOG_RX_DATA): our channel text is rebuilt exactly; DMs and
  // adverts are matched by their src/dest hashes or our key, then by the exact bytes of the first one heard.
  void uiTrackNextTx(uint32_t ui_tag, uint8_t payload_type) { _track_tag = ui_tag; _track_type = payload_type; }
  void setClock(uint32_t epoch);

private:
  bool waitOk(std::function<void(meshsyd::Client::DoneCb)> send);
  int  waitSent(std::function<void(meshsyd::Client::Cb<meshsyd::SentInfo>)> send, uint32_t* ack, uint32_t& est_timeout);
  void pump(int timeout_ms);
  void defer(std::function<void()> f) { _events.push_back(std::move(f)); }
  void upsert(const meshsyd::Contact& c, bool* is_new);
  void forget(const uint8_t* pub_key);
  void refreshContacts();
  void loadChannels();
  void storeChannel(int i, const meshsyd::Channel* ch, int e);   // one GET_CHANNEL answer into our copy
  int  findChannelByIdx(int idx);
  static void toInfo(const meshsyd::Contact& c, ContactInfo& ci);

  meshsyd::Client& _c;
  meshsyd::Console _con;   // repeater mode
  std::string _err;
  Listener* _listener = nullptr;
  NodePrefs* _prefs = nullptr;
  bool _connected = false;
  bool _rpt = false;
  uint8_t _rpt_phm = 0;   // repeater mode: its path.hash.mode
  std::string _rpt_ver, _rpt_role;
  bool startRepeater(NodePrefs* prefs);
  bool _offline = false;
  std::string _off_ver, _off_date, _off_dev; uint8_t _off_phm = 0;   // offline: DEVICE_INFO from the snapshot
  std::vector<uint8_t> snapshot() const;
  void saveSnapshot();              // <MESHSYD_HOME>/node.snap when it changed (connected only)
  std::vector<uint8_t> _snap_last;
  uint32_t _next_snap = 0;
  ContactInfo _contacts[MAX_CONTACTS];
  int _num_contacts = 0;
  uint32_t _contacts_since = 0;
  bool _refresh_pending = false;
  bool setContactFlags(ContactInfo* ci, uint8_t flags);
  bool _repeat = false;
  uint8_t _self_other[4] = {};   // multi_acks, advert_loc_policy, telemetry modes, manual_add_contacts (SELF_INFO)
  int8_t _max_tx = 22;
  std::string _app_name;
  char _scope[31] = "";
  meshsyd::PubKey _req_pub{};                                   // who the last uiSendRequest went to
  bool _refresh_again = false;                         // a change came in while a refresh was in flight
  std::vector<meshsyd::PubKey> _path_updates;                   // contacts whose path the node reported changed
  std::vector<std::function<void()>> _after_refresh;   // events that need the refreshed contacts (ACKs)
  ChannelDetails _channels[MAX_GROUP_CHANNELS];
  bool _chan_used[MAX_GROUP_CHANNELS] = {};
  std::deque<std::function<void()>> _events;
  int _noise = 0; float _rssi = 0; uint16_t _batt_mv = 0;
  uint32_t _next_stats = 0, _next_batt = 0, _next_mem = 0;
  bool _mem_ok = false; uint32_t _mem[3] = {};   // the node's heap (MeshSyd firmware): free, lowest, largest block
  uint32_t _next_gps = 0, _next_vars = 0, _gps_ms = 0;   // GPS: poll self telemetry while the node has one
  int8_t _gps_set = -1;   // the node's "gps" setting: -1 none, 0 off, 1 on
  bool _gps_fix = false; double _gps_lat = 0, _gps_lon = 0, _gps_alt = 0;
  double _adv_lat = 0, _adv_lon = 0;   // the position the node advertises (SELF_INFO)
  mesh::Packet _pkt;
  struct Echo {
    uint32_t tag = 0; uint8_t type = 0; uint8_t count = 0; uint32_t since = 0;
    std::vector<uint8_t> payload;   // exact payload once known
    uint8_t prefix[2] = {};          // DM: dest hash, src hash (until the first one is heard)
  } _echo[6];
  uint8_t _echo_next = 0;
  uint32_t _track_tag = 0; uint8_t _track_type = 0;
  void echoStart(const uint8_t* payload, size_t len, const uint8_t* prefix2);
  void onRawRx(int8_t snr4, int8_t rssi, const uint8_t* raw, size_t len);
  void onFeedPacket(const uint8_t* raw, size_t len, const std::string& origin, const std::string& origin_id,
                    int8_t snr4, int8_t rssi);   // MQTT feed
  // payload hashes seen (several observers send the same packet) and payload+observer hashes (each observer once)
  uint32_t _feed_seen[32] = {}, _feed_seen_o[64] = {}; uint8_t _feed_next = 0, _feed_next_o = 0;
  uint8_t _self_pub[PUB_KEY_SIZE] = {};
  uint32_t _next_ident = 0;   // MQTT observer identity refresh
  bool _signing = false;      // asking the node to sign the observer's login token
};
