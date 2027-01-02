#pragma once

// MeshSyd: LVGL 8 interface for MeshCore companions. Drop-in replacement for companion-new (same UITask class).
// Shared logic: core/*.cpp. Views: touch/*.cpp (CYD 240x320, desktop, Android, web), pocket/UIPocket.cpp (C6 320x172 encoder).

#include <vector>
#include <string>
#include <MeshCore.h>
#include <helpers/ui/DisplayDriver.h>
#include <helpers/SensorManager.h>
#include <helpers/MultiSerialInterface.h>
#include <Arduino.h>

#include <helpers/ui/AbstractUITask.h>
#include <helpers/CompanionNodePrefs.h>
#ifdef MESHSYD_HOST
  #define MESHSYD_FEED   // the MQTT feed and observer (firmware: a build flag, for boards with Wi-Fi and PSRAM)
#endif
#ifdef MESHSYD_FEED
#include <vector>
#endif
#include "FeedPkt.h"
class BaseChatMesh;

#ifndef SYD_MAX_MSGS
  #ifdef MESHSYD_HOST
    #define SYD_MAX_MSGS 200    // desktop/Android/web: the newest in RAM, older ones in the archive
  #else
    #define SYD_MAX_MSGS 48
  #endif
#endif
#ifndef SYD_MAX_CONVS
  #define SYD_MAX_CONVS 24
#endif
#define SYD_MSG_LEN 160
#define SYD_NOTE_LEN 501   // a contact note (free text, lines), with its 0
#ifndef SYD_NOTES_BYTES
  #ifdef MESHSYD_HOST
    #define SYD_NOTES_BYTES 65536   // all notes together
  #else
    #define SYD_NOTES_BYTES 8192
  #endif
#endif
#define SYD_CONSOLE_LEN 1536

enum class SydScreen : uint8_t { Home, Chats, Conversation, Compose, Contacts, Settings, EditName, ContactDetail, Login, Status, Console, CliInput, PathEdit, PathInput, ChannelName, ChannelKey, ChannelInfo, ContactName, ContactKey, ContactType, SharePick, Activity, MsgInfo, Neighbors, RegionName, ContactSearch, About, FeedInput, FeedSettings, RadioSettings, NodeInfo, Telemetry, Repeater, RptPassword, Sensor, MapSettings, MapUrl, ContactNote, WifiSettings, WifiInput, OfflineMap, Terrain };

#ifdef MESHSYD_OFFLINE_MAP   // experimental: a map file on the SD card (host: $MESHSYD_MAP), drawn here (touch/OfflineMap.cpp)
#define MESHSYD_MAP_DEM 4
bool meshsyd_map_open();   // platform: find and open them: up to 4 *.msmap (files 0-3) and 4 *.msdem (4-7), by name
bool meshsyd_map_read(int file, uint32_t at, void* buf, uint32_t n);   // platform: n bytes, all or false
bool meshsyd_terrain_ready();                                 // and heights (.msdem)
bool meshsyd_elevation(double lat, double lon, float& m);
bool meshsyd_map_known();                                     // found already (doesn't look)
bool meshsyd_map_ready();                                     // there is one, and it can be read
#endif

#ifdef MESHSYD_HOST
void meshsyd_notify(const char* conv, const char* text);   // host: system notification (Android), else nothing
void meshsyd_open_map(const char* maps, const char* contacts);   // host: community maps ("first\nname\turl\n..."; contacts "key\tname\n"): Android a web view, else the browser
void meshsyd_present_now();   // host: draw and show the screen at once (UITask::busy)
void meshsyd_copy(const char* text);                       // host: to the clipboard
bool meshsyd_can_open_map();   // host: a map is possible here (not Android 4.4: its web view is too old)
void meshsyd_paste_contact();   // host: the clipboard's text to UITask::addContactFromText (the browser: a moment later)
void meshsyd_paste();   // host: the clipboard's text into the open field (the browser: a moment later)
// Pictures of nodes, by the first 4 bytes of the key, app wide (host/app/Pictures.cpp). The platform picks
// and writes them (meshsyd_pick_picture: Android's picker, the browser's file chooser) and then calls
// meshsyd_pictures_changed(); the main loop rebuilds the screen when the generation moves.
std::string meshsyd_picture_path(const uint8_t* key4);
const void* meshsyd_picture(const uint8_t* key4, int px);   // an lv_img_dsc_t, px x px (real pixels), or null
bool meshsyd_has_picture(const uint8_t* key4);
void meshsyd_remove_picture(const uint8_t* key4);
void meshsyd_pictures_changed();
unsigned meshsyd_pictures_generation();
bool meshsyd_can_pick_picture();
void meshsyd_pick_picture(const uint8_t* key4);
bool meshsyd_can_scan_qr();   // a camera QR scanner (Android); a meshcore:// result goes to openLink
void meshsyd_scan_qr();
#endif
#ifdef MESHSYD_FEED
// MQTT feed settings (host/mqtt/MqttFeed.cpp). Fields: 0 server (host[:port]), 1 user, 2 password, 3 IATA.
// MQTT, two sections with their own broker: the feed (read what observers heard) and the observer (publish
// what our radio hears). obs: the observer's.
void meshsyd_feed_status(char* buf, size_t n, bool obs = false);
void meshsyd_feed_get(int field, char* buf, size_t n);   // 0 server, 1 user, 2 password, 3 IATA; 4..7 the observer's
void meshsyd_feed_set(int field, const char* v);
bool meshsyd_feed_on();                 // read the feed
bool meshsyd_feed_any();                // either section on (and set up)
bool meshsyd_feed_shared();             // both on one connection (same broker and login)
void meshsyd_feed_line(char* buf, size_t n);    // both sections in one line (Home)
void meshsyd_feed_short(char* buf, size_t n);   // both, short: "Reading · Observing" (the Settings row)
int  meshsyd_feed_state();   // both: 0 off, 1 connecting, 2 up (either), 3 error
void meshsyd_feed_enable(bool on);
bool meshsyd_feed_observing();          // publish what our radio hears (meshcore/<IATA>/<key>/packets)
void meshsyd_feed_set_observe(bool on);
bool meshsyd_feed_obs_node_key();       // observer login: the node's key, else its own user and password
void meshsyd_feed_set_obs_node_key(bool on);
bool meshsyd_feed_awake();               // Android: stay awake while connected with the feed on
void meshsyd_feed_set_awake(bool on);
#endif
#ifdef MESHSYD_BOARD_SOUND   // the variant: a short sound for a new message (dm: direct, else channel); returns at once
void meshsyd_board_sound(bool dm);
#endif
#ifdef MESHSYD_BOARD_SPEECH   // the variant: reads text aloud with a Wyoming server ("host[:port]"); returns at once, in turn with the sounds
void meshsyd_say(const char* server, const char* text);
void meshsyd_say_stop();
const char* meshsyd_say_error();   // why the last one failed, once; else null
const char* meshsyd_mic_start(const char* server);   // record and send on, for the text; null, or why not
void meshsyd_mic_stop();           // the end of what's said: now the text
void meshsyd_mic_cancel();
bool meshsyd_mic_busy();
int  meshsyd_mic_poll(std::string& text, const char*& error);   // 0 idle, 4 getting ready, 1 recording, 2 waiting, 3 done (once): text, or error
#endif
#ifdef MESHSYD_BOARD_GPS   // the variant: the board's own GPS (Settings > GPS)
void meshsyd_gps_status(char* buf, size_t n);
void meshsyd_gps_toggle();
int  meshsyd_gps_state();   // 0 off (or no GPS found), 1 searching, 2 has a fix
#endif
#ifdef MESHSYD_WIFI   // companion/MeshSydWifi.cpp: this device's Wi-Fi (for MQTT and the clock)
struct WifiNet { char ssid[33]; int8_t rssi; bool open; };
bool meshsyd_wifi_on();
void meshsyd_wifi_enable(bool on);
bool meshsyd_wifi_up();                               // connected, with an address
const char* meshsyd_wifi_ssid();
bool meshsyd_wifi_has_password();
void meshsyd_wifi_set(const char* ssid, const char* password);   // null: leave as it is; saves and reconnects
void meshsyd_wifi_status(char* buf, size_t n, bool brief);       // "Off", "Connecting", "home · 192.168.1.20 · -61 dBm"
void meshsyd_wifi_scan();                             // starts one; ends in the background
int  meshsyd_wifi_nets(WifiNet* out, int max);        // -1: still scanning; strongest first, each name once
void meshsyd_wifi_loop();
#endif

