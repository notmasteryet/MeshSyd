// Host stand-in for SPIFFS: files live in $MESHSYD_HOME (default ~/.meshsyd).
#pragma once
#include <cstdio>
#include <string>

class File {
public:
  File() = default;
  explicit File(FILE* f) : _f(f) {}
  explicit operator bool() const { return _f != nullptr; }
  size_t read(uint8_t* buf, size_t n) { return _f ? fread(buf, 1, n, _f) : 0; }
  size_t write(const uint8_t* buf, size_t n) { return _f ? fwrite(buf, 1, n, _f) : 0; }
  bool seek(size_t pos) { return _f && fseek(_f, long(pos), SEEK_SET) == 0; }
  size_t size() { if (!_f) return 0; long p = ftell(_f); fseek(_f, 0, SEEK_END); long s = ftell(_f); fseek(_f, p, SEEK_SET); return size_t(s); }
  void close() { if (_f) { fclose(_f); _f = nullptr; } }
private:
  FILE* _f = nullptr;
};

class HostFS {
public:
  bool begin(bool = false) { return true; }
  File open(const char* path, const char* mode);
  bool exists(const char* path);
  bool remove(const char* path);
  std::string full(const char* path);
};
extern HostFS SPIFFS;
