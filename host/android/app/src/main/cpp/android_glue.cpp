// Android side of the native app: USB transport fed by UsbLink.java, stderr → logcat, app storage.
#include <android/log.h>
#include <jni.h>
#include <SDL.h>
#include <condition_variable>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include "Client.h"

namespace {

class AndroidUsbTransport : public meshsyd::Transport {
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
  int read(uint8_t* buf, size_t cap, int timeout_ms) override {
    std::unique_lock<std::mutex> lk(_m);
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
  bool waitOpen(int ms) {
    std::unique_lock<std::mutex> lk(_m);
    _cv.wait_for(lk, std::chrono::milliseconds(ms), [&] { return _state != 0; });
    return _state == 1;
  }
  void init(JNIEnv* env, jclass cls) {
    if (_cls) return;
    _cls = (jclass)env->NewGlobalRef(cls);
    _write = env->GetStaticMethodID(_cls, "write", "([B)Z");
  }
private:
  std::mutex _m;
  std::condition_variable _cv;
  std::deque<uint8_t> _q;
  int _state = 0;   // 0 waiting for permission/open, 1 open, -1 failed or unplugged
  jclass _cls = nullptr;
  jmethodID _write = nullptr;
};

AndroidUsbTransport g_usb;

}  // namespace

extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_UsbLink_nativeInit(JNIEnv* env, jclass cls) { g_usb.init(env, cls); }
extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_UsbLink_nativeOnState(JNIEnv*, jclass, jint s) { g_usb.setState(s); }
extern "C" JNIEXPORT void JNICALL Java_com_meshsyd_app_UsbLink_nativeOnData(JNIEnv* env, jclass, jbyteArray a) {
  jsize n = env->GetArrayLength(a);
  jbyte* p = env->GetByteArrayElements(a, nullptr);
  g_usb.push((const uint8_t*)p, size_t(n));
  env->ReleaseByteArrayElements(a, p, JNI_ABORT);
}

// Waits for the user to grant USB permission (system dialog) and the port to open.
meshsyd::Transport* androidUsbTransport(std::string* err) {
  if (g_usb.waitOpen(120000)) return &g_usb;
  if (err) *err = "No USB connection to the node (permission denied, unplugged, or the adapter isn't supported).";
  return nullptr;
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