// A value sampled at a regular interval, kept so a tiny graph can use a logarithmic time axis: tier k
// holds 1-2 averages of 2^k samples each (an exponential histogram), so ~2 points per doubling of age.
// 13 tiers x 2 x 8 B; at one sample per 15 s it reaches back ~3 days. RAM only, since boot.
struct LogSeries {
  enum { TIERS = 13 };
  struct E { uint32_t t; int16_t v; uint16_t n; };   // mean time (uptime s), mean value, samples
  E e[TIERS][2];
  uint8_t cnt[TIERS] = {};
  void add(uint32_t t_s, int16_t v) { E x = { t_s, v, 1 }; push(0, x); }
  bool empty() const { return cnt[0] == 0; }
  // oldest first
  template <class F> void each(F f) const {
    for (int k = TIERS - 1; k >= 0; k--) for (int i = 0; i < cnt[k]; i++) f(e[k][i]);
  }
private:
  void push(int k, const E& x) {
    if (k >= TIERS) return;   // older than the last tier: dropped
    if (cnt[k] == 2) {
      const E& a = e[k][0]; const E& b = e[k][1];
      uint32_t n = (uint32_t)a.n + b.n;
      E m;
      m.n = (uint16_t)(n > 65535 ? 65535 : n);
      m.v = (int16_t)(((int32_t)a.v * a.n + (int32_t)b.v * b.n) / (int32_t)n);
      m.t = (uint32_t)(((uint64_t)a.t * a.n + (uint64_t)b.t * b.n) / n);
      cnt[k] = 0;
      push(k + 1, m);
    }
    e[k][cnt[k]++] = x;
  }
};

struct SydMsg {
  uint32_t ts;           // epoch (our clock)
  uint32_t ack;          // expected ACK crc for outgoing DMs; sent channel message: the packet's timestamp (Retry);
                         // received: frequency error, Hz (int32) if tag == 1
  uint8_t  conv;         // index into _convs
  uint8_t  out;          // 1 = sent by us
  uint8_t  status;       // 0 none, 1 sending, 2 delivered, 3 failed, 4 sent but not confirmed (no ACK after retries)
  uint8_t  echoes;       // times we heard a repeater re-send it
  uint32_t tag;          // echo-tracking id for outgoing messages; received: 1 = 'ack' holds a frequency error
  char     sender[24];   // channel messages: who said it
  char     text[SYD_MSG_LEN];
  uint8_t  hops;         // sent DM, delivered: route length + 1 (1 = zero hop); received: hops + 1 if it
                         // came by flood; 0 = unknown / came by a direct route
  uint8_t  route;        // sent DM: SYD_ROUTE_* + 1; received: 1 = by flood, 2 = by a direct route, 3 = only via
                         // the MQTT feed (our radio missed it: shown dimmed); 0 = unknown
  int8_t   snr4;         // received: SNR x 4
  uint8_t  attempts;     // sent DM: attempts made; channel message (sent or received): observers that reported
                         // it over the MQTT feed (host)
#ifdef MESHSYD_FEED
  uint32_t sts;          // received channel message: the sender's timestamp (radio and MQTT copies of one packet
                         // carry the same one); 0 = unknown (older history)
#endif
};
#define SYD_MSG_V1_SIZE offsetof(SydMsg, hops)   // history files written before 'hops' (migrated on load)
#ifdef MESHSYD_FEED
#define SYD_MSG_V2_SIZE offsetof(SydMsg, sts)    // host history written before 'sts'
#else
#define SYD_MSG_V2_SIZE sizeof(SydMsg)
#endif

// Per-message history (RAM only, since boot): each send attempt, each repeat heard, the ACK.
// One ring for all messages, keyed by SydMsg.tag. Shown by the message's Details.
#define SYD_MAX_HEARD 40
#define SYD_FEI_NONE  INT16_MIN
enum : uint8_t { HE_SENT, HE_ECHO, HE_ACK };
// Relays of a message: the repeaters that re-sent it (their path hashes), from every copy we know of: echoes
// of ours and later repeats our radio heard (1), and the paths of observers' copies (2, MQTT). RAM; the host
// keeps them in a file next to the history (core/Relays.cpp).
#define SYD_RELAY_HOPS 12
struct SydRelays {
  uint32_t key;          // UITask::msgKey of the message (0: free)
  uint32_t ts;           // the message's ts (to drop entries whose message is gone)
  uint8_t  hsz;          // bytes per hash (1..3)
  uint8_t  n;            // relays known
  uint8_t  far;          // the most hops any copy had travelled
  uint8_t  h[SYD_RELAY_HOPS][3];
  uint8_t  src[SYD_RELAY_HOPS];   // bit 0: our radio heard it via this one; bit 1: in an observer's copy
};
#ifdef MESHSYD_FEED
  #define SYD_MAX_RELAYS 96
#else
  #define SYD_MAX_RELAYS 16
#endif

struct SydHeard {
  uint32_t tag;
  uint32_t ms;           // millis()
  uint8_t  kind;         // HE_*
  uint8_t  path_len;     // SENT: the route's out_path_len (0xFF flood); ECHO: packet path_len; ACK: hops
  uint8_t  hop[2];       // ECHO: hash of the repeater we heard it from (last hop)
  int8_t   snr4;         // ECHO: SNR x 4
  int8_t   rssi;         // ECHO: dBm
  int16_t  fei;          // ECHO: frequency error of the repeat, Hz (SYD_FEI_NONE: not measured)
};

// A repeater's neighbour list (REQ_TYPE_GET_NEIGHBOURS reply), strongest first.
#define SYD_MAX_NEIGHBORS 11       // what fits one reply with 6-byte key prefixes
struct SydNeighbor { uint8_t pub[6]; uint32_t ago; int8_t snr4; };
// Repeater mode (host: the link is a repeater's USB console): its stats-core / -radio / -packets and clock
struct SydRpt {
  bool have = false;
  unsigned long at = 0;
  uint32_t batt_mv = 0, uptime = 0, errors = 0, queue = 0, tx_air = 0, rx_air = 0;
  int noise = 0, rssi = 0; float snr = 0;
  uint32_t recv = 0, sent = 0, flood_tx = 0, direct_tx = 0, flood_rx = 0, direct_rx = 0, recv_err = 0;
  char clock[40] = "", board[32] = "", radio[40] = "", tx[8] = "";
  char guest[20] = "";   // its guest password ("" = none: a room is then open to all)
  uint32_t clock_epoch = 0;   // its clock (UTC) when read, at millis() 'at'; 0: unknown
};

