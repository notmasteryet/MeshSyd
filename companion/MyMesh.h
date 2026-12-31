#pragma once

#include <Arduino.h>
#include <Mesh.h>

/*------------ Frame Protocol --------------*/
#define FIRMWARE_VER_CODE 14

#ifndef FIRMWARE_BUILD_DATE
#define FIRMWARE_BUILD_DATE "3 Dec 2026"
#endif

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "v1.19.0"
#endif

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
#include <InternalFileSystem.h>
#elif defined(RP2040_PLATFORM)
#include <LittleFS.h>
#elif defined(ESP32)
#include <SPIFFS.h>
#endif

#include "DataStore.h"
#include <helpers/CompanionNodePrefs.h>

#include <RTClib.h>
#include <helpers/ArduinoHelpers.h>
#include <helpers/BaseSerialInterface.h>
#include <helpers/IdentityStore.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/StaticPoolPacketManager.h>
#include <target.h>

/* ---------------------------------- CONFIGURATION ------------------------------------- */

#ifndef LORA_FREQ
#define LORA_FREQ 915.0
#endif
#ifndef LORA_BW
#define LORA_BW 250
#endif
#ifndef LORA_SF
#define LORA_SF 10
#endif
#ifndef LORA_CR
#define LORA_CR 5
#endif
#ifndef LORA_TX_POWER
#define LORA_TX_POWER 20
#endif
#ifndef MAX_LORA_TX_POWER
#define MAX_LORA_TX_POWER LORA_TX_POWER
#endif

#ifndef MAX_CONTACTS
#define MAX_CONTACTS 100
#endif

#ifndef OFFLINE_QUEUE_SIZE
#define OFFLINE_QUEUE_SIZE 16
#endif

#ifndef BLE_NAME_PREFIX
#define BLE_NAME_PREFIX "MeshCore-"
#endif

#include <helpers/BaseChatMesh.h>
#include <helpers/TransportKeyStore.h>
#include <helpers/MeshEventListener.h>
#include "MeshSydEvents.h"   // MeshSyd UI events (ui/)

/* -------------------------------------------------------------------------------------- */

#define REQ_TYPE_GET_STATUS             0x01 // same as _GET_STATS
#define REQ_TYPE_KEEP_ALIVE             0x02
#define REQ_TYPE_GET_TELEMETRY_DATA     0x03

struct AdvertPath {
  uint8_t pubkey_prefix[7];
  uint8_t path_len;
  char    name[32];
  uint32_t recv_timestamp;
  uint8_t path[MAX_PATH_SIZE];
};

class MyMesh : public BaseChatMesh, public DataStoreHost {
public:
  MyMesh(mesh::Radio &radio, mesh::RNG &rng, mesh::RTCClock &rtc, SimpleMeshTables &tables, DataStore& store);

  void begin();
  void startInterface(BaseSerialInterface &serial);
  void setListener(MeshEventListener* listener) { _listener = listener; }
#ifdef MESHSYD_FEED   // MyMeshFeed.cpp: MQTT feed and observer (host/mqtt/MqttFeed.h)
  void feedLoop();
  uint32_t uiRxTimestamp() const { return _rx_ts; }   // of the channel message onChannelMessageRecv() is about
#endif
  void setUiEvents(MeshSydEvents* ui) { _ui_events = ui; }   // MeshSyd: events beyond MeshEventListener

  const char *getNodeName();
  NodePrefs *getNodePrefs();
  uint32_t getBLEPin();
  void setBLEPin(uint32_t active_pin);

  void loop();
  void handleCmdFrame(size_t len);

  void enterCLIRescue() override;
  void savePrefs() override {
    _prefs.node_lat = sensors.node_lat;
    _prefs.node_lon = sensors.node_lon;
    _store->savePrefs(_prefs);
    _prefs.clearDirty();
  }

protected:
  float getAirtimeBudgetFactor() const override;
  int getInterferenceThreshold() const override;
  bool getCADEnabled() const override;
  int getAGCResetInterval() const override {
    return ((int)_prefs.agc_reset_interval) * 4000;   // milliseconds
  }
  int calcRxDelay(float score, uint32_t air_time) const override;
  uint32_t getRetransmitDelay(const mesh::Packet *packet) override;
  uint32_t getDirectRetransmitDelay(const mesh::Packet *packet) override;
  uint8_t getExtraAckTransmitCount() const override;
  bool filterRecvFloodPacket(mesh::Packet* packet) override;
  bool allowPacketForward(const mesh::Packet* packet) override;

