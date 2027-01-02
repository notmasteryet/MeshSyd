// MeshSyd core: conversations and messages — history in RAM and flash, the archive, deleting, channel replies and mentions.
#include "meshsyd_ui.h"
#include <SPIFFS.h>
#ifdef MESHSYD_HOST
#include <dirent.h>
#endif
#include "core.h"

// =====================================================================
// data
// =====================================================================
int UITask::findOrAddChannelConv(int chan_idx, const char* name) {
  int free_i = -1;
  for (int i = 0; i < SYD_MAX_CONVS; i++) {
    if (_convs[i].used && _convs[i].is_channel && _convs[i].chan_idx == chan_idx) {
      if (name && name[0]) strncpy(_convs[i].name, name, sizeof(_convs[i].name) - 1);
      return i;
    }
    if (!_convs[i].used && free_i < 0) free_i = i;
  }
  if (free_i < 0) return -1;
  SydConv& c = _convs[free_i];
  archRemoveConv(free_i);   // a slot reused: not the old chat's archive
  memset(&c, 0, sizeof(c));
  c.used = 1; c.is_channel = 1; c.chan_idx = chan_idx;
  strncpy(c.name, (name && name[0]) ? name : "Channel", sizeof(c.name) - 1);
  return free_i;
}

// A channel just added in slot chan_idx: its own empty chat. A chat still filed under that slot (a channel
// removed from another app or device, while this one wasn't looking) belongs to the old channel, not this one.
int UITask::newChannelConv(int chan_idx, const char* name) {
  for (int i = 0; i < SYD_MAX_CONVS; i++)
    if (_convs[i].used && _convs[i].is_channel && _convs[i].chan_idx == chan_idx) {
      clearConversation(i);
      _convs[i].used = 0;
      if (_open_conv == i) _open_conv = -1;
    }
  return findOrAddChannelConv(chan_idx, name);
}

int UITask::findOrAddContactConv(const ContactInfo& ci) {
  int free_i = -1, oldest = -1;
  for (int i = 0; i < SYD_MAX_CONVS; i++) {
    if (_convs[i].used && !_convs[i].is_channel && memcmp(_convs[i].pub_prefix, ci.id.pub_key, 6) == 0) {
      strncpy(_convs[i].name, ci.name, sizeof(_convs[i].name) - 1);
      return i;
    }
    if (!_convs[i].used && free_i < 0) free_i = i;
    if (_convs[i].used && !_convs[i].is_channel && (oldest < 0 || _convs[i].last_ts < _convs[oldest].last_ts)) oldest = i;
  }
  int k = free_i >= 0 ? free_i : oldest;
  if (k < 0) return -1;
  SydConv& c = _convs[k];
  archRemoveConv(k);   // a slot reused: not the old chat's archive
  memset(&c, 0, sizeof(c));
  c.used = 1; c.is_channel = 0; c.type = ci.type;
  memcpy(c.pub_prefix, ci.id.pub_key, 6);
  strncpy(c.name, ci.name, sizeof(c.name) - 1);
  return k;
}

void UITask::refreshChannels() {
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails cd;
    if (the_mesh.getChannel(i, cd) && cd.name[0]) findOrAddChannelConv(i, cd.name);
  }
}

// Conversation preview line ("You: ...", "Sender: ...") and time from one message.
static void conv_set_last(SydConv& c, const SydMsg& m) {
  c.last_ts = m.ts;
  if (m.out) snprintf(c.last, sizeof(c.last), "You: %s", m.text);
  else if (c.is_channel && m.sender[0]) snprintf(c.last, sizeof(c.last), "%s: %s", m.sender, m.text);
  else snprintf(c.last, sizeof(c.last), "%s", m.text);
}

static bool conv_id(const SydConv& c, uint8_t& kind, uint8_t id[6]);   // (below: read on both sides)

// ---- packet IDs: MeshCore's packet hash (SHA-256 of type + payload, 8 bytes), one per packet: a DM sent
// twice has two. Kept in RAM for Details; the same ID an observer publishes and an analyzer lists.
static uint32_t id_key(const SydMsg& m) { return UITask::msgKey(m); }

void UITask::noteMsgId(const SydMsg& m, const uint8_t* h) {
  uint32_t k = id_key(m);
  for (const MsgId& x : _ids) if (x.key == k && memcmp(x.h, h, 8) == 0) return;   // (copies, repeats)
  MsgId& x = _ids[_ids_head];
  _ids_head = uint8_t((_ids_head + 1) % 48);
  x.key = k; memcpy(x.h, h, 8);
  if (_screen == SydScreen::MsgInfo) _dirty = true;
}

