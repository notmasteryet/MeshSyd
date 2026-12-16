// Android side of the native app: the node link fed by NodeLink.java (USB via UsbLink, Bluetooth via
// BleLink, both speaking the serial '<'/'>' stream framing), or a TCP target picked in the connect
// dialog; stderr → logcat; app storage.
#include <android/log.h>
#include <jni.h>
#include <SDL.h>
#include <condition_variable>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include "Client.h"
#include "TcpSocket.h"

namespace {

class AndroidLinkTransport : public meshsyd::Transport {
public:
  bool write(const uint8_t* d, size_t n) override {
    if (state() != 1 || !_cls) return false;
    JNIEnv* env = (JNIEnv*)SDL_AndroidGetJNIEnv();   // the SDL thread is attached
    jbyteArray a = env->NewByteArray(jsize(n));
    env->SetByteArrayRegion(a, 0, jsize(n), (const jbyte*)d);
    jboolean ok = env->CallStaticBooleanMethod(_cls, _write, a);
    env->DeleteLocalRef(a);
    return ok;
  }
  bool mayBeConsole() override {   // USB yes, Bluetooth no (only USB links install the DTR hook)
    if (!_cls || !_usb) return false;
    JNIEnv* env = (JNIEnv*)SDL_AndroidGetJNIEnv();
    return env->CallStaticBooleanMethod(_cls, _usb);
  }
  bool setDtr(bool on) override {
    if (state() != 1 || !_cls || !_dtr) return false;
    JNIEnv* env = (JNIEnv*)SDL_AndroidGetJNIEnv();
    return env->CallStaticBooleanMethod(_cls, _dtr, jboolean(on));
  }
  int read(uint8_t* buf, size_t cap, int timeout_ms) override {
    std::unique_lock<std::mutex> lk(_m);
    if (_cancelled) return -1;   // the user cancelled this attempt (its link may be a new one already)
    if (_q.empty() && _state == 1 && timeout_ms > 0)
      _cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] { return !_q.empty() || _state != 1; });
    if (_q.empty()) return _state == -1 ? -1 : 0;
    size_t n = 0;
    while (n < cap && !_q.empty()) { buf[n++] = _q.front(); _q.pop_front(); }
    return int(n);
  }
  void push(const uint8_t* d, size_t n) {
    { std::lock_guard<std::mutex> lk(_m); _q.insert(_q.end(), d, d + n); }
    _cv.notify_all();
  }
  void setState(int s) {
    { std::lock_guard<std::mutex> lk(_m); _state = s; }
    _cv.notify_all();
  }
  int state() { std::lock_guard<std::mutex> lk(_m); return _state; }
  // Waits (no timeout: the user may be pairing or picking a node) until the link opens (1), fails
  // (-1), the user quits (-2) or picks a TCP target (2).
  int waitDecision(std::string* tcp) {
    std::unique_lock<std::mutex> lk(_m);
    _cv.wait(lk, [&] { return _state != 0; });
    if ((_state == 2 || _state == 3) && tcp) *tcp = _tcp;
    return _state;
  }
  void setTcp(const std::string& t) {
    { std::lock_guard<std::mutex> lk(_m); _tcp = t; _state = 2; }
    _cv.notify_all();
  }
  void setOffline(const std::string& id) {   // browse a node's saved data, no link
    { std::lock_guard<std::mutex> lk(_m); _tcp = id; _state = 3; }
    _cv.notify_all();
  }
  void init(JNIEnv* env, jclass cls) {
    if (_cls) return;
    _cls = (jclass)env->NewGlobalRef(cls);
    _write = env->GetStaticMethodID(_cls, "write", "([B)Z");
    _dtr = env->GetStaticMethodID(_cls, "setDtr", "(Z)Z");
    _usb = env->GetStaticMethodID(_cls, "isUsb", "()Z");
  }
  // The connection screen's Cancel: the attempt running now (or waiting for its link) must end, and quietly;
  // the next link the user opens is a new attempt's.
  void cancel() {
    { std::lock_guard<std::mutex> lk(_m); _cancelled = true; if (_state == 1 || _state == 0) _state = -1; _q.clear(); }
    _cv.notify_all();
  }
  // The attempt ended: was it cancelled? Then nothing is reported, and a link opened since then is kept.
  bool ackCancel() {
    std::lock_guard<std::mutex> lk(_m);
    if (!_cancelled) return false;
    _cancelled = false;
    if (_state == -1) { _state = 0; _q.clear(); }
    return true;
  }
  // After a failed attempt: forget it (state, queued bytes) and wait for the next choice.
  void reset() {
    std::lock_guard<std::mutex> lk(_m);
    _state = 0; _q.clear(); _tcp.clear();
  }
  // NodeLink.<method>(String) on the Java side (connection screen / restart).
  void callJava(const char* method, const std::string& arg) {
    if (!_cls) return;
    JNIEnv* env = (JNIEnv*)SDL_AndroidGetJNIEnv();
    jmethodID m = env->GetStaticMethodID(_cls, method, "(Ljava/lang/String;)V");
    if (!m) { env->ExceptionClear(); return; }
    jstring s = env->NewStringUTF(arg.c_str());
    env->CallStaticVoidMethod(_cls, m, s);
    env->DeleteLocalRef(s);
  }
  void callJava2(const char* method, const std::string& a, const std::string& b) {
    if (!_cls) return;
    JNIEnv* env = (JNIEnv*)SDL_AndroidGetJNIEnv();
    jmethodID m = env->GetStaticMethodID(_cls, method, "(Ljava/lang/String;Ljava/lang/String;)V");
    if (!m) { env->ExceptionClear(); return; }
    jstring s1 = env->NewStringUTF(a.c_str()), s2 = env->NewStringUTF(b.c_str());
    env->CallStaticVoidMethod(_cls, m, s1, s2);
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(s1); env->DeleteLocalRef(s2);
  }