  void sendFloodScoped(const TransportKey& scope, mesh::Packet* pkt, uint32_t delay_millis);
  void sendFloodScoped(const ContactInfo& recipient, mesh::Packet* pkt, uint32_t delay_millis=0) override;
  void sendFloodScoped(const mesh::GroupChannel& channel, mesh::Packet* pkt, uint32_t delay_millis=0) override;

  void logRxRaw(float snr, float rssi, const uint8_t raw[], int len) override;
  void logTx(mesh::Packet* pkt, int len) override;
  void logRx(mesh::Packet* pkt, int len, float score) override;
  uint32_t ui_track_tag = 0;
  uint8_t  ui_track_type = 0;
#ifdef MESHSYD_FEED
  uint32_t _rx_ts = 0;
  uint32_t _feed_ident_ms = 0;
  uint32_t _feed_seen[32] = {}, _feed_seen_o[64] = {};   // feed packets seen (hashes): the packet; packet + observer
  uint8_t  _feed_next = 0, _feed_next_o = 0;
  void feedObserve(const uint8_t* raw, int len, float snr, float rssi);
  void onFeedPacket(const uint8_t* raw, size_t len, const char* origin, const char* origin_id, bool sig, float snr, int rssi);
#endif
  struct UiEcho { uint32_t tag; uint8_t count; uint8_t hash[MAX_HASH_SIZE]; } ui_echo[6] = {};
  uint8_t  ui_echo_next = 0;
  bool isAutoAddEnabled() const override;
  bool shouldAutoAddContactType(uint8_t type) const override;
  bool shouldOverwriteWhenFull() const override;
  uint8_t getAutoAddMaxHops() const override;
  void onContactsFull() override;
  void onContactOverwrite(const uint8_t* pub_key) override;
  bool onContactPathRecv(ContactInfo& from, uint8_t* in_path, uint8_t in_path_len, uint8_t* out_path, uint8_t out_path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) override;
  void onDiscoveredContact(ContactInfo &contact, bool is_new, uint8_t path_len, const uint8_t* path) override;
  void onContactPathUpdated(const ContactInfo &contact) override;
  ContactInfo* processAck(const uint8_t *data) override;
  void queueMessage(const ContactInfo &from, uint8_t txt_type, mesh::Packet *pkt, uint32_t sender_timestamp,
                    const uint8_t *extra, int extra_len, const char *text);

  void onMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                     const char *text) override;
  void onCommandDataRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                         const char *text) override;
  void onCLICommandRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                         const char *text, char* reply) override;
  void onSignedMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                           const uint8_t *sender_prefix, const char *text) override;
  void onChannelMessageRecv(const mesh::GroupChannel &channel, mesh::Packet *pkt, uint32_t timestamp,
                            const char *text) override;
  void onChannelDataRecv(const mesh::GroupChannel &channel, mesh::Packet *pkt, uint16_t data_type,
                         const uint8_t *data, size_t data_len) override;

  uint8_t onContactRequest(const ContactInfo &contact, uint32_t sender_timestamp, const uint8_t *data,
                           uint8_t len, uint8_t *reply) override;
  void onContactResponse(const ContactInfo &contact, const uint8_t *data, uint8_t len) override;
  void onControlDataRecv(mesh::Packet *packet) override;
  void onRawDataRecv(mesh::Packet *packet) override;
  void onTraceRecv(mesh::Packet *packet, uint32_t tag, uint32_t auth_code, uint8_t flags,
                   const uint8_t *path_snrs, const uint8_t *path_hashes, uint8_t path_len) override;

  uint32_t calcFloodTimeoutMillisFor(uint32_t pkt_airtime_millis) const override;
  uint32_t calcDirectTimeoutMillisFor(uint32_t pkt_airtime_millis, uint8_t path_len) const override;
  void onSendTimeout() override;

  // DataStoreHost methods
  bool onContactLoaded(const ContactInfo& contact) override { return addContact(contact); }
  bool getContactForSave(uint32_t idx, ContactInfo& contact) override { return getContactByIdx(idx, contact); }
  bool onChannelLoaded(uint8_t channel_idx, const ChannelDetails& ch) override { return setChannel(channel_idx, ch); }
  bool getChannelForSave(uint8_t channel_idx, ChannelDetails& ch) override { return getChannel(channel_idx, ch); }

  void clearPendingReqs() {
    pending_login = pending_status = pending_telemetry = pending_discovery = pending_req = 0;
  }