// A sensor node (MeshCore simple_sensor and the like): its settings are the SensorManager's custom vars
// ("sensor list" -> "N vars\nkey=value\n...", "sensor set <key> <value>" -> "ok"), read over its CLI (USB, or a
// mesh login). Its readings are its telemetry (Cayenne LPP): over the mesh a telemetry request; on USB the
// optional "telemetry" command ("> <LPP hex>"), which stock firmware doesn't have.
#define SYD_SENSOR_VARS 16
struct SydSensorVar { char k[16]; char v[33]; };
struct SydSensor {
  uint8_t pub[6];        // whose (USB: the node's own key)
  uint8_t nvar, total;   // shown, and how many it has ("N vars")
  bool listed;           // "sensor list" answered (nvar 0: it has no settings)
  bool no_usb_telem;     // USB: it has no "telemetry" command
  SydSensorVar var[SYD_SENSOR_VARS];
};

// Carrier frequency error of what we hear from a node (it transmitted the packet itself: the
// originator of a zero-hop packet, or the last repeater of a flood). Radios that can measure it only.
#define SYD_FEI_SLOTS 24
struct SydFei { uint8_t pub[6]; int32_t last; int32_t sum; uint16_t n; uint32_t at; };

// Activity log (RAM only): what the mesh told us back, and interesting packets overheard. Newest first in the UI.
#ifdef MESHSYD_HOST
#define SYD_MAX_EVENTS 40
#else
#define SYD_MAX_EVENTS 20
#endif
enum : uint8_t { EV_ADVERT, EV_PATH, EV_CONTACT, EV_HEARD_ADVERT, EV_HEARD_TRACE };
struct SydEvent {
  uint32_t ts;           // epoch (0 if the clock wasn't set)
  uint32_t tag;          // adverts: echo-tracking tag; heard: advert key/time hash, trace tag
  uint8_t  kind;         // EV_*
  uint8_t  count;        // adverts: repeats heard; heard: copies heard
  uint8_t  flood;        // adverts: 1 flood, 0 zero hop; heard trace: most hops reached
  char     text[64];
};

// Device-side DM auto-retry (RAM only; not part of the saved history).
// Every attempt reuses the original timestamp, so the recipient sees one message; each attempt has its own
// ACK hash, and an ACK for any attempt confirms delivery (also late, within the linger window).
#define SYD_MAX_RETRY     4
#define RETRY_DIRECT_TRIES 3     // with a known route: 3 direct tries, then 1 flood (route reset)
#define RETRY_FLOOD_TRIES  3     // without a route: 3 flood tries
#define RETRY_LINGER_MS   60000  // keep listening for a late ACK after giving up
// How a DM is routed (the MeshCore app's choices). Auto: the known path, else flood; the last retry
// resets the path and floods. Direct: zero hop (only a node in radio range gets it). Flood: through
// every repeater (the ACK teaches the node a fresh path). Direct and Flood apply to that one message:
// the stored path is not changed.
#define SYD_ROUTE_AUTO   0
#define SYD_ROUTE_DIRECT 1
#define SYD_ROUTE_FLOOD  2
struct SydRetry {
  uint32_t tag;          // SydMsg.tag of the message (0 = slot free)
  uint8_t  pub[6];
  uint32_t send_ts;      // timestamp sent on the wire (same for all attempts)
  uint8_t  attempt;      // attempts sent so far
  uint8_t  total;        // planned attempts
  bool     done;         // gave up; only waiting for a late ACK
  uint8_t  route;        // SYD_ROUTE_*
  uint32_t acks[4];
  unsigned long deadline;
};

struct SydConv {
  uint8_t  used;
  uint8_t  is_channel;
  uint8_t  chan_idx;
  uint8_t  pub_prefix[6];
  uint8_t  type;          // ADV_TYPE_* for contacts
  uint16_t unread;
  uint32_t last_ts;
  char     name[32];
  char     last[55];
  uint8_t  muted;         // no unread count, LED, screen wake or notification (was last[55]: always 0 in old files)
};

#ifdef MESHSYD_HOST
#define UI_BRIGHTNESS(b) 255   // desktop/Android: the system's brightness (no slider)
#else
#define UI_BRIGHTNESS(b) (b)
#endif

int meshsyd_lpp_item(uint8_t type, const uint8_t* v, char* k, size_t kn, char* out, size_t on);   // Cayenne LPP: name, value; size (0 unknown)

struct SydPrefs {
  uint8_t  magic = 0xC7;
  uint8_t  brightness = 160;
  uint8_t  screen_off_idx = 1;   // 15s, 30s, 1m, 5m, never
  int8_t   tz_hours = 0;         // UTC offset
  uint8_t  msg_led = 1;          // blink the RGB LED for unread messages
  uint8_t  kb_mode = 0;          // desktop/Android: 0 auto (Android: device; desktop: device once one is seen), 1 on-screen, 2 device
  uint8_t  text_size = 5;        // desktop/Android/web: index into MESHSYD_TEXT_SIZES (5 = 100%); main_sdl.cpp applies it
  uint8_t  clock_12h = 0;        // times as "3:05 PM" instead of "15:05"
  uint8_t  near_save = 0;        // power save near a repeater: 0 off, 1 auto, 2 always (companion MyMesh does it)
  uint8_t  msg_sound = 1;        // a sound for new messages (boards with MESHSYD_BOARD_SOUND)
  uint8_t  led_stop_idx = 1;     // stop blinking this long after the last new message: 5, 10, 30 min, never
  uint8_t  msg_speak = 0;        // announce: read new messages aloud (boards with MESHSYD_BOARD_SPEECH)
  char     speech_srv[48] = "";  // the Wyoming text-to-speech server, "host[:port]" (Settings > Speech)
  uint8_t  speech_on = 1;        // use it
  char     stt_srv[48] = "";     // voice typing: Wyoming "host[:port]" or whisper.cpp "http://host[:port]"; empty: speech_srv's host
  bool speechReady() const { return speech_on && speech_srv[0]; }
};
#define MESHSYD_TEXT_SIZES { 50, 60, 70, 80, 90, 100, 115, 130, 150 }   // percent: the whole UI scales, fonts stay sharp
#define MESHSYD_TEXT_SIZE_N 9

#ifndef MESHSYD_HOST
#include "MeshSydEvents.h"
class UITask : public AbstractUITask, public MeshSydEvents {   // firmware: companion/MyMesh's extra events
#else
class UITask : public AbstractUITask {
#endif
  DisplayDriver* _display = nullptr;
  SensorManager* _sensors = nullptr;
  NodePrefs* _node_prefs = nullptr;

  SydPrefs _prefs;
  SydMsg*  _msgs = nullptr;        // heap: SYD_MAX_MSGS entries
  uint16_t _msg_head = 0, _msg_count = 0;
  uint32_t _tag_ctr = 0;
  SydConv  _convs[SYD_MAX_CONVS];
  SydEvent _events[SYD_MAX_EVENTS];
  char     _reply_to[24] = "";   // Compose: replying to this channel sender
public:
  // A phone / app on Bluetooth (the PIN and the BT icon). Not hasConnection(): with USB enabled that's always
  // true (MeshCore's USB serial interface can't tell whether anything is listening).
  bool bleConnected() const;
  LogSeries _noise_hist, _batt_hist;   // Home sparklines: noise floor (dBm) every 15 s, battery (mV) every 60 s
  void sampleHistory();
private:
  SydRelays* _relays = nullptr;      // SYD_MAX_RELAYS entries (heap)
  uint8_t  _relays_head = 0;
  bool     _relays_dirty = false;
  unsigned long _meta_due = 0;       // redraw the chat then (a sent channel message may turn "not heard")
  void relayAdd(uint32_t key, uint32_t ts, uint8_t path_len, const uint8_t* path, uint8_t src);
  void relayAdd(const SydMsg& m, uint8_t path_len, const uint8_t* path, uint8_t src) { relayAdd(msgKey(m), m.ts, path_len, path, src); }
  int  relayLines(const SydMsg* m, char (*lines)[96], uint8_t* kinds, int n, int max) const;
  SydHeard _heard[SYD_MAX_HEARD];
  uint8_t  _heard_head = 0;
  void noteArrival(const mesh::Packet* pkt);
  void heardAdd(uint32_t tag, uint8_t kind, uint8_t path_len, const uint8_t* hop = nullptr, int8_t snr4 = 0, int8_t rssi = 0);
  int      _info_slot = -1;        // message shown by MsgInfo
  uint32_t _info_ts = 0;
  uint8_t  _ev_head = 0, _ev_count = 0;
  int      _last_advert = -1;      // index into _events of our latest advert (-1 none)
  void logEvent(uint8_t kind, const char* text, uint32_t tag = 0, uint8_t flood = 0);
  bool advertSend(bool flood);

