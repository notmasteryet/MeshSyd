// MQTT packet feed (host builds): subscribes to a MeshCore observer topic (meshcore/<IATA>/+/packets) on a
// MQTT 3.1.1 broker (plain TCP, TLS, or WebSocket over TLS: wss://) and hands the raw packets to the main loop. The app decodes channel text for
// channels it has and shows messages its radio missed, dimmed (MyMesh::loop -> UITask).
// Nothing from the feed is ever transmitted on the mesh.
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
  ~MqttFeed();

private:
  void save();
  void restart();
  void run(FeedConfig c, uint32_t gen);
  bool session(const FeedConfig& c, uint32_t gen);
  void setStatus(const std::string& s, uint32_t gen);   // ignored from a stale (detached) thread

  std::mutex _m;
  FeedConfig _cfg;
  std::string _status = "Off";
  std::deque<FeedPacket> _q;
  std::thread _t;
  std::atomic<uint32_t> _gen{0};      // bumped to stop the running thread
  std::atomic<uint32_t> _count{0};
};

// JSON helpers (observer packet messages): the string value of "key", or "".
std::string jsonString(const std::string& js, const char* key);

}  // namespace meshsyd