public:
  // On-device UI helpers (MeshSyd): same effect as the app's CMD_RESET_PATH / CMD_REMOVE_CONTACT / CMD_SEND_TRACE_PATH
  bool uiResetPath(const uint8_t* pub_key);
  void uiFlushContacts() { if (dirty_contacts_expiry) { saveContacts(); dirty_contacts_expiry = 0; } }   // before sleep
  int  uiAddChannel(const char* name, const uint8_t* secret16);   // returns slot or -1 (-2 = key already used)
  bool uiRemoveChannel(int idx);
  int  uiAddContact(const char* name, const uint8_t* pub_key, uint8_t type);   // 1 ok, 0 table full, -1 exists
  bool uiAdvert(bool flood);   // flood uses the default scope, like the app
  int  getRecentlyHeard(AdvertPath dest[], int max_num);   // removed upstream in 1.19 (old UI); MeshSyd Home uses it
  bool uiSetPath(const uint8_t* pub_key, const uint8_t* path, uint8_t hops, uint8_t hash_size);
  bool uiSetFavourite(const uint8_t* pub_key, bool fav);   // ContactInfo.flags bit 0, as the app sets it
  uint8_t uiTelemetryModes() const { return (_prefs.telemetry_mode_env << 4) | (_prefs.telemetry_mode_loc << 2) | _prefs.telemetry_mode_base; }
  bool uiSetTelemetryModes(uint8_t modes);
  bool uiSetContactPerms(const uint8_t* pub_key, uint8_t perms);   // flags bits 1..3: telemetry base / location / sensors
  bool uiRemoveContact(const uint8_t* pub_key);
  bool uiSendTrace(const uint8_t* path, uint8_t path_len, uint8_t flags, uint32_t tag, uint32_t& est_timeout);
  int  uiSendLogin(const uint8_t* pub_key, const char* password, uint32_t& est_timeout);
  int  uiSendStatusReq(const uint8_t* pub_key, uint32_t& est_timeout);
  int  uiSendCli(const uint8_t* pub_key, const char* text, uint32_t& est_timeout);
  // The UI read a conversation (kind 0 contact: key prefix, 1 channel: id6[0] index): a connected MeshSyd app
  // clears its unread too (PUSH_MESHSYD_READ), once it has fetched the messages queued for it
  void uiMarkRead(uint8_t kind, const uint8_t* id6);
  void uiUnread(uint8_t kind, const uint8_t* id6);   // a new unread one there: a read still waiting is void
  // The UI sent a text message (kind 0 contact: key prefix, 1 channel: id6[0] index; ts = its timestamp): a MeshSyd
  // app adds it to its history too (PUSH_MESHSYD_SENT). Up to 4 wait for the app.
  void uiNoteSent(uint8_t kind, const uint8_t* id6, uint32_t ts, const char* text);
  // A request (REQ_TYPE_* + params) to a logged-in server; the reply comes to the listener's
  // onUnhandledResponse() with tag = the returned tag.
  int  uiSendRequest(const uint8_t* pub_key, const uint8_t* data, uint8_t len, uint32_t& tag, uint32_t& est_timeout);
  // Client repeat (forward other nodes' packets), as the app sets it with CMD_SET_RADIO_PARAMS.
  // Refused (false) on frequencies outside the client-repeat list, like the app's command.
  bool uiSetRepeat(bool en);
  bool uiSetPathHashSize(uint8_t bytes);   // 1..3: bytes per hop in our floods' paths (CMD_SET_PATH_HASH_MODE)
  // Default flood scope (region): floods carry a transport code from key = sha256("#name")[0..16];
  // repeaters with a region map forward only floods of regions they allow. Empty name = none.
  bool uiSetDefaultScope(const char* name);
  // About: this firmware's MeshCore version, build date and board
  const char* uiFwVersion() const { return FIRMWARE_VERSION; }
  const char* uiFwBuildDate() const { return FIRMWARE_BUILD_DATE; }
  const char* uiDeviceName() const;
  const char* uiDefaultScope() const { return _prefs.default_scope_name; }
  bool uiRepeatEnabled() const { return _prefs.isRepeatEn(); }
  bool uiRepeatAllowed() const { return isValidClientRepeatFreq((uint32_t)(_prefs.freq * 1000 + 0.5f)); }
  uint32_t ui_fwd_count = 0;   // packets we let through for forwarding since boot (approximate)
  // "Heard N repeats": the next transmitted packet of this payload type is tagged, and
  // every later reception of the same packet hash counts as an echo from a repeater.
  // Boot time (RTC chip or ESP32 backup) may be stale: until something authoritative sets it, let the
  // phone app move the clock backward too.
  bool clock_trusted = false;
  void uiTrackNextTx(uint32_t ui_tag, uint8_t payload_type) { ui_track_tag = ui_tag; ui_track_type = payload_type; }
  uint8_t uiPathHashSize() const { return _prefs.path_hash_mode + 1; }   // bytes per hop in our floods' paths
  // Radio settings from the UI (as CMD_SET_RADIO_PARAMS / CMD_SET_RADIO_TX_POWER; repeat unchanged)
  bool uiSetRadio(float freq, float bw, uint8_t sf, uint8_t cr);
  bool uiSetTxPower(int8_t dbm);
  bool uiRxBoost() const { return _prefs.rx_boosted_gain; }   // the setting (power save may have it off for now)
  bool uiSetRxBoost(bool on);
  int8_t uiMaxTxPower() const { return MAX_LORA_TX_POWER; }
  // Power save near a repeater: RX boosted gain off and TX power cut by NEAR_SAVE_TX_CUT dB. Mode 0 off,
  // 1 auto (while a known repeater is heard strongly), 2 always. The UI keeps the mode and sets it at boot;
  // _prefs (tx_power_dbm, rx_boosted_gain) keep the configured values.
  void uiSetNearSave(uint8_t mode);
  uint8_t uiNearSaveMode() const { return _ns_mode; }
  bool uiNearSaveActive() const { return _ns_active; }
  int8_t uiTxPowerNow() const;   // what the radio transmits at now
  // The strongest known repeater heard lately: its name and link margin (dB above the SF's demodulation floor)
  bool uiNearRepeater(char* name, size_t n, int* margin_db) const;
  const uint8_t* selfPubKey() const { return self_id.pub_key; }
  // Identity key (64 bytes: private + public), from the device's own UI. Export: 1 ok. Import: 1 ok,
  // 0 invalid key, -2 can't save. Contacts are reloaded (their shared secrets depend on our key).
  int uiExportKey(uint8_t out[64]);
  int uiImportKey(const uint8_t key[64]);