  SydScreen _screen = SydScreen::Home;
  int       _open_conv = -1;
  int       _contact_filter = 0;   // 0 all, 1 people, 2 repeaters/rooms
  char      _ct_search[24] = "";   // Contacts: name substring (any case) or key hex prefix
  bool      _dirty = true;
  bool      _screen_on = true;
  bool      _swallow_touch = false;
  unsigned long _last_touch = 0, _next_tick = 0, _toast_until = 0;
  uint32_t  _last_minute = 0;
  int       _last_ncontacts = -1;   // contacts added/removed by the app (no event for those): redraw the lists
  bool      _wake_pending = false;
  bool      isTypingScreen() const;

  // contact detail + ping
  uint8_t   _detail_pub[32];
  bool      _delete_armed = false;
  uint32_t  _ping_tag = 0;
  unsigned long _ping_sent = 0, _ping_deadline = 0;
  char      _ping_result[96] = "";
  uint8_t   _ping_from[6] = {0};   // who sends the reply its last leg to us (first hop, or the node); [0..5] 0: unknown
  bool      _ping_from_ok = false;
  // a contact's telemetry (REQ_TYPE_GET_TELEMETRY_DATA): people have no status; they answer this if they share it
  uint8_t   _tm_pub[6] = {};
  uint32_t  _tm_tag = 0;
  uint8_t   _tm_state = 0;            // 0 none, 1 waiting, 2 answered, 3 no reply, 4 couldn't send
  unsigned long _tm_sent = 0, _tm_deadline = 0, _tm_rtt = 0;
  int8_t    _tm_snr = 0;
  bool      _tm_has_snr = false;
  uint8_t   _tm_data[184] = {};   // Cayenne LPP (fits a packet payload)
  uint8_t   _tm_len = 0;
  // route editor
  uint8_t   _pe_path[8][4];   // hop hashes (up to 4 bytes each)
  uint8_t   _pe_n = 0, _pe_hsz = 1;
  bool      _pe_trace = false;        // PathEdit builds a trace route (Settings) instead of a contact's route
  bool      _trace_back = true;       // the trace comes back the same way (a b c b a), else finishes at the last hop
  uint32_t  _trace_tag = 0;
  unsigned long _trace_sent = 0, _trace_deadline = 0;
  char      _trace_result[120] = "";
  // MQTT feed (host): how far our latest ping / trace got, from observers' copies (_obs_tag 0: none pending)
  uint32_t  _obs_tag = 0;
  bool      _obs_ping = false, _obs_failed = false;   // ping (else built trace); no reply came
  uint8_t   _obs_reached = 0xFF, _obs_flags = 0, _obs_hlen = 0, _obs_hashes[64];   // 0xFF: no copy seen
  void obsStart(uint32_t tag, bool ping) { _obs_tag = tag; _obs_ping = ping; _obs_failed = false; _obs_reached = 0xFF; }
  int  obsSuffix(char* buf, size_t n) const;   // " · MQTT: reached A > B (2 of 4 hops)" or ""
  void obsRefresh();                           // pending / no-reply text with the suffix
  // channels
  char      _new_ch_name[32] = "";
  int       _info_chan = -1;
  bool      _leave_armed = false;
  // add contact
  char      _new_ct_name[32] = "";
  uint8_t   _new_ct_key[32];
  bool      _new_ct_has_key = false;   // pasted: the name is all that's left to ask

  // remote admin (repeaters / room servers)
  uint8_t   _admin_pub[32];           // full key of the node we're logged in to (this session)
  bool      _admin_ok = false;
  char      _admin_pw[24] = "";
  SydScreen _after_login = SydScreen::Status;
  bool      _login_pending = false;
  unsigned long _login_deadline = 0;
  char      _login_msg[48] = "";
  uint8_t   _status[64];
  uint8_t   _status_len = 0;
  bool      _status_pending = false;
  unsigned long _status_deadline = 0, _status_at = 0;
  char*     _console = nullptr;        // heap, SYD_CONSOLE_LEN
  bool      _cli_pending = false;
  unsigned long _cli_deadline = 0;
  bool      isAdminFor(const uint8_t* pub) const { return _admin_ok && memcmp(_admin_pub, pub, 6) == 0; }
  bool      _after_login_advert = false;   // Advert pressed before logging in: send it once logged in
  // repeater neighbours
  SydFei*   _fei = nullptr;          // heap, SYD_FEI_SLOTS, on the first measurement
  SydNeighbor _nb[SYD_MAX_NEIGHBORS];
  uint8_t   _nb_n = 0;
  uint16_t  _nb_total = 0;
  uint8_t   _nb_pub[6] = {};
  bool      _nb_pending = false;
  uint32_t  _nb_tag = 0;
  unsigned long _nb_deadline = 0, _nb_at = 0;
  bool      _nbk_pending = false;   // full key of one neighbour (Add)
  bool      _nbk_route = false;
  bool      _nbk_naming = false;   // ContactName screen is naming a neighbour
  char      _nbk_name[32] = "";
  uint8_t   _nbk_pub[6] = {};
  uint32_t  _nbk_tag = 0;
  unsigned long _nbk_deadline = 0;
  bool routeViaRepeater(const uint8_t* pub_key);
  void      consoleAppend(const char* prefix, const char* text);
  // saved admin passwords (flash, /meshsyd_pw), one per node
  struct SavedPw { uint8_t pub[6]; char pw[24]; };
#ifdef MESHSYD_HOST
  #define SYD_MAX_PWS 64   // app wide (all nodes share them), $MESHSYD_PW
#else
  #define SYD_MAX_PWS 8
#endif
  SavedPw   _pws[SYD_MAX_PWS];
  // Names heard in adverts (any node, contact or not), newest first: names room post authors and other bare keys.
  // App wide on the host ($MESHSYD_NAMES); /meshsyd_names on a device. Contacts are looked up first.
  struct NameEntry { uint8_t pub[6]; char name[32]; };
#ifdef MESHSYD_HOST
  #define SYD_MAX_NAMES 4096
#else
  #define SYD_MAX_NAMES 192
#endif
  NameEntry* _names = nullptr;   // SYD_MAX_NAMES, allocated by loadNames
  int        _names_n = 0;
  bool       _names_dirty = false;
  uint32_t   _names_save = 0;
  void loadNames();
  void saveNames();
  void nameHeard(const uint8_t* pub, const char* name);
public:
  // A name for a key prefix (at least 4 bytes): a contact's, else one heard in an advert; nullptr if unknown
  const char* nameForKey(const uint8_t* prefix, int len) const;
private:
  // ignored contacts (flash, /meshsyd_ign): their DMs and their-name channel messages aren't shown.
  // The radio still ACKs their DMs, so they don't keep retrying.
  struct Ignored { uint8_t pub[6]; char name[32]; };
  Ignored   _ign[16];
  void      loadIgnored();
  void      saveIgnored();
  bool      ignoredSender(const char* channel_sender) const;
  void      loadPasswords();
  void      savePasswords();
  const char* savedPassword(const uint8_t* pub) const;
  void      rememberPassword(const uint8_t* pub, const char* pw);
public:
  void      forgetPassword();
  bool      hasSavedPassword(const uint8_t* pub) const { return savedPassword(pub) != nullptr; }
private:

  void loadPrefs();
  void coreBegin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs);
  void coreTick(unsigned long now);
  SydRetry _retry[SYD_MAX_RETRY] = {};
  SydMsg*  msgByTag(uint32_t tag);
  bool     retrySend(SydRetry& r);
  void     retryTick(unsigned long now);
public:
  int      retryAttempt(uint32_t tag) const;   // attempt number in progress (1-based), 0 if not retrying
  int      retryTotal(uint32_t tag) const;
private:
  // message LED (red + green only; blue is not used)
  uint8_t   _led_color = 0;          // bit0 red, bit1 green
  uint8_t   _led_steps = 0;          // remaining on/off half-steps
  unsigned long _led_next = 0, _led_remind = 0;
  unsigned long _led_msg = 0;        // when the last new message flashed it (0: since the start)
  bool      _led_quiet = false;      // reminded long enough: no more until a new message
  void ledSet(uint8_t color);
  void ledFlash(uint8_t color, uint8_t count);
  void msgNotify(bool dm);           // a new message: sound, LED flash, then LED reminders
  void msgSpeak(const SydConv& c, const char* sender, const char* text);   // ... and reads it aloud, if set
  void sayMsg(const SydConv& c, const char* sender, const char* text);
  void ledLoop(unsigned long now);
  void loadHistory();
  void saveHistory();
  unsigned long _save_due = 0;
  void historyChanged() { _save_due = millis() + 4000; }
  void savePrefs();
  void applyBrightness();
  void wake();
  void screenOff();        // backlight off + power saving (lower CPU clock, panel sleep where safe)
  void parkScreen();       // screen off: free the whole widget tree (one big free block); wake rebuilds it
  unsigned long screenOffMillis() const;

  // data
  int  findOrAddChannelConv(int chan_idx, const char* name);
  int  newChannelConv(int chan_idx, const char* name);   // a channel just added: a fresh chat
  int  findOrAddContactConv(const ContactInfo& c);
  void refreshChannels();
  void addMsg(int conv, bool out, const char* sender, const char* text, uint32_t ts, uint32_t ack, uint8_t status, bool quiet = false);
  // MQTT feed (host): a channel message another observer heard. Added dimmed (route 3) unless we have it;
  // a later radio copy turns it into a normal message (feedPromote).
public:
#ifdef MESHSYD_DEVTOOLS   // as if a message came, without one (nothing stored)
  void devMsg(bool dm, const char* text) { SydConv c{}; c.is_channel = !dm; strcpy(c.name, dm ? "Alice" : "Public"); msgNotify(dm); msgSpeak(c, dm ? "Alice" : "Bob", text); }
#endif
  // Settings > Radio: edits are staged, then applied together
  struct RadioPreset { const char* name; float freq, bw; uint8_t sf, cr; };
  static const RadioPreset* radioPresets(int* n);
  const NodePrefs* nodePrefs() const { return _node_prefs; }
  float _rf_freq = 0, _rf_bw = 0; uint8_t _rf_sf = 0, _rf_cr = 0; int8_t _rf_tx = 0;
  void radioEditStart();              // staged = the node's current settings
  bool radioChanged() const;
  int  radioPresetMatch() const;      // index of the preset the staged settings match, or -1
  void radioApply();                  // to the node; toast
  void radioStep(int field);          // tap: 0 bandwidth, 1 SF, 2 CR to the next value
  int8_t maxTxPower() const;
  // Settings > Node: identity key
  bool nodeKeyHex(char* out, size_t n);         // the private key (128 hex); false + toast if not allowed
  void nodeKeyImport(const char* hex);           // 128 hex chars (spaces ignored); toast
  int  convMissed(int conv) const;        // messages in it that only the feed brought
  uint16_t _feed_n = 0, _feed_caught = 0; // feed channel messages for our channels since start / our radio had too
  void feedSummary(char* buf, size_t n) const;   // "OKC · connected · radio caught 7 of 9 (78%)" or ""
  int  feedField() const;
  void feedEdit(int field);              // Settings > MQTT feed > a field: its input screen
private:
  void feedChannelMsg(int conv, const char* sender, const char* body, const FeedPkt* pkt);
  void feedOwnSeen(int conv, const char* body, const FeedPkt* pkt);   // an observer heard our message
#ifdef MESHSYD_FEED
  // an observer's report of a message (kind 0) or of a sent DM's ACK (kind 1), for Details (RAM)
  struct FeedSeen { uint32_t key, ms; uint8_t kind, path_len, path[16]; int8_t snr4, rssi; bool sig; char origin[24]; };
  FeedSeen _seen[64] = {}; uint8_t _seen_head = 0;
  struct FeedDmWait { uint32_t ms; uint8_t src; FeedPkt pkt; };   // a feed copy of a DM to us, before the radio's
  FeedDmWait _dm_wait[8] = {}; uint8_t _dm_wait_next = 0;
  void noteSeen(SydMsg& m, const FeedPkt* pkt, uint8_t kind = 0);   // an observer reported this message
  bool feedDmMatch(uint8_t src, const FeedPkt* pkt);   // a received DM it belongs to? noted
  void feedDmFlush(int conv);                               // a DM arrived: feed copies that came first
public:
  int  seenCount(const SydMsg& m, uint8_t kind) const;      // observers (MQTT) that reported it / its ACK
  // Observers (MQTT): who publishes, and what each hears directly (the last hop of what it reports).
  // An observer whose key is a repeater contact's is that repeater.
  void onFeedHeard(const char* origin, const uint8_t* okey, uint8_t path_len, const uint8_t* path,
                   const uint8_t* advert_key, int8_t snr4, int8_t rssi, bool sig) override;
  int  observerCount() const { return (int)_obs.size(); }
  const char* observerName(int i) const { return i >= 0 && i < (int)_obs.size() ? _obs[i].name : ""; }
  int  hearLines(const uint8_t* pub, char (*lines)[96], int max) const;   // contact screen: observers that hear it
private:
  struct ObsSeen { char name[24]; uint8_t key[6]; bool has_key; uint32_t pkts, first_ms, last_ms; };
  std::vector<ObsSeen> _obs;
  struct ObsHear { uint16_t obs; uint8_t hsz, h[3]; uint32_t n, last_ms; int8_t snr4, rssi; bool sig; };
  std::vector<ObsHear> _obs_hear;
  int  obsIndex(const char* name, const uint8_t* key, bool add);
  bool observerIsRelay(int obs, const SydRelays* r, uint8_t* pub6) const;   // a linked repeater: did it relay?
  void relaysLoad();
  void relaysSave() const;
private:
  int  seenLines(const SydMsg* m, char (*lines)[96], uint8_t* kinds, int n, int max) const;
#endif
  bool feedPromote(int conv, const char* sender, const char* body, const mesh::Packet* pkt, uint32_t sent_ts);
  // packet IDs (MeshCore's packet hash, 8 bytes: what observers publish and analyzers list), for Details (RAM)
  struct MsgId { uint32_t key; uint8_t h[8]; };
  MsgId _ids[48] = {}; uint8_t _ids_head = 0;
  void noteMsgId(const SydMsg& m, const uint8_t* h);
  int  idLines(const SydMsg* m, char (*lines)[96], uint8_t* kinds, int n, int max) const;
#ifdef MESHSYD_HOST
  struct RxId { uint32_t ms, sts; uint8_t type, a, h[8], path_len, path[24]; };   // heard by our radio (before its message, or a repeat)
  RxId _rxid[8] = {}; uint8_t _rxid_next = 0;
  bool rxIdMatch(const RxId& r);
  void rxIdFlush(int conv);
#endif
  int  totalUnread() const;
  void dropMsg(int slot);              // wipe one ring slot (stops its DM retry)
  void makeRoom();                     // ring full: free the oldest slot without emptying a quiet chat
  // archive: messages moved out of the ring, in flash (core/Messages.cpp)
  uint16_t _arch_first[SYD_MAX_CONVS] = {}, _arch_last[SYD_MAX_CONVS] = {};   // chunk numbers per chat
  uint8_t  _arch_any[SYD_MAX_CONVS] = {};
  unsigned long _arch_recycle_ms = 0;
  void archScan();
  void archAppend(const SydMsg& m);
  void archRemoveConv(int conv);
  bool archDropOldest();
  void archDropFirst(int conv);
  bool archRead(int handle, SydMsg& m) const;
  bool archMark(int handle, uint32_t ts);
  void archRecycle();
public:
  int findMsg(int slot, uint32_t ts) const;   // slot of the message seen at 'slot' with 'ts' (makeRoom may move
                                              // a message one slot newer), -1 if gone
  // newest 'max' messages of a chat, oldest first, as msgAt() handles (archived ones >= SYD_MAX_MSGS)
  int convView(int conv, int max, int* out, bool* more) const;
  int  _view_max = 0, _view_conv = -1;        // how many the open chat shows ("Show older" adds more)
private:
  void convRefreshLast(int conv);      // preview line + time from the newest message left

public:
  // deleting history (this device only; nothing is sent)
  const SydMsg* msgAt(int handle) const;   // ring slot, or an archived message (a copy, valid until the next call)
  bool deleteMsg(int slot, uint32_t ts);   // ts guards against the slot having been reused meanwhile
  int  convMsgCount(int conv) const;
  void clearConversation(int conv);
private:

public:
  // MeshCore 1.19: declared in the variant's target.cpp; begin() gets the serial interface and the mesh
  UITask(mesh::MainBoard* board, DisplayDriver* display = nullptr) : AbstractUITask(board) {}
  void begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
             BaseChatMesh* mesh, uint32_t ble_pin, const char* ver, const char* build_date);

  // navigation (public: used by LVGL event callbacks)
  void show(SydScreen s);
  void openConversation(int conv);
  // Read on screen here: unread off, and the other side told (the radio's own UI <-> the MeshSyd app on it), when
  // the chat or its newest message changed since the last time
  void convRead(int conv);
  void onConvRead(uint8_t kind, const uint8_t* id6) override;   // the other side read one
  // The other side sent a text message: in our history too, as ours (kind 0 contact: key prefix, 1 channel: index)