int UITask::idLines(const SydMsg* m, char (*lines)[96], uint8_t* kinds, int n, int max) const {
  uint32_t k = id_key(*m);
  int c = 0;
  for (const MsgId& x : _ids) if (x.key == k) c++;
  if (!c || n >= max) return n;
  char ids[96] = ""; size_t l = 0;
  for (int i = 0; i < 48; i++) {   // oldest first (DM attempts in order)
    const MsgId& x = _ids[(_ids_head + i) % 48];
    if (x.key != k || l + 20 > sizeof(ids)) continue;
    l += snprintf(ids + l, sizeof(ids) - l, "%s%02X%02X%02X%02X%02X%02X%02X%02X", l ? ", " : "",
                  x.h[0], x.h[1], x.h[2], x.h[3], x.h[4], x.h[5], x.h[6], x.h[7]);
  }
  kinds[n] = 0;
  snprintf(lines[n++], 96, "%s %s", c > 1 ? "Packet IDs" : "Packet ID", ids);
  return n;
}

void UITask::addMsg(int conv, bool out, const char* sender, const char* text, uint32_t ts, uint32_t ack, uint8_t status, bool quiet) {
  if (conv < 0) return;
  if (_msg_count == SYD_MAX_MSGS) {
    makeRoom();
    if (_msgs[_msg_head].conv < SYD_MAX_CONVS) archAppend(_msgs[_msg_head]);   // to flash, not lost
  }
  SydMsg& m = _msgs[_msg_head];
  _msg_head = (_msg_head + 1) % SYD_MAX_MSGS;
  if (_msg_count < SYD_MAX_MSGS) _msg_count++;
  memset(&m, 0, sizeof(m));
  m.ts = ts; m.ack = ack; m.conv = conv; m.out = out; m.status = status;
  strncpy(m.sender, sender ? sender : "", sizeof(m.sender) - 1);
  strncpy(m.text, text, sizeof(m.text) - 1);

  SydConv& c = _convs[conv];
  conv_set_last(c, m);
  bool viewing = _screen_on && (_screen == SydScreen::Conversation || _screen == SydScreen::Compose) && _open_conv == conv;
  if (!out && !viewing && !quiet && !c.muted) {
    c.unread++;
#ifndef MESHSYD_HOST
    uint8_t kind, id[6];   // unread here again: a read the app hasn't been told yet no longer holds
    if (conv_id(c, kind, id)) the_mesh.uiUnread(kind, id);
#endif
    msgNotify(!c.is_channel);
    msgSpeak(c, sender, text);
  }
  _dirty = true;
  historyChanged();
}

// ---- read on both sides: the radio's UI and the MeshSyd app connected to it ----
// kind 0 contact (id: key prefix), 1 channel (id[0]: the node's channel index); false: neither (room/feed tabs)
static bool conv_id(const SydConv& c, uint8_t& kind, uint8_t id[6]) {
  memset(id, 0, 6);
  if (!c.used) return false;
  if (c.is_channel) { if (c.chan_idx >= MAX_GROUP_CHANNELS) return false; kind = 1; id[0] = c.chan_idx; }
  else { kind = 0; memcpy(id, c.pub_prefix, 6); }
  return true;
}

void UITask::convRead(int k) {
  if (k < 0 || k >= SYD_MAX_CONVS || !_convs[k].used) return;
  SydConv& c = _convs[k];
  if (c.unread) { c.unread = 0; historyChanged(); }
  if (!_screen_on) return;   // (a rebuild with the screen off: nobody read it)
  if (k == _read_told_conv && c.last_ts == _read_told_ts) return;
  _read_told_conv = int8_t(k); _read_told_ts = c.last_ts;
  uint8_t kind, id[6];
  if (conv_id(c, kind, id)) the_mesh.uiMarkRead(kind, id);
}

// ---- messages the other side sent (app <-> device UI) ----
#ifndef MESHSYD_HOST
// The app sends through us: show it here as ours, and track it like our own (repeats heard, a DM's ACK). The app
// does its own DM retries (attempt > 0: the same message, a new expected ACK).
uint32_t UITask::onAppSend(uint8_t kind, const uint8_t* id, uint32_t ts, uint8_t attempt, const char* text) {
  if (!_msgs || !text || !text[0]) return 0;
  int k = -1;
  uint8_t path = OUT_PATH_UNKNOWN;
  if (kind == 1) {
    ChannelDetails cd;
    if (the_mesh.getChannel(id[0], cd) && cd.name[0]) k = findOrAddChannelConv(id[0], cd.name);
  } else {
    ContactInfo* ci = the_mesh.lookupContactByPubKey(id, 6);
    if (ci) { k = findOrAddContactConv(*ci); path = ci->out_path_len; }
  }
  if (k < 0) return 0;
  if (kind == 0 && attempt > 0)   // the app's retry: the entry it made at the first attempt
    for (int j = 0; j < _msg_count; j++) {
      SydMsg& m = _msgs[(_msg_head + SYD_MAX_MSGS - 1 - j) % SYD_MAX_MSGS];
      if (m.conv == k && m.out && m.tag && strncmp(m.text, text, sizeof(m.text) - 1) == 0) return m.tag;
    }
  uint32_t tag = ++_tag_ctr;
  // channel: ack = the packet's timestamp (Retry); a DM: not confirmed until its ACK comes (onACKRecv)
  addMsg(k, true, nullptr, text, now_epoch(), kind == 1 ? ts : 0, kind == 1 ? 2 : 4);
  _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].tag = tag;