#if ENV_INCLUDE_GPS == 1
  void applyGpsPrefs() {
    if (_prefs.gps_interval > 0 &&
        sensors.getSettingByKey("gps_interval") != nullptr) {
      char interval[11];
      snprintf(interval, sizeof(interval), "%lu", (unsigned long)_prefs.gps_interval);
      sensors.setSettingValue("gps_interval", interval);
    }
    _prefs.getGpsPrefs()->apply(sensors);
  }
#endif

  // To check if there is pending work
  bool hasPendingWork() const;

private:
  void writeOKFrame();
  void writeErrFrame(uint8_t err_code);
  void writeDisabledFrame();
  void writeContactRespFrame(uint8_t code, const ContactInfo &contact);
  void updateContactFromFrame(ContactInfo &contact, uint32_t& last_mod, const uint8_t *frame, int len);
  void addToOfflineQueue(const uint8_t frame[], int len);
  int getFromOfflineQueue(uint8_t frame[]);
  int getBlobByKey(const uint8_t key[], int key_len, uint8_t dest_buf[]) override { 
    return _store->getBlobByKey(key, key_len, dest_buf);
  }
  bool putBlobByKey(const uint8_t key[], int key_len, const uint8_t src_buf[], int len) override {
    return _store->putBlobByKey(key, key_len, src_buf, len);
  }

  void checkCLIRescueCmd();

  // power save near a repeater (uiSetNearSave)
  struct NearRpt { uint8_t pub[6]; float margin; uint8_t n; unsigned long at; };
  NearRpt _ns_rpt[4] = {};
  uint8_t _ns_mode = 0;
  bool _ns_active = false;
  float _ns_last_rssi = 0;
  unsigned long _ns_suspend_until = 0, _ns_echo_deadline = 0, _ns_next_check = 0;
  uint8_t _ns_echo_hash[MAX_HASH_SIZE];
  uint8_t _ns_misses = 0;
  void nearSaveRx(mesh::Packet* pkt);
  void nearSaveTx(mesh::Packet* pkt);
  void nearSaveCheck();
  void applyRadioPower();
  bool handleCommand(const char* text, uint32_t sender_timestamp, char* reply);
  void checkSerialInterface();
  bool isValidClientRepeatFreq(uint32_t f) const;

  // helpers, short-cuts
  void saveChannels() { _store->saveChannels(this); }
  void saveContacts();

  DataStore* _store;
  NodePrefs _prefs;
  uint32_t pending_login;
  uint32_t pending_status;
  uint32_t pending_telemetry, pending_discovery;   // pending _TELEMETRY_REQ
  uint32_t pending_req;   // pending _BINARY_REQ
  BaseSerialInterface *_serial;
  MeshEventListener* _listener;
  MeshSydEvents* _ui_events = nullptr;
  bool _app_meshsyd = false;     // the connected app is MeshSyd: it takes our own pushes
  uint8_t _read_pend[4][7];      // reads to tell the app: [kind, id6]
  uint8_t _read_n = 0;
  void flushReads();
  struct SentNote { uint8_t len; uint8_t f[MAX_FRAME_SIZE]; };   // a PUSH_MESHSYD_SENT frame, ready
  SentNote* _sent_pend = nullptr;   // heap, 4 (on first use)
  uint8_t _sent_n = 0;
  void flushSent();

  ContactsIterator _iter;
  uint32_t _iter_filter_since;
  uint32_t _most_recent_lastmod;
  uint32_t _active_ble_pin;
  bool _iter_started;
  bool _cli_rescue;
  bool send_unscoped;   // force un-scoped flood (instead of using send_scope)
  char cli_command[80];
  char reply_buf[166];
  uint8_t app_target_ver;
  uint8_t *sign_data;
  uint32_t sign_data_len;
  unsigned long dirty_contacts_expiry;

  TransportKey send_scope;

  uint8_t cmd_frame[MAX_FRAME_SIZE + 1];
  uint8_t out_frame[MAX_FRAME_SIZE + 1];
  CayenneLPP telemetry;

  struct Frame {
    uint8_t len;
    uint8_t buf[MAX_FRAME_SIZE];

    bool isChannelMsg() const;
  };
  int offline_queue_len;
#ifdef MESHSYD_OQ_FILE
  // MeshSyd (CYD): the frames wait in a slot file on flash, not in RAM; RAM keeps their order and kind.
  File    _oq_file;
  uint8_t _oq_slot[OFFLINE_QUEUE_SIZE];   // FIFO order: the file slot of each queued frame
  uint8_t _oq_chan[OFFLINE_QUEUE_SIZE];   // ... 1 = a channel message (dropped first when full)
  bool oqOpen();
  int  oqFreeSlot() const;
  bool oqWrite(int slot, const uint8_t* frame, int len);
#else
  Frame offline_queue[OFFLINE_QUEUE_SIZE];
#endif

  struct AckTableEntry {
    unsigned long msg_sent;
    uint32_t ack;
    ContactInfo* contact;
  };
  #define EXPECTED_ACK_TABLE_SIZE 8
  AckTableEntry expected_ack_table[EXPECTED_ACK_TABLE_SIZE]; // circular table
  int next_ack_idx;

  #define ADVERT_PATH_TABLE_SIZE   16
  AdvertPath advert_paths[ADVERT_PATH_TABLE_SIZE]; // circular table
};

extern MyMesh the_mesh;