#ifndef MESHSYD_HOST
  uint32_t onAppSend(uint8_t kind, const uint8_t* id, uint32_t ts, uint8_t attempt, const char* text) override;
  void onAppSendResult(uint32_t ui_tag, bool ok, uint32_t expected_ack) override;
#else
  void onDeviceSent(uint8_t kind, const uint8_t* id6, uint32_t ts, const char* text) override;
#endif
  int8_t   _read_told_conv = -1;
  uint32_t _read_told_ts = 0;
  void openContact(int contact_idx);
  void sendCompose(const char* text, uint8_t route = SYD_ROUTE_AUTO);
  // Channel replies: a mention "@[Name] " (the MeshCore apps' convention; the protocol has no reply id).
  void replyTo(int slot);                          // opens Compose with the sender's mention
  bool canReply(int slot) const;                   // a received channel message with a sender
  // A message's identity in RAM tables (packet IDs, observers' reports, relays): ts, chat, direction.
  static uint32_t msgKey(const SydMsg& m) { return (m.ts * 2654435761u) ^ (uint32_t(m.conv) << 1) ^ m.out; }
  // The bubble's status line after the time: how far it got (radio first; MQTT when there is a feed).
  // tone: 0 normal, 1 warning (not heard / not confirmed), 2 failed.
  void msgMeta(const SydMsg& m, char* buf, size_t n, uint8_t& tone) const;
  const SydRelays* relaysOf(const SydMsg& m) const;
  void relayCounts(const SydMsg& m, int& total, int& radio, int& far) const;
  bool canRetry(int slot) const;                   // our own channel message (its packet timestamp is known), no repeat heard yet
  void retryChannel(int slot);                     // sends the identical packet again (same timestamp: who has it drops it)
  bool canResendNew(int slot) const;               // our own channel message
  void resendNew(int slot);                        // its text as a new message (new timestamp: a new packet and entry)
  int  replyPrefix(char* buf, size_t n) const;     // "@[Name] " while replying, else ""
  bool mentionsMe(const char* text) const;         // "@[<our name>]" in it
  // For a recolor label: "@[Name]" -> coloured "@Name" (ours amber), other '#' escaped. False: unchanged.
  bool fmtMentions(const char* in, char* out, size_t n) const;
  void sendAdvert(bool flood = false);   // zero hop (nearby) or flood (whole mesh)
  bool openConvIsDm() const { return _open_conv >= 0 && !_convs[_open_conv].is_channel; }
  void setContactFilter(int f) { _contact_filter = f; show(SydScreen::Contacts); }
  void setContactSearch(const char* q);
  const char* contactSearch() const { return _ct_search; }
  bool contactShown(const ContactInfo& ci) const;   // type filter + search
  // Contact slots, favourites first, then the last heard. hops: repeaters for the route editor, else as contactShown()
  std::vector<uint16_t> contactOrder(bool hops) const;
  bool isIgnored(const uint8_t* pub) const;
  // Notes on a contact: free text, app-wide on host ($MESHSYD_NOTES), /meshsyd_notes on a device. Not kept in RAM.
  bool contactNote(const uint8_t* pub, char* out, size_t n) const;   // false: none
  bool setContactNote(const uint8_t* pub, const char* text);         // empty removes; false: no room
  void toggleIgnore();                              // the contact on ContactDetail
  void toggleFavourite();                           // the contact on ContactDetail (flags bit 0, shared with the app)
  static bool channelIsPublic(const ChannelDetails& cd);   // Public or a #hashtag channel: nothing to share
  void toast(const char* text);
#ifdef MESHSYD_DEEP_SLEEP
  void sleepNow();   // deep sleep until BOOT (e-paper board)
#endif
  // A toast shown at once, before something that blocks the loop (repeater mode: a console change waits up to
  // seconds for the node to save it). Host only; elsewhere a plain toast.
  void busy(const char* text);
  bool stillWaiting(bool pending, const char* what);   // pending: toast "Still waiting for <what>…", true
  // Stop waiting for a reply (the request is out already: a late reply is then ignored)
  enum class Wait : uint8_t { Login, Status, Neighbors, NeighborKey, Cli, Telemetry, Ping, Trace, Sensor };
  void cancelWait(Wait w);
  bool cancelScreenWait();   // the wait the current screen shows, if any (pocket: back cancels it); true if one
  void onTouchActivity();
  bool consumeWakeTouch();
  void endWakeTouch();

  SydPrefs& prefs() { return _prefs; }
  void prefsChanged() {
    savePrefs(); applyBrightness();
    _led_quiet = false;   // the time to stop may have changed: ledLoop() looks again
    if (!_prefs.msg_led) { _led_steps = 0; ledSet(0); }
  }
  void setNodeName(const char* name);
  void toggleBluetooth();
  int  openConvIdx() const { return _open_conv; }
  SydScreen screen() const { return _screen; }
  const uint8_t* detailKey() const { return _detail_pub; }   // the open contact's key
  void goBack();            // pocket view: encoder long-press
  bool canGoBack() const;   // goBack() would do something (a dialog, a screen to go back to, not Home)
  void makeFonts();
  void resize(int w, int h, bool force = false); // touch view on desktop/Android: window resized, device rotated;
                                                  // force: rebuild anyway (new density / fonts)

  // Device keyboard (desktop/Android). The host feeds typed text and editing keys while a text field is
  // open, and shows/hides the system keyboard (IME) as textInputActive() / deviceKeyboard() say.
  enum TextKey { TK_BACKSPACE = 1, TK_ENTER, TK_LEFT, TK_RIGHT, TK_DELETE, TK_HOME, TK_END };
  bool textInputActive() const;            // a text field is open
  int textInputKind() const;               // 1 a message or a note (sentence capitals, suggestions), 0 another field (passwords, commands...)
  const void* textInputField() const;      // the open field (identity: a new one is a new field)
  void textInputBefore(char* buf, size_t n) const;   // its text up to the cursor (the system keyboard's view)
  bool deviceKeyboard() const;             // typing goes through the device keyboard (no on-screen one)
  void textInput(const char* utf8);
  void textKey(int key);
  const char* textValue() const;          // the open field's text (copy / cut: no selection in LVGL here)
  void textClear();                        // cut
  void setHardwareKeyboard(bool present);  // a physical keyboard exists (desktop) or was just used (Android)
  bool takeKeyboardRequest();              // the text field was tapped: show the system keyboard again