#ifdef MESHSYD_FEED
  if (kind == 1) _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].sts = ts;   // MQTT copies match it
#endif
  heardAdd(tag, HE_SENT, kind == 1 ? OUT_PATH_UNKNOWN : path);
  if (kind == 1) _meta_due = millis() + 31000;
  _dirty = true;
  return tag;
}

void UITask::onAppSendResult(uint32_t ui_tag, bool ok, uint32_t expected_ack) {
  SydMsg* m = msgByTag(ui_tag);
  if (!m) return;
  if (!ok) m->status = 3;
  else if (!_convs[m->conv].is_channel && m->status != 2) { m->ack = expected_ack; m->status = 4; }
  _dirty = true; historyChanged();
}
#else
// The device's own screen sent it (MeshSyd firmware, PUSH_MESHSYD_SENT): ours here too
void UITask::onDeviceSent(uint8_t kind, const uint8_t* id6, uint32_t ts, const char* text) {
  if (!_msgs || !text || !text[0]) return;
  int k = -1;
  if (kind == 1) {
    ChannelDetails cd;
    if (the_mesh.getChannel(id6[0], cd) && cd.name[0]) k = findOrAddChannelConv(id6[0], cd.name);
  } else {
    ContactInfo* ci = the_mesh.lookupContactByPubKey(id6, 6);
    if (ci) k = findOrAddContactConv(*ci);
  }
  if (k < 0) return;
  // channel: ack = the packet's timestamp (Retry), sts for MQTT copies; a DM: its ACK went to the device
  addMsg(k, true, nullptr, text, ts > CLOCK_SEED ? ts : now_epoch(), kind == 1 ? ts : 0, kind == 1 ? 2 : 4);
  if (kind == 1) _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].sts = ts;
  _dirty = true;
}
#endif

void UITask::onConvRead(uint8_t kind, const uint8_t* id6) {
  for (int k = 0; k < SYD_MAX_CONVS; k++) {
    SydConv& c = _convs[k];
    uint8_t ck, id[6];
    if (!conv_id(c, ck, id) || ck != kind || (kind == 1 ? id[0] != id6[0] : memcmp(id, id6, 6) != 0)) continue;
    if (c.unread) { c.unread = 0; historyChanged(); _dirty = true; }
    return;
  }
}

// ---- deleting history (local only) ----
// A deleted message stays in the ring as an empty slot owned by no conversation (conv 0xFF), so ring order
// and the saved file layout don't change; new messages overwrite it in turn.
void UITask::dropMsg(int slot) {
  SydMsg& m = _msgs[slot];
  if (m.out && m.tag)   // stop a DM still being retried: deleting it means "don't send"
    for (auto& r : _retry) if (r.tag == m.tag) r.tag = 0;
  memset(&m, 0, sizeof(m));
  m.conv = 0xFF;
}

// The ring is full and the next message overwrites the oldest slot (_msg_head). Rather than always moving out the
// oldest message (with the MQTT feed a busy channel would push every quiet chat out of RAM), free a deleted slot
// if there is one, else archive the oldest message of the chat holding the most. The messages older than it move
// one slot newer, so the oldest slot is free and ring order stays chronological. Quiet chats keep their newest
// messages in RAM (Details, ACKs); within each chat the archive stays older than the ring.
void UITask::makeRoom() {
  const int N = SYD_MAX_MSGS, start = _msg_head;
  uint16_t cnt[SYD_MAX_CONVS] = {};
  int victim = -1;
  for (int i = 0; i < N; i++) {
    uint8_t c = _msgs[(start + i) % N].conv;
    if (c >= SYD_MAX_CONVS) { victim = i; break; }
    cnt[c]++;
  }
  if (victim < 0) {
    int hog = 0;
    for (int c = 1; c < SYD_MAX_CONVS; c++) if (cnt[c] > cnt[hog]) hog = c;
    for (int i = 0; i < N; i++) if (_msgs[(start + i) % N].conv == hog) { victim = i; break; }
  }
  if (victim <= 0) return;   // the oldest slot goes anyway (addMsg archives it)
  SydMsg& v = _msgs[(start + victim) % N];
  if (v.conv < SYD_MAX_CONVS) archAppend(v);
  if (v.out && v.tag)        // stop a DM still being retried
    for (auto& r : _retry) if (r.tag == v.tag) r.tag = 0;
  for (int i = victim; i > 0; i--) _msgs[(start + i) % N] = _msgs[(start + i - 1) % N];
  _msgs[start].conv = 0xFF;  // moved one newer: free, not archived again
  if (_info_slot >= 0) {     // the message Details shows may have moved
    int p = (_info_slot - start + N) % N;
    if (p < victim) _info_slot = (_info_slot + 1) % N;
  }
}