private:
  std::mutex _m;
  std::condition_variable _cv;
  std::deque<uint8_t> _q;
  bool _cancelled = false;
  int _state = 0;   // 0 waiting, 1 open, -1 failed/unplugged/disconnected, -2 user quit, 2 TCP target given, 3 offline
  std::string _tcp;
  jclass _cls = nullptr;
  jmethodID _write = nullptr, _dtr = nullptr, _usb = nullptr;
};

AndroidLinkTransport g_link;

}  // namespace

extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_NodeLink_nativeInit(JNIEnv* env, jclass cls) { g_link.init(env, cls); }
extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_NodeLink_nativeOnState(JNIEnv*, jclass, jint s) { g_link.setState(s); }
extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_NodeLink_nativeCancel(JNIEnv*, jclass) { g_link.cancel(); }
extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_NodeLink_nativeOnData(JNIEnv* env, jclass, jbyteArray a) {
  jsize n = env->GetArrayLength(a);
  jbyte* p = env->GetByteArrayElements(a, nullptr);
  g_link.push((const uint8_t*)p, size_t(n));
  env->ReleaseByteArrayElements(a, p, JNI_ABORT);
}
// Height (px) of the window hidden by the system keyboard, from the activity's layout listener.
static std::atomic<int> g_ime_inset{0};
int meshsyd_ime_inset() { return g_ime_inset.load(); }
extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_NodeLink_nativeSetImeInset(JNIEnv*, jclass, jint px) { g_ime_inset = px; }
extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_NodeLink_nativeSetTcpTarget(JNIEnv* env, jclass, jstring t) {
  const char* c = env->GetStringUTFChars(t, nullptr);
  g_link.setTcp(c);
  env->ReleaseStringUTFChars(t, c);
}
extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_NodeLink_nativeOpenOffline(JNIEnv* env, jclass, jstring id) {
  const char* c = env->GetStringUTFChars(id, nullptr);
  g_link.setOffline(c);
  env->ReleaseStringUTFChars(id, c);
}

// The connection chosen on the Java side: USB or Bluetooth (this transport), or TCP (opened here).
// Returns null with *err set, or with *err empty if the user quit.
meshsyd::Transport* androidLinkTransport(std::string* err, std::string* label, std::string* offline_id) {
  std::string tcp;
  int st = g_link.waitDecision(&tcp);
  if (st == 3) { if (offline_id) *offline_id = tcp; if (err) err->clear(); return nullptr; }
  if (st == 1) { if (label) *label = "node"; return &g_link; }
  if (st == 2) {
    if (label) *label = tcp;
    return meshsyd::openTransport(tcp, err);
  }
  if (err) *err = st == -2 ? "" : "Could not connect to the node (permission denied, out of range, unplugged, or unsupported adapter).";
  return nullptr;
}