#ifdef MESHSYD_BOARD_INPUT
#ifdef MESHSYD_BOARD_SPEECH
  void micKey(bool down);                  // the microphone key (ui/touch/Dictate.cpp)
  bool micKeyWanted() const;
  void voiceCommand(const char* text);     // "read new", "reply Alice"...
  void readNew();
  void voiceReply(const char* name);
  void voiceView(const char* name);
  bool voiceFind(const char* name, bool chats, int& conv, int& contact) const;
#endif
  bool inputWake();                        // a key / trackball: true if the screen was dark (it only wakes it)
  void scrollBy(int dy);                   // the screen's main list, or the open dialog
  void typeText(const char* t);            // a typed character: into the field, or starts a message in a chat
#endif
  void applyKeyboardMode();                // after prefs().kb_mode changes
  // Host app (Android): Home shows "Disconnect", which calls this after a confirmation.
  void setDisconnectHandler(void (*cb)());
  void rebuildKeepText();

  // MeshEventListener
  void onMessageRecv(mesh::Packet *pkt, const ContactInfo &from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) override;
  void onRoomPost(mesh::Packet* pkt, const ContactInfo& room, const uint8_t* author_prefix4, uint32_t sender_timestamp,
                  const char* text) override;
  void dmReceived(mesh::Packet* pkt, const ContactInfo& from, uint32_t sender_timestamp, const char* text, const uint8_t* author);
  void onChannelMessageRecv(mesh::Packet *pkt, ChannelDetails& channel_details, const char* text) override;
  int  channelConv(const ChannelDetails& cd);   // the conversation of a channel message, by the channel's key; -1: not ours
  void onQueueSizeChanged(int msgcount) override { }
  void onDiscoveredContact(ContactInfo &contact, bool is_new, uint8_t path_len, const uint8_t* path) override;
  void onACKRecv(uint32_t ack_crc) override;
  void onEchoHeard(uint32_t ui_tag, uint8_t count) override;
  void onPathUpdated(const ContactInfo& contact) override;
  void onEchoPacket(uint32_t ui_tag, const mesh::Packet* pkt) override;
  void onTraceObserved(uint32_t tag, uint8_t flags, const uint8_t* hashes, uint8_t hashes_len,
                       const int8_t* snrs, uint8_t reached, const char* origin);   // host: MQTT feed
#ifdef MESHSYD_FEED
  void onFeedEcho(uint32_t ui_tag, const FeedPkt* pkt) override;
  void onFeedAck(uint32_t ack_crc, const FeedPkt* pkt) override;
  void onFeedDm(uint8_t src_hash, const FeedPkt* pkt) override;
#ifndef MESHSYD_HOST
  void onFeedChannel(ChannelDetails& cd, const char* text, const FeedPkt* pkt) override;
#endif
#endif
#ifdef MESHSYD_HOST
  void onSentId(uint32_t ui_tag, const uint8_t* hash) override;
  void onRxId(uint8_t type, uint8_t a, uint32_t sts, const uint8_t* hash, uint8_t path_len, const uint8_t* path) override;