int UITask::findMsg(int slot, uint32_t ts) const {
  if (slot >= SYD_MAX_MSGS) { const SydMsg* m = msgAt(slot); return m && m->ts == ts ? slot : -1; }
  if (slot < 0) return -1;
  if (_msgs[slot].conv < SYD_MAX_CONVS && _msgs[slot].ts == ts) return slot;
  int next = (slot + 1) % SYD_MAX_MSGS;
  if (_msgs[next].conv < SYD_MAX_CONVS && _msgs[next].ts == ts) return next;
  return -1;
}

// ---- message archive (flash) ----
// The RAM ring keeps the newest messages (live state: ACKs, echoes, MQTT matching). A message pushed out of it is
// appended to its conversation's archive: chunk files of ARCH_CHUNK records, "/msaCC_SSSSS" (conversation slot,
// chunk sequence). Whole chunks are dropped: when every message in one is over ARCH_DAYS old, or when the
// flash runs low (oldest chunk of all first). Deleting one message marks its record (conv = 0xFF) in place.
// Archived messages are addressed by handles >= SYD_MAX_MSGS (conversation, chunk, record), see msgAt().
#define ARCH_CHUNK 64
#define ARCH_DAYS 30
#define ARCH_MAGIC 0x4D534131   // "MSA1"
struct ArchHdr { uint32_t magic; uint16_t rec_size, conv; };

static File s_arch_f;           // the chunk last read (kept open)
static int s_arch_f_key = -1;   // conv * 65536 + seq
static SydMsg s_arch_tmp;       // msgAt() of an archived message

static void arch_path(int conv, int seq, char* p, size_t n) { snprintf(p, n, "/msa%02d_%05d", conv, seq); }
static void arch_close() { if (s_arch_f_key >= 0) { s_arch_f.close(); s_arch_f_key = -1; } }
static int arch_handle(int conv, int seq, int idx) { return SYD_MAX_MSGS + ((conv * 65536 + seq) * ARCH_CHUNK + idx); }
static void arch_split(int h, int& conv, int& seq, int& idx) {
  h -= SYD_MAX_MSGS; idx = h % ARCH_CHUNK; h /= ARCH_CHUNK; seq = h % 65536; conv = h / 65536;
}
static size_t fs_low() {   // free flash to keep (contacts and the ring file are rewritten whole)
#ifdef MESHSYD_HOST
  return 0;
#else
  size_t t = SPIFFS.totalBytes(), r = t / 4;
  return r < 128 * 1024 ? 128 * 1024 : r;
#endif
}
static size_t fs_free() {
#ifdef MESHSYD_HOST
  return SIZE_MAX;
#else
  size_t t = SPIFFS.totalBytes(), u = SPIFFS.usedBytes();
  return u < t ? t - u : 0;
#endif
}

// Open chunk (cached for reads); false if missing or written by another build (record size differs).
static bool arch_open(int conv, int seq) {
  int key = conv * 65536 + seq;
  if (s_arch_f_key == key) return true;
  arch_close();
  char p[24]; arch_path(conv, seq, p, sizeof(p));
  s_arch_f = SPIFFS.open(p, "r");
  if (!s_arch_f) return false;
  ArchHdr h;
  if (s_arch_f.read((uint8_t*)&h, sizeof(h)) != sizeof(h) || h.magic != ARCH_MAGIC || h.rec_size != sizeof(SydMsg)) {
    s_arch_f.close(); return false;
  }
  s_arch_f_key = key;
  return true;
}
static int arch_recs() { size_t sz = s_arch_f.size(); return sz > sizeof(ArchHdr) ? (int)((sz - sizeof(ArchHdr)) / sizeof(SydMsg)) : 0; }
static bool arch_rec(int idx, SydMsg& m) {
  return s_arch_f.seek(sizeof(ArchHdr) + (size_t)idx * sizeof(SydMsg)) &&
         s_arch_f.read((uint8_t*)&m, sizeof(m)) == sizeof(m);
}

// Which chunks exist: from the file names.
void UITask::archScan() {
  memset(_arch_first, 0, sizeof(_arch_first)); memset(_arch_last, 0, sizeof(_arch_last));
  memset(_arch_any, 0, sizeof(_arch_any));
  auto note = [this](const char* name) {
    if (*name == '/') name++;
    int conv, seq;
    if (sscanf(name, "msa%2d_%5d", &conv, &seq) != 2 || conv < 0 || conv >= SYD_MAX_CONVS) return;
    if (!_arch_any[conv]) { _arch_any[conv] = 1; _arch_first[conv] = _arch_last[conv] = seq; return; }
    if (seq < _arch_first[conv]) _arch_first[conv] = seq;
    if (seq > _arch_last[conv]) _arch_last[conv] = seq;
  };
#ifdef MESHSYD_HOST
  std::string dir = SPIFFS.full("/");
  if (DIR* d = opendir(dir.c_str())) {
    while (struct dirent* e = readdir(d)) note(e->d_name);
    closedir(d);
  }
#else
  File root = SPIFFS.open("/");
  for (File f = root.openNextFile(); f; f = root.openNextFile()) { note(f.name()); f.close(); }
  root.close();
#endif
  for (int c = 0; c < SYD_MAX_CONVS; c++) if (_arch_any[c] && !_convs[c].used) archRemoveConv(c);   // stale
}

