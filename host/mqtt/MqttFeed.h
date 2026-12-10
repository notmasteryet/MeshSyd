// MQTT packet feed (host builds): subscribes to a MeshCore observer topic (meshcore/<IATA>/+/packets) on a
// MQTT 3.1.1 broker (plain TCP, TLS, or WebSocket over TLS: wss://) and hands the raw packets to the main loop. The app decodes channel text for
// channels it has and shows messages its radio missed, dimmed (MyMesh::loop -> UITask).
// Nothing from the feed is ever transmitted on the mesh.
//
// LOOPS: with "Act as observer" the app both subscribes and publishes on the same broker, so keep these rules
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

struct FeedConfig {
  bool on = false;
  std::string server;   // host[:port] (1883), mqtts://host[:port] (8883), wss://host[:port][/path] (443, /mqtt)
  std::string user, pass;
  std::string iata = "OKC";
  bool observe = false;
  bool awake = true;      // Android: keep the CPU and Wi-Fi awake while connected with the feed on (main_sdl)   // also publish what our radio hears, as an observer (meshcore/<IATA>/<our key>/packets)
};

// Who we publish as (the connected node): set by MyMesh while connected
struct ObsIdentity {
  std::string id;      // public key, 64 hex digits, upper case
  std::string name, model, fw, radio;   // radio: "910.525,62.5,7,5"
  bool operator==(const ObsIdentity& o) const { return id == o.id && name == o.name && model == o.model && fw == o.fw && radio == o.radio; }
};

struct FeedPacket { std::vector<uint8_t> raw; std::string origin; };

class MqttFeed {
public:
  static MqttFeed& get();
  void load();                        // MESHSYD_HOME/mqtt.conf; starts if on
  FeedConfig config();
  void setConfig(const FeedConfig& c);   // saves; restarts the connection
  std::string status();               // "Off", "Connecting", "OKC · 12 packets", "Error: ..."
  bool take(FeedPacket& p);           // main thread: next packet, if any
  void shutdown();                    // app exit: close cleanly (observer "offline"), waits up to 1.5 s
  void setIdentity(const ObsIdentity& id);   // the node we observe for (empty id: none, e.g. offline)
  // a packet our radio heard (raw as received, SNR x4, RSSI dBm): published if observing
  void observe(const uint8_t* raw, size_t len, int8_t snr4, int8_t rssi);
  ~MqttFeed();

private:
  void save();
  void restart();
  void run(FeedConfig c, uint32_t gen);
  int session(const FeedConfig& c, uint32_t gen);   // 0 failed, 1 was up a while, 2 reconnect now
  void setStatus(const std::string& s, uint32_t gen);   // ignored from a stale (detached) thread

  std::mutex _m;
  FeedConfig _cfg;
  std::string _status = "Off";
  std::deque<FeedPacket> _q;
  std::deque<std::pair<std::string, std::string>> _out;   // observer packets to publish: (node key, JSON)
  ObsIdentity _id;
  std::string _announced;             // status topic we last said "online" on (shutdown says goodbye)
  uint32_t _announced_gen = 0;        //   by which session generation
  bool _closing = false;              // app exit (shutdown): sessions always say goodbye
  std::thread _t;
  std::atomic<uint32_t> _gen{0};      // bumped to stop the running thread
  std::atomic<uint32_t> _count{0};
  std::atomic<uint32_t> _sent{0};
  std::atomic<uint32_t> _ended{0};    // generation whose thread has finished
  std::string liveStatus(const FeedConfig& c, bool read_denied);
};

// JSON helpers (observer packet messages): the string value of "key", or "".
std::string jsonString(const std::string& js, const char* key);

}  // namespace meshsyd