// The connection screen (MeshSydActivity) follows these: an attempt failed (show the screen with why),
// the node answered (hide it, remember the node's name in Recent), or go back to it (restart the app).
void androidConnectFailed(const std::string& why) {
  if (g_link.ackCancel()) return;   // the user cancelled it: they're on the connection screen already
  g_link.reset(); g_link.callJava("onConnectFailed", why);
}
// id: the node's data folder (first 4 key bytes, hex), "!" in front when it's opened offline
void androidConnected(const std::string& node_name, const std::string& id, bool offline) {
  g_link.callJava2("onConnected", node_name, (offline ? "!" : "") + id);
}
void androidRestart(const std::string& why) { g_link.callJava("restart", why); }
void meshsyd_ime_kind(int kind) { g_link.callJava("imeKind", kind ? "1" : "0"); }
void meshsyd_ime_text(const char* before) { g_link.callJava("imeText", before ? before : ""); }
void meshsyd_keep_awake(bool on) { g_link.callJava("keepAwake", on ? "1" : "0"); }
void meshsyd_open_map(const char* maps, const char* contacts) { g_link.callJava2("openMap", maps, contacts); }
void meshsyd_notify(const char* conv, const char* text) {
  fprintf(stderr, "MeshSyd: message in %s\n", conv);
  g_link.callJava2("notifyMessage", conv, text);
}

// Pictures of nodes and the QR scanner (Pictures.java). The picture is written by Java; the UI rebuilds
// its screen when the generation moves (main loop).
std::string meshsyd_picture_path(const uint8_t* key4);   // host/app/Pictures.cpp
void meshsyd_pictures_changed();
bool meshsyd_can_pick_picture() { return true; }
void meshsyd_pick_picture(const uint8_t* key4) { g_link.callJava("pickPicture", meshsyd_picture_path(key4)); }
bool meshsyd_can_scan_qr() { return true; }
bool meshsyd_can_open_map() { return SDL_GetAndroidSDKVersion() >= 21; }   // KitKat's web view shows a blank page
void meshsyd_scan_qr() { g_link.callJava("scanQr", ""); }
extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_NodeLink_nativePicturesChanged(JNIEnv*, jclass) { meshsyd_pictures_changed(); }

// meshcore://... links (a QR code scanned with the camera app opens MeshSyd with one); the UI takes it
// once connected.
static std::mutex g_link_m;
static std::string g_pending_link;
extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_NodeLink_nativeOpenLink(JNIEnv* env, jclass, jstring u) {
  const char* c = env->GetStringUTFChars(u, nullptr);
  { std::lock_guard<std::mutex> lk(g_link_m); g_pending_link = c; }
  env->ReleaseStringUTFChars(u, c);
}
void meshsyd_paste_contact_android() { g_link.callJava("pasteContact", ""); }   // comes back via nativeOpenLink
bool androidTakeLink(std::string* url) {
  std::lock_guard<std::mutex> lk(g_link_m);
  if (g_pending_link.empty()) return false;
  *url = g_pending_link; g_pending_link.clear();
  return true;
}

// Saved state in the app's private storage; stderr (MeshSyd's log) to logcat, tag MeshSyd.
void androidSetup() {
  const char* dir = SDL_AndroidGetInternalStoragePath();
  if (dir) setenv("MESHSYD_HOME", dir, 1);
  static int pfd[2];
  if (pipe(pfd) != 0) return;
  dup2(pfd[1], STDERR_FILENO);
  setvbuf(stderr, nullptr, _IOLBF, 0);
  std::thread([] {
    char line[512]; size_t n = 0; char c;
    while (::read(pfd[0], &c, 1) == 1) {
      if (c == '\n' || n == sizeof(line) - 1) { line[n] = 0; __android_log_write(ANDROID_LOG_INFO, "MeshSyd", line); n = 0; }
      else line[n++] = c;
    }
  }).detach();
}