void UITask::archRemoveConv(int conv) {
  if (conv < 0 || conv >= SYD_MAX_CONVS || !_arch_any[conv]) return;
  arch_close();
  char p[24];
  for (int s = _arch_first[conv]; s <= _arch_last[conv]; s++) { arch_path(conv, s, p, sizeof(p)); SPIFFS.remove(p); }
  _arch_any[conv] = 0;
}

// Drop the chunk whose first message is the oldest of all. False if there is none.
bool UITask::archDropOldest() {
  int best = -1; uint32_t best_ts = 0;
  SydMsg m;
  for (int c = 0; c < SYD_MAX_CONVS; c++) {
    if (!_arch_any[c]) continue;
    uint32_t ts = 0;   // unreadable chunk: oldest
    if (arch_open(c, _arch_first[c]) && arch_recs() > 0 && arch_rec(0, m)) ts = m.ts;
    if (best < 0 || ts < best_ts) { best = c; best_ts = ts; }
  }
  if (best < 0) return false;
  archDropFirst(best);
  return true;
}

void UITask::archDropFirst(int conv) {
  arch_close();
  char p[24]; arch_path(conv, _arch_first[conv], p, sizeof(p));
  SPIFFS.remove(p);
  if (_arch_first[conv] >= _arch_last[conv]) _arch_any[conv] = 0;
  else _arch_first[conv]++;
}

void UITask::archAppend(const SydMsg& msg) {
  int conv = msg.conv;
  if (conv >= SYD_MAX_CONVS || !_convs[conv].used) return;
  SydMsg m = msg;
  if (m.status == 1) m.status = 4;   // still waiting for an ACK: it can't arrive for an archived message
  int n = ARCH_CHUNK;                // records in the last chunk (unreadable: start a new one)
  if (_arch_any[conv] && arch_open(conv, _arch_last[conv])) {
    n = arch_recs();
    SydMsg prev;   // after a restart the saved ring can still hold the message archived just before
    if (n > 0 && arch_rec(n - 1, prev) && memcmp(&prev, &m, sizeof(m)) == 0) return;
  }
  for (int i = 0; i < 64 && fs_free() < fs_low() + sizeof(SydMsg) + 2048; i++)   // full: oldest chunks go
    if (!archDropOldest()) break;
  arch_close();
  bool have = _arch_any[conv], fresh = !have || n >= ARCH_CHUNK;
  int seq = have && fresh ? _arch_last[conv] + 1 : _arch_last[conv];   // none left: reuse the number
  if (seq > 65535) return;
  char p[24]; arch_path(conv, seq, p, sizeof(p));
  File f = SPIFFS.open(p, fresh ? "w" : "a");
  if (!f) return;
  if (fresh) { ArchHdr h = { ARCH_MAGIC, (uint16_t)sizeof(SydMsg), (uint16_t)conv }; f.write((const uint8_t*)&h, sizeof(h)); }
  f.write((const uint8_t*)&m, sizeof(m));
  f.close();
  if (!have) { _arch_any[conv] = 1; _arch_first[conv] = seq; }
  _arch_last[conv] = seq;
}

bool UITask::archRead(int h, SydMsg& m) const {
  int conv, seq, idx; arch_split(h, conv, seq, idx);
  if (conv >= SYD_MAX_CONVS || !_arch_any[conv] || seq < _arch_first[conv] || seq > _arch_last[conv]) return false;
  return arch_open(conv, seq) && idx < arch_recs() && arch_rec(idx, m) && m.conv == conv;
}

bool UITask::archMark(int h, uint32_t ts) {
  SydMsg m;
  if (!archRead(h, m) || m.ts != ts) return false;
  int conv, seq, idx; arch_split(h, conv, seq, idx);
  arch_close();
  char p[24]; arch_path(conv, seq, p, sizeof(p));
  File f = SPIFFS.open(p, "r+");
  if (!f) return false;
  m.conv = 0xFF;
  bool ok = f.seek(sizeof(ArchHdr) + (size_t)idx * sizeof(SydMsg)) && f.write((const uint8_t*)&m, sizeof(m)) == sizeof(m);
  f.close();
  return ok;
}

