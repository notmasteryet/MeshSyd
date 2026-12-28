// MQTT packet feed (host builds): subscribes to a MeshCore observer topic (meshcore/<IATA>/+/packets) on a
// MQTT 3.1.1 broker (plain TCP, TLS, or WebSocket over TLS: wss://) and hands the raw packets to the main loop. The app decodes channel text for
// channels it has and shows messages its radio missed, dimmed (MyMesh::loop -> UITask).
// Nothing from the feed is ever transmitted on the mesh.
//
// LOOPS: with "Act as observer" the app may both subscribe and publish on the same broker, so keep these rules
// (each one alone breaks any loop; together they keep both the mesh and the broker safe):
//  1. Feed -> mesh: never. Packets taken from the feed are only decoded and shown (MyMesh::onFeedPacket). They
//     must never be transmitted, re-flooded, ACKed, answered, or used to send anything on the radio.
//  2. Feed -> broker: never. observe() is fed only by packets our node reports hearing on the air
//     (MyMesh::onRawRx, PUSH_CODE_LOG_RX_DATA), never by onFeedPacket or anything derived from it.
//  3. Our own publications come back through the subscription (meshcore/<IATA>/+/packets matches our topic):
//     session() drops messages on topics with our key, so they don't show as "heard by an observer".
// If you add a feature that reacts to feed packets (auto-reply, path learning, re-publishing to another
// broker, ...), check it against 1 and 2 first. A loop here would flood the mesh or the broker.
#pragma once
#include <stdint.h>
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace meshsyd {

// Two independent connections, each with its own broker: the feed (reads what other observers heard) and the
// observer (publishes what our radio hears). Either can be on alone.
struct FeedConfig {
  bool on = false;      // read the feed: subscribe to meshcore/<iata>/+/packets
  std::string server;   // host[:port] (1883), mqtts://host[:port] (8883), wss://host[:port][/path] (443, /mqtt)
  std::string user, pass;
  std::string iata = "OKC";
  bool observe = false;   // act as observer: publish what our radio hears (meshcore/<obs_iata>/<our key>/packets)
  std::string obs_server, obs_user, obs_pass, obs_iata = "OKC";
  // observer login: true = the node's key (v1_<KEY> + a JWT the node signs, like MeshCore observers; public
  // brokers want this); false = obs_user / obs_pass
  bool obs_node_key = true;
  bool awake = true;      // Android: keep the CPU and Wi-Fi awake while connected with the feed on (main_sdl)
};

// Who we publish as (the connected node): set by MyMesh while connected
struct ObsIdentity {
  std::string id;      // public key, 64 hex digits, upper case
  std::string name, model, fw, radio;   // radio: "910.525,62.5,7,5"
  bool operator==(const ObsIdentity& o) const { return id == o.id && name == o.name && model == o.model && fw == o.fw && radio == o.radio; }
};

struct FeedPacket { std::vector<uint8_t> raw; std::string origin, origin_id; float snr = 0; int rssi = 0; bool has_sig = false; };   // origin_id: the observer's key (hex)   // SNR/RSSI: as the observer heard it

class MqttFeed {
public:
  static MqttFeed& get();
  void load();                        // MESHSYD_HOME/mqtt.conf; starts if on
  FeedConfig config();
  void setConfig(const FeedConfig& c);   // saves; restarts the connection
  std::string status(bool obs = false);   // the feed's / observer's: "Off", "Connecting", "OKC · 12 packets", "12 sent", "Error: ..."
  bool take(FeedPacket& p);           // main thread: next packet, if any
  void shutdown();                    // app exit: close cleanly (observer "offline"), waits up to 1.5 s
  void setIdentity(const ObsIdentity& id);   // the node we observe for (empty id: none, e.g. offline)
  // a packet our radio heard (raw as received, SNR x4, RSSI dBm): published if observing
  void observe(const uint8_t* raw, size_t len, int8_t snr4, int8_t rssi);
  // Node-key login (main thread): the observer connection asks for a token for 'key' and audience 'aud'
  // (the broker's host); MyMesh has the node sign it and hands it back (exp: Unix time).
  bool tokenWanted(std::string* key, std::string* aud);
  void setToken(const std::string& key, const std::string& token, uint32_t exp);
  void tokenFailed(const std::string& why);
  ~MqttFeed();

private:
  void save();
  void restart();
  // obs: the observer's connection (publishes only); else the feed's (subscribes only)
  void run(FeedConfig c, uint32_t gen, bool obs);
  // 0 failed, 1 was up a while, 2 reconnect now, 3 refused (login / read access): no retry until settings change
  int session(const FeedConfig& c, uint32_t gen, bool obs);
  void setStatus(const std::string& s, uint32_t gen, bool obs = false);   // ignored from a stale (detached) thread
  bool nodeToken(const std::string& key, std::string* token);   // a valid token for 'key' (or asks for one)

  std::mutex _m;
  FeedConfig _cfg;
  std::string _status = "Off";
  std::string _obs_status = "Off";    // the observer connection's
  std::string _tok, _tok_key, _tok_aud, _tok_err;   // node-key login token (JWT) and for whom / what
  uint32_t _tok_exp = 0;
  bool _tok_want = false;
  std::deque<FeedPacket> _q;
  std::deque<std::pair<std::string, std::string>> _out;   // observer packets to publish: (node key, JSON)
  ObsIdentity _id;
  std::string _announced;             // status topic we last said "online" on (shutdown says goodbye)
  uint32_t _announced_gen = 0;        //   by which session generation
  bool _closing = false;              // app exit (shutdown): sessions always say goodbye
#ifdef ESP_PLATFORM
  bool _pending = false;              // settings changed: start() once the old threads are gone
  void start();
#endif
  std::thread _t, _t2;                // feed connection, observer connection
  std::atomic<uint32_t> _gen{0};      // bumped to stop the running thread
  std::atomic<uint32_t> _count{0};
  std::atomic<uint32_t> _sent{0};
  std::atomic<int> _running{0};       // connection threads still running (shutdown waits for their goodbye)
  std::string liveStatus(const FeedConfig& c, bool obs);   // "OKC · 12 packets" / "12 sent"
};

bool shared(const FeedConfig& c);   // feed and observer on one connection (same broker and user / password login)

// JSON helpers (observer packet messages): the string value of "key", or "".
std::string jsonString(const std::string& js, const char* key);

}  // namespace meshsyd
