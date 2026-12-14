// MeshSyd core: Settings that talk to the node — radio, identity key.
#include "meshsyd_ui.h"
#include "core.h"

// ---- Settings > Radio ----
static const UITask::RadioPreset RADIO_PRESETS[] = {
  { "USA / Canada",       910.525f,  62.5f,  7, 5 },
  { "EU / UK (narrow)",   869.618f,  62.5f,  8, 8 },
  { "EU / UK (long range)", 869.525f, 250.0f, 11, 5 },
  { "Australia",          915.800f, 250.0f, 10, 5 },
  { "New Zealand",        917.375f, 250.0f, 11, 5 },
};
static const float RADIO_BWS[] = { 7.8f, 10.4f, 15.6f, 20.8f, 31.25f, 41.7f, 62.5f, 125.0f, 250.0f, 500.0f };

const UITask::RadioPreset* UITask::radioPresets(int* n) { *n = sizeof(RADIO_PRESETS) / sizeof(RADIO_PRESETS[0]); return RADIO_PRESETS; }

void UITask::radioEditStart() {
  _rf_freq = _node_prefs->freq; _rf_bw = _node_prefs->bw; _rf_sf = _node_prefs->sf; _rf_cr = _node_prefs->cr;
  _rf_tx = _node_prefs->tx_power_dbm;
}

static bool feq(float a, float b, float eps) { return a > b ? a - b < eps : b - a < eps; }

bool UITask::radioChanged() const {
  return !feq(_rf_freq, _node_prefs->freq, 0.0005f) || !feq(_rf_bw, _node_prefs->bw, 0.05f) || _rf_sf != _node_prefs->sf ||
         _rf_cr != _node_prefs->cr || _rf_tx != _node_prefs->tx_power_dbm;
}

int UITask::radioPresetMatch() const {
  int n; const RadioPreset* p = radioPresets(&n);
  for (int i = 0; i < n; i++)
    if (feq(_rf_freq, p[i].freq, 0.0005f) && feq(_rf_bw, p[i].bw, 0.05f) && _rf_sf == p[i].sf && _rf_cr == p[i].cr) return i;
  return -1;
}

void UITask::radioStep(int field) {
  if (field == 0) {
    int n = sizeof(RADIO_BWS) / sizeof(RADIO_BWS[0]), k = 0;
    for (int i = 0; i < n; i++) if (feq(_rf_bw, RADIO_BWS[i], 0.05f)) k = (i + 1) % n;
    _rf_bw = RADIO_BWS[k];
  } else if (field == 1) _rf_sf = _rf_sf >= 12 || _rf_sf < 5 ? 5 : _rf_sf + 1;
  else _rf_cr = _rf_cr >= 8 || _rf_cr < 5 ? 5 : _rf_cr + 1;
}

int8_t UITask::maxTxPower() const { return the_mesh.uiMaxTxPower(); }

void UITask::radioApply() {
  if (noLink()) return;
  bool radio = !feq(_rf_freq, _node_prefs->freq, 0.0005f) || !feq(_rf_bw, _node_prefs->bw, 0.05f) ||
               _rf_sf != _node_prefs->sf || _rf_cr != _node_prefs->cr;
  if (rptMode()) busy("Saving\xE2\x80\xA6");
  if (radio && !the_mesh.uiSetRadio(_rf_freq, _rf_bw, _rf_sf, _rf_cr)) { toast(nodeError("The node refused these settings")); return; }
  if (_rf_tx != _node_prefs->tx_power_dbm && !the_mesh.uiSetTxPower(_rf_tx)) { toast(nodeError("The node refused this TX power")); return; }
  if (rptMode() && radio) {   // a repeater saves them; its radio changes when it restarts
    _rpt.board[0] = 0; _rpt_next = 0;   // (read again)
    rptAskReboot();
  } else
  toast("Radio settings applied");
  radioEditStart();
  _dirty = true;
}

// ---- Settings > Node: identity key ----
bool UITask::nodeKeyHex(char* out, size_t n) {
  if (noLink()) return false;
  uint8_t k[64];
  int r = the_mesh.uiExportKey(k);
  if (r != 1) { toast(r < 0 ? "This node's firmware doesn't allow key export" : "Couldn't read the key"); return false; }
  for (int i = 0; i < 64 && (size_t)i * 2 + 2 < n; i++) snprintf(out + i * 2, 3, "%02X", k[i]);
  memset(k, 0, sizeof(k));
  return true;
}

void UITask::nodeKeyImport(const char* hex) {
  if (noLink()) return;
  uint8_t k[64]; int nb = 0, hi = -1;
  for (const char* p = hex; *p && nb <= 64; p++) {
    char c = *p; int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -2;
    if (v == -2) { if (c == ' ' || c == ':' || c == '-' || c == '\n') continue; toast("Not a hex key"); return; }
    if (hi < 0) hi = v; else { if (nb < 64) k[nb] = uint8_t(hi << 4 | v); nb++; hi = -1; }
  }
  if (nb != 64 || hi >= 0) { toast("The key is 128 hex digits"); return; }
  int r = the_mesh.uiImportKey(k);
  memset(k, 0, sizeof(k));
  if (r == 1) toast("Key imported \xC2\xB7 send an advert");
  else if (r == 0) toast("That isn't a valid private key");
  else if (r == -1) toast("This node's firmware doesn't allow key import");
  else toast("Couldn't save the key");
  _dirty = true;
}

void UITask::setNodeName(const char* name) {
  if (noLink()) return;
  if (!name || !name[0]) return;
  if (rptMode()) { rptSetName(name); return; }
  strncpy(_node_prefs->node_name, name, sizeof(_node_prefs->node_name) - 1);
  _node_prefs->node_name[sizeof(_node_prefs->node_name) - 1] = 0;
  the_mesh.savePrefs();
  toast("Name saved");
}

void UITask::toggleBluetooth() {
  if (isBluetoothEnabled()) disableBluetooth(); else enableBluetooth();
  _dirty = true;
}


// Mesh time: median of (their advert clock - our receive time) over nodes heard in the last 2 hours.
bool mesh_time_offset(int32_t* out, int* samples) {
  int32_t off[24]; int n = 0;
  uint32_t now = now_epoch();
  for (int i = MAX_ANON_CONTACTS; i < the_mesh.getTotalContactSlots() && n < 24; i++) {
    ContactInfo ci;
    if (!the_mesh.getContactByIdx(i, ci) || !ci.name[0]) continue;
    if (ci.lastmod + 7200 < now || ci.lastmod > now + 60) continue;
    if (ci.last_advert_timestamp < CLOCK_SEED) continue;
    off[n++] = (int32_t)(ci.last_advert_timestamp - ci.lastmod);
  }
  *samples = n;
  if (n == 0) return false;
  for (int i = 1; i < n; i++) { int32_t v = off[i]; int j = i - 1; while (j >= 0 && off[j] > v) { off[j + 1] = off[j]; j--; } off[j + 1] = v; }
  *out = off[n / 2];
  return true;
}