// Every ARCH_DAYS: drop chunks (and ring messages) older than that. The cut-off never runs ahead of the newest
// message, so a clock set wrongly into the future can't wipe the history; an unset clock skips it.
void UITask::archRecycle() {
  uint32_t now = rtc_clock.getCurrentTime();
  if (now < 1772323200UL) return;   // 2026-03-01: clock not set
  uint32_t newest = 0;
  for (int i = 0; i < SYD_MAX_MSGS; i++) if (_msgs[i].conv < SYD_MAX_CONVS && _msgs[i].ts > newest) newest = _msgs[i].ts;
  SydMsg m;
  for (int c = 0; c < SYD_MAX_CONVS; c++)
    if (_arch_any[c] && arch_open(c, _arch_last[c]) && arch_recs() > 0 && arch_rec(arch_recs() - 1, m) && m.ts > newest) newest = m.ts;
  if (!newest) return;
  uint32_t cut = (newest < now ? newest : now) - ARCH_DAYS * 86400UL;
  for (int c = 0; c < SYD_MAX_CONVS; c++) {
    while (_arch_any[c]) {   // a chunk goes when its newest record is past the cut-off
      if (arch_open(c, _arch_first[c]) && arch_recs() > 0 && arch_rec(arch_recs() - 1, m) && m.ts >= cut) break;
      archDropFirst(c);
    }
  }
  bool changed = false;
  for (int i = 0; i < SYD_MAX_MSGS; i++)
    if (_msgs[i].conv < SYD_MAX_CONVS && _msgs[i].ts < cut && !(_msgs[i].out && _msgs[i].status == 1)) {
      int c = _msgs[i].conv; dropMsg(i); convRefreshLast(c); changed = true;
    }
  if (changed) { _dirty = true; historyChanged(); }
}

// The newest 'max' messages of a conversation, oldest first: archived ones (handles) then the ring's (slots).
int UITask::convView(int conv, int max, int* out, bool* more) const {
  int n = 0;
  if (more) *more = false;
  int start = (_msg_head + SYD_MAX_MSGS - _msg_count) % SYD_MAX_MSGS;
  for (int i = _msg_count - 1; i >= 0; i--) {
    int slot = (start + i) % SYD_MAX_MSGS;
    if (_msgs[slot].conv != conv) continue;
    if (n == max) { if (more) *more = true; goto done; }
    out[n++] = slot;
  }
  if (conv >= 0 && conv < SYD_MAX_CONVS && _arch_any[conv]) {
    for (int s = _arch_last[conv]; s >= _arch_first[conv]; s--) {
      if (!arch_open(conv, s)) continue;
      int recs = arch_recs(), live[ARCH_CHUNK], k = 0;
      SydMsg m;
      for (int j = 0; j < recs && j < ARCH_CHUNK; j++) if (arch_rec(j, m) && m.conv == conv) live[k++] = j;
      while (k > 0) {
        if (n == max) { if (more) *more = true; goto done; }
        out[n++] = arch_handle(conv, s, live[--k]);
      }
    }
  }
done:
  for (int i = 0, j = n - 1; i < j; i++, j--) { int t = out[i]; out[i] = out[j]; out[j] = t; }
  return n;
}

const SydMsg* UITask::msgAt(int h) const {
  if (h >= 0 && h < SYD_MAX_MSGS) return &_msgs[h];
  if (h >= SYD_MAX_MSGS && archRead(h, s_arch_tmp)) return &s_arch_tmp;
  return nullptr;
}

void UITask::convRefreshLast(int conv) {
  SydConv& c = _convs[conv];
  int start = (_msg_head + SYD_MAX_MSGS - _msg_count) % SYD_MAX_MSGS;
  for (int i = _msg_count - 1; i >= 0; i--) {
    const SydMsg& m = _msgs[(start + i) % SYD_MAX_MSGS];
    if (m.conv == conv) { conv_set_last(c, m); return; }
  }
  int h;
  if (convView(conv, 1, &h, nullptr) == 1) { const SydMsg* m = msgAt(h); if (m) { conv_set_last(c, *m); return; } }
  c.last[0] = 0;
  c.last_ts = 0;   // empty chats sort last
  c.unread = 0;
}

bool UITask::deleteMsg(int slot, uint32_t ts) {
  slot = findMsg(slot, ts);
  if (slot < 0) return false;
  if (slot >= SYD_MAX_MSGS) {
    int conv = msgAt(slot)->conv;
    if (!archMark(slot, ts)) return false;
    convRefreshLast(conv);
    _dirty = true; historyChanged();
    return true;
  }
  SydMsg& m = _msgs[slot];
  int conv = m.conv;
  dropMsg(slot);
  convRefreshLast(conv);
  _dirty = true; historyChanged();
  return true;
}

int UITask::convMsgCount(int conv) const {
  int n = 0;
  for (int i = 0; i < _msg_count; i++) if (_msgs[i].conv == conv) n++;
  if (conv >= 0 && conv < SYD_MAX_CONVS && _arch_any[conv]) {
    SydMsg m;
    for (int s = _arch_first[conv]; s <= _arch_last[conv]; s++)
      if (arch_open(conv, s)) for (int j = 0, r = arch_recs(); j < r; j++) if (arch_rec(j, m) && m.conv == conv) n++;
  }
  return n;
}