#endif
  void onTraceRecv(mesh::Packet *pkt, uint32_t tag, uint32_t auth_code, uint8_t flags,
                   const uint8_t *path_snrs, const uint8_t *path_hashes, uint8_t path_len) override;

  // contact detail actions
  void contactMessage();
  void contactPing();
  void contactResetPath();
  void contactDelete();
  void pathEditOpen();
  void traceOpen();                      // Settings: build a route and trace it out and back
  void traceSend();
  bool traceMode() const { return _pe_trace; }
  // finish: we get it only by hearing the last hop, unless that is the first one (which we hear: it took it from us)
  const char* traceNoReply() const { return _trace_back || _pe_n < 2 || memcmp(_pe_path[_pe_n - 1], _pe_path[0], _pe_hsz) == 0
                                            ? " (a hop didn't answer, or the trace got lost)"
                                            : " (it finishes at the last hop: you get it only if you hear that one)"; }
  void traceToggleBack() { _trace_back = !_trace_back; _trace_result[0] = 0; show(SydScreen::PathEdit); }
  void pathEditAdd(int contact_idx);
  void pathEditRemove(int hop);
  void pathEditSave(bool flood);
  void pathEditTyped(const char* text);
  void channelNameEntered(const char* name);
  void channelKeyEntered(const char* key);
  void addChannel(const uint8_t* secret, bool generated);
  void openChannelInfo();
  void leaveChannel();
  void toggleGps();
  void cyclePathHashSize();   // 1 -> 2 -> 3 bytes per hop in our floods' paths   // host: the node's GPS on/off (nodes that have one)
  void toggleMute(int conv);   // channels (any conversation works)
  void deleteChat(int conv);   // messages + the chat entry (contacts; channels: cleared only)
  int  infoChanConv() { return _info_chan < 0 ? -1 : findOrAddChannelConv(_info_chan, nullptr); }
  bool convMuted(int conv) const { return conv >= 0 && conv < SYD_MAX_CONVS && _convs[conv].muted; }
  void contactNameEntered(const char* name);
  void contactKeyEntered(const char* key);
  void contactNoteEntered(const char* text);
  void buildContactNote();
  void contactTypeChosen(uint8_t type);
  void shareMe(bool flood);
  void shareChannelTo(int contact_idx);
  void joinChannelFromText(const char* text);
  void openLink(const char* url);   // meshcore://contact/add?... or channel/add?... (asks first)
  void addContactFromLink(const char* name, const char* hex_key, uint8_t type);
  void addContactFromText(const char* text);   // the clipboard: a meshcore:// link, or a 64-hex public key
  void messageContact(int contact_idx);   // straight to the chat (pocket: hold a contact)
  const char* nodeName() const { return _node_prefs ? _node_prefs->node_name : ""; }
  void adminOpen(SydScreen target);
  void submitLogin(const char* password);
  void requestStatus();
  void telemetryOpen();                    // the contact detail's Telemetry button
  void requestTelemetry();
  int  contactPermsIdx() const;                    // the detail contact's telemetry permissions: 0 nothing, 1 battery, 2 + location; -1 everyone (another app)
  const char* contactPermsText(char* buf, size_t n) const;
  void setContactPerms(int idx);
  void telemetryModeCheck();                       // deny -> contact flags (battery, location): per-contact permissions apply
  uint8_t   _tm_mode_node[6] = {};      // the node telemetryModeCheck() last ran for (once per node connected)
  void sendCli(const char* cmd);
  // a sensor's Sensor screen (a sensor contact after login, or the sensor on USB): settings and readings
  SydSensor _sen = {};
  uint8_t   _sen_pending = 0;           // CLI reply awaited: 1 settings list, 3 telemetry (USB)
  bool      _sen_tried = false;         // USB: the Sensor tab asked once already
  bool      _sen_fresh = false;         // the next "sensor list" page is the first: it replaces the list
  unsigned long _sen_deadline = 0;
  void sensorOpen();
  void sensorRefresh();                 // settings and readings
  void sensorRead();                    // readings only (telemetry)
  void sensorSend(uint8_t kind, const char* cmd);
  void sensorReply(const char* text);   // nullptr: no answer
  const SydSensor& sensorState() const { return _sen; }
  bool sensorTelemFor(const uint8_t* pub) const { return _tm_state == 2 && memcmp(_tm_pub, pub, 6) == 0; }
  bool rptSensor() const;               // repeater mode, and the node is a sensor
  bool rptMode() const;            // host: a repeater's USB console is the link (Home / Repeater / Settings)
  void rptRefresh();                 // its stats now (blocking, a few hundred ms)
  void rptAskReboot();
  const char* nodeError(const char* dflt) const;   // a failed change: the node's words, else dflt
  // its name and passwords (console: set name / password / set guest.password); guest: "" = none
  bool rptSetName(const char* name);
  void rptSetPassword(const char* pw);   // the one in _rpt_pw_kind (1 admin, 2 guest)
  uint8_t _rpt_pw_kind = 0;
  void buildRptPassword();               // its radio settings changed: they apply after a reboot
  void rptAction(int a);             // 0 advert (flood), 1 advert to neighbors, 2 set its clock, 3 reboot
  const SydRpt& rpt() const { return _rpt; }
  // A room server contact (companion): Message logs in (saved password, else the Join screen; empty = an open room;
  // the posts we missed come then) and opens its chat, each post with its author.
  void roomOpen();                   // the room in _detail_pub
  bool rptRoom() const;              // ... and it's a room server: its posts are a chat (room/ firmware: "posts")
  void rptPollPosts();               // new posts into the room's chat
  int  roomConv() const { return _room_conv; }
  int  _room_conv = -1;              // the room's chat (a channel-like conversation, chan_idx 0xFE)
  uint32_t _room_since = 0;          // its newest post we have (the room's clock)
  unsigned long _room_next = 0;
  void buildRptHome();
  void buildRepeater();
  void buildRptStatus();
  SydRpt _rpt;
  unsigned long _rpt_next = 0;
  void requestNeighbors();
  void repeaterAdvert();                 // the repeater's own advert (its CLI "advert"; logs in first)
  bool onUnhandledResponse(const ContactInfo& from, uint32_t tag, const uint8_t* data, uint8_t len) override;
  int  neighborCount() const { return _nb_n; }
  const SydNeighbor& neighborAt(int i) const { return _nb[i]; }
  uint16_t neighborsTotal() const { return _nb_total; }
  bool neighborsPending() const { return _nb_pending; }
  // A neighbour of the repeater in _detail_pub (tap one in the list):
  int  neighborContactIdx(int i) const;  // its contact index, or -1 if not in contacts
  bool neighborRouteOk() const;          // we know a route to the repeater (so "via it" can be built)
  void neighborAdd(int i, bool route);   // asks the repeater for its full key, then adds it (route: via the repeater)
  void neighborRoute(int i);             // a known contact: route = our route to the repeater + the repeater
  bool neighborKeyPending() const { return _nbk_pending; }
  void neighborName(int i, bool route);  // Add: type its name first (prefilled with the key prefix), then fetch + add
  bool namingNeighbor() const { return _nbk_naming; }
  const char* neighborNameDraft() const { return _nbk_name; }
  const uint8_t* detailPub() const { return _detail_pub; }
  // client repeat: forward other nodes' packets (Settings; Home shows it)
  bool repeatOn() const;
  uint32_t repeatCount() const;          // forwarded since boot (firmware only; 0 on the host)
  void toggleRepeat();
  const char* regionName() const;        // default flood scope, "" = none
  void setRegion(const char* name);
  void onRxPacket(const mesh::Packet* pkt) override;
  // An advert or a trace the radio heard (not ours): Activity. path_len as in the packet header (trace: SNR count).
  void onOverheard(uint8_t type, uint8_t path_len, const uint8_t* path, const uint8_t* pl, size_t n, int8_t snr4)
#ifdef MESHSYD_HOST
    override
#endif
    ;
  void feiAdd(const uint8_t who[6], float hz);   // per-node frequency error stats
  bool offline() const;   // host: browsing a node's saved data without a link (read-only)
  bool noLink();          // offline: toast and true (callers return)
  bool freqError(const uint8_t* pub, char* buf, size_t n, bool compact) const;   // false: nothing measured
  void onLoginResult(const ContactInfo &contact, bool ok, uint8_t permissions) override;
  void onStatusResult(const ContactInfo &contact, const uint8_t *data, uint8_t len) override;

  // AbstractUITask
  void notify(UIEventType t = UIEventType::none) override { _dirty = true; }
  void loop() override;

  // screen builders (internal, public for callbacks' convenience)
  void buildHome();
  void buildChats();
  void buildConversation();
  void chatList(struct _lv_obj_t* parent);   // title + list of chats (Chats screen, or the split view's left pane)
  void conversationPane(struct _lv_obj_t* parent, bool back);
  void buildCompose();
  void buildContacts();
  void buildSettings();
  void buildEditName();
  void buildContactDetail();
  void buildLogin();
  void buildStatus();
  void buildTelemetry();
  void buildSensor();
#ifdef MESHSYD_OFFLINE_MAP
  void buildOfflineMap();
  void drawingNow() { if (_screen_on) _last_touch = millis(); }   // the screen-off time counts from when it stops
  void buildTerrain();
  void openTerrain(const uint8_t* pub, SydScreen back);   // the ground between us and a contact
  void openContactPage(const uint8_t* pub);
  void mapInput(int dx, int dy, int zoom);   // trackball / keys on the offline map
#endif
#ifdef MESHSYD_HOST
  void buildMapSettings();
  void buildMapUrl();
  void openMap(const uint8_t* contact_pub);      // the community map, centered on a contact (or our node)
  bool openContactLink(const char* url);         // meshsyd://contact/<key hex>: a map page's node
#endif
#ifdef MESHSYD_WIFI
  void buildWifiSettings();
  void buildWifiInput();
#endif
  void buildConsole();
  void buildCliInput();
  void buildPathEdit();
  void buildPathInput();
  void buildChannelName();
  void buildChannelKey();
  void buildChannelInfo();
  void buildContactType();
  void buildSharePick();
  void buildActivity();
  void buildMsgInfo();
  void buildNeighbors();
  void buildRegionName();
  void buildFeedInput();
  void buildFeedSettings();
  void buildRadioSettings();
  void buildNodeInfo();
  void buildContactSearch();
  void buildAbout();
  int  aboutRows(const char** keys, char (*vals)[48], int max) const;
  const SydConv& conv(int i) const { return _convs[i]; }
  int eventCount() const { return _ev_count; }
  const SydEvent& eventAt(int i) const { return _events[(_ev_head + SYD_MAX_EVENTS - 1 - i) % SYD_MAX_EVENTS]; }   // 0 = newest
  void eventText(const SydEvent& e, char* buf, size_t n) const;   // with the repeats heard, for adverts
  bool advertStatus(char* buf, size_t n) const;                  // "Last advert 19:42 · flood · heard 3 repeats"
  void showActivity();
  void showMsgInfo(int slot);
  // Details of the message in _info_slot as display lines; kinds[i]: 0 summary, 1 sent, 2 repeat heard, 3 ACK.
  // Returns the line count (0: the message is gone).
  int  msgInfo(char (*lines)[96], uint8_t* kinds, int max) const;
};