void UITask::clearConversation(int conv) {
  if (conv < 0 || conv >= SYD_MAX_CONVS) return;
  for (int i = 0; i < SYD_MAX_MSGS; i++) if (_msgs[i].conv == conv) dropMsg(i);
  archRemoveConv(conv);
  convRefreshLast(conv);
  _dirty = true; historyChanged();
}

int UITask::totalUnread() const {
  int n = 0;
  for (int i = 0; i < SYD_MAX_CONVS; i++) if (_convs[i].used) n += _convs[i].unread;
  return n;
}

// ---- channel replies and mentions ----
bool UITask::canReply(int slot) const {
  const SydMsg* m = msgAt(slot);
  return m && !m->out && m->sender[0] && m->conv < SYD_MAX_CONVS && _convs[m->conv].is_channel;
}
// Retry a channel message: no one confirms channel messages, so a send nobody repeated is just lost.
// The resend is the identical packet (same timestamp, name and text give the same bytes and packet ID):
// repeaters and phones that already have it drop it, so no one sees it twice; only those that missed it
// pass it on. Its repeats add to the same "heard" count. Once a repeat is heard, the repeaters that passed it on
// drop the identical packet: Retry is then off, and "Resend" sends a new packet instead.
bool UITask::canRetry(int slot) const {
  const SydMsg* m = msgAt(slot);
  return m && m->out && m->ack && m->echoes == 0 && m->conv < SYD_MAX_CONVS && _convs[m->conv].is_channel;
}
bool UITask::canResendNew(int slot) const {
  const SydMsg* m = msgAt(slot);
  return m && m->out && m->text[0] && m->conv < SYD_MAX_CONVS && _convs[m->conv].is_channel;
}
// The same text as a new message: a new timestamp makes a new packet (repeaters that had the first one pass this
// one on too), and a new entry in the chat. Who got the first one sees it twice.
void UITask::resendNew(int slot) {
  if (!canResendNew(slot)) return;
  const SydMsg* m = msgAt(slot);
  char text[sizeof(m->text)];
  memcpy(text, m->text, sizeof(text)); text[sizeof(text) - 1] = 0;   // sending adds a message: the slot may be reused
  _open_conv = m->conv;
  sendCompose(text, 0);
}
void UITask::retryChannel(int slot) {
  if (!canRetry(slot) || noLink()) return;
  if (slot >= SYD_MAX_MSGS) return;   // (archived: older than the history kept in RAM)
  SydMsg* m = &_msgs[slot];
  ChannelDetails cd;
  if (!the_mesh.getChannel(_convs[m->conv].chan_idx, cd)) { toast("Channel not found"); return; }
  if (!m->tag) m->tag = ++_tag_ctr;
  the_mesh.uiTrackNextTx(m->tag, PAYLOAD_TYPE_GRP_TXT);
  bool ok = the_mesh.sendGroupMessage(m->ack, cd.channel, the_mesh.getNodeName(), m->text, strlen(m->text));
  if (ok) { m->status = 2; heardAdd(m->tag, HE_SENT, OUT_PATH_UNKNOWN); toast("Sent again"); _meta_due = millis() + 31000; }
  else toast("Couldn't send");
  _dirty = true; historyChanged();
}
void UITask::replyTo(int slot) {
  if (!canReply(slot)) return;
  const SydMsg* m = msgAt(slot);
  _open_conv = m->conv;
  strncpy(_reply_to, m->sender, sizeof(_reply_to) - 1);
  _reply_to[sizeof(_reply_to) - 1] = 0;
  show(SydScreen::Compose);
}
const char* const QUICK_REPLIES[] = { "OK", "Yes", "No", "Ack", "Ping", "Pong", "Test", "Thanks!", "On my way", "Call me", "Where are you?" };
const int QUICK_REPLIES_N = sizeof(QUICK_REPLIES) / sizeof(*QUICK_REPLIES);

int UITask::replyPrefix(char* buf, size_t n) const {
  if (!n) return 0;
  buf[0] = 0;
  if (!_reply_to[0]) return 0;
  int k = snprintf(buf, n, "@[%s] ", _reply_to);
  return k < 0 ? 0 : k >= (int)n ? (int)n - 1 : k;
}
bool UITask::mentionsMe(const char* text) const {
  const char* me = the_mesh.getNodeName();
  if (!text || !me || !me[0]) return false;
  size_t ml = strlen(me);
  for (const char* p = strstr(text, "@["); p; p = strstr(p + 2, "@["))
    if (strncmp(p + 2, me, ml) == 0 && p[2 + ml] == ']') return true;
  return false;
}
bool UITask::fmtMentions(const char* in, char* out, size_t n) const {
  const char* me = the_mesh.getNodeName();
  size_t ml = me ? strlen(me) : 0;
  bool changed = false;
  size_t o = 0;
  if (!n) return false;
  for (const char* p = in; *p && o + 1 < n; ) {
    const char* end = (p[0] == '@' && p[1] == '[') ? strchr(p + 2, ']') : nullptr;
    if (end && end - p - 2 > 0 && end - p - 2 <= 31) {
      size_t nl = end - p - 2;
      bool mine = ml && nl == ml && strncmp(p + 2, me, ml) == 0;
      if (o + 10 + nl + 1 >= n) break;
      o += snprintf(out + o, n - o, "#%06X @", (unsigned)(mine ? C_AMBER_TXT : C_ACCENT));
      for (size_t k = 0; k < nl; k++) if (p[2 + k] != '#') out[o++] = p[2 + k];   // '#' would end the colour
      out[o++] = '#';
      p = end + 1; changed = true;
      continue;
    }
    if (*p == '#') { if (o + 2 >= n) break; out[o++] = '#'; out[o++] = '#'; p++; changed = true; continue; }
    out[o++] = *p++;
  }
  out[o] = 0;
  return changed;
}

void UITask::sendCompose(const char* text, uint8_t route) {
#ifdef MESHSYD_HOST
  if (rptRoom() && _open_conv == _room_conv) {   // a post as the room itself (its members get it over the mesh)
    if (!text || !text[0]) return;
    std::string err;
    if (!the_mesh.console().roomPost(text, &err)) toast(err.c_str());
    rptPollPosts();
    show(SydScreen::Conversation);
    return;
  }
#endif
  if (noLink()) return;
  _reply_to[0] = 0;
  if (_open_conv < 0 || !text || !text[0]) return;
  SydConv& c = _convs[_open_conv];
  uint32_t ts = rtc_clock.getCurrentTimeUnique();
  uint32_t tag = ++_tag_ctr;
  the_mesh.uiTrackNextTx(tag, c.is_channel ? PAYLOAD_TYPE_GRP_TXT : PAYLOAD_TYPE_TXT_MSG);
  if (c.is_channel) {
    ChannelDetails cd;
    if (!the_mesh.getChannel(c.chan_idx, cd)) { toast("Channel not found"); return; }
    bool ok = the_mesh.sendGroupMessage(ts, cd.channel, the_mesh.getNodeName(), text, strlen(text));
#ifdef MESH_DEBUG
    Serial.printf("MeshSyd: channel send '%s' idx %d ts %lu -> %s\n", cd.name, c.chan_idx, (unsigned long)ts, ok ? "queued" : "FAILED");
#endif
    addMsg(_open_conv, true, nullptr, text, now_epoch(), ts, ok ? 2 : 3);   // ack = the packet's timestamp (Retry)
#ifndef MESHSYD_HOST
    if (ok) { uint8_t id[6] = { c.chan_idx }; the_mesh.uiNoteSent(1, id, ts, text); }   // a MeshSyd app shows it too
#endif
#ifdef MESHSYD_FEED
    _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].sts = ts;   // the timestamp in the packet (MQTT matches it)
#endif
    if (ok) { heardAdd(tag, HE_SENT, OUT_PATH_UNKNOWN); _meta_due = millis() + 31000; }
  } else {
    ContactInfo* ci = the_mesh.lookupContactByPubKey(c.pub_prefix, 6);
    if (!ci) { toast("Contact not found"); return; }
    addMsg(_open_conv, true, nullptr, text, now_epoch(), 0, 1);
#ifndef MESHSYD_HOST
    the_mesh.uiNoteSent(0, c.pub_prefix, ts, text);   // a MeshSyd app shows it too
#endif
    _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].tag = tag;
    _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].route = route + 1;
    // take a free retry slot, or the oldest one (that message then just stops retrying)
    SydRetry* slot = &_retry[0];
    for (auto& r : _retry) { if (!r.tag) { slot = &r; break; } if ((long)(r.deadline - slot->deadline) < 0) slot = &r; }
    if (slot->tag && !slot->done) { SydMsg* om = msgByTag(slot->tag); if (om && om->status == 1) om->status = 4; }
    memset(slot, 0, sizeof(*slot));
    slot->tag = tag;
    memcpy(slot->pub, ci->id.pub_key, 6);
    slot->send_ts = ts;
    slot->route = route;
    slot->total = route == SYD_ROUTE_DIRECT ? RETRY_DIRECT_TRIES
                : route == SYD_ROUTE_FLOOD || ci->out_path_len == OUT_PATH_UNKNOWN ? RETRY_FLOOD_TRIES
                : RETRY_DIRECT_TRIES + 1;
    if (route == SYD_ROUTE_DIRECT) toast("Sending direct (nearby only)");
    else if (route == SYD_ROUTE_FLOOD) toast("Sending by flood");
    if (!retrySend(*slot)) {
      slot->tag = 0;
      SydMsg* m = msgByTag(tag); if (m) m->status = 3;
    }
    show(SydScreen::Conversation);
    return;
  }
  _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].tag = tag;
  show(SydScreen::Conversation);
}
