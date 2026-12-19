// MeshSyd: the companion's Bluetooth link on NimBLE (see NimBLESerialInterface.h). Mirrors MeshCore's
// helpers/esp32/SerialBLEInterface.cpp: Nordic UART service, encrypted + authenticated (static PIN, MITM,
// bonding) read/notify TX and write RX, frames queued 4 deep each way, writes spaced 60 ms apart.
#ifdef MESHSYD_NIMBLE

#include "NimBLESerialInterface.h"
#include <Arduino.h>
#include "esp_mac.h"

#define SERVICE_UUID           "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define CHARACTERISTIC_UUID_RX "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define CHARACTERISTIC_UUID_TX "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

#define ADVERT_RESTART_DELAY   1000   // millis
#define BLE_WRITE_MIN_INTERVAL 60

void NimBLESerialInterface::begin(const char* prefix, char* name, uint32_t pin_code) {
  _pin_code = pin_code;

  if (strcmp(name, "@@MAC") == 0) {
    uint8_t addr[8] = {};
    esp_efuse_mac_get_default(addr);
    sprintf(name, "%02X%02X%02X%02X%02X%02X", addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
  }
  char dev_name[32 + 16];
  sprintf(dev_name, "%s%s", prefix, name);

  NimBLEDevice::init(dev_name);
  NimBLEDevice::setMTU(MAX_FRAME_SIZE);
  NimBLEDevice::setSecurityAuth(true, true, true);         // bonding, MITM, secure connections
  NimBLEDevice::setSecurityPasskey(pin_code);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);  // the phone types our PIN

  pServer = NimBLEDevice::createServer();
  pServer->setCallbacks(this, false);
  pServer->advertiseOnDisconnect(false);   // checkRecvFrame restarts it, as the Bluedroid version does

  pService = pServer->createService(SERVICE_UUID);
  pTxCharacteristic = pService->createCharacteristic(CHARACTERISTIC_UUID_TX,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::READ_AUTHEN);
  NimBLECharacteristic* rx = pService->createCharacteristic(CHARACTERISTIC_UUID_RX,
      NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::WRITE_AUTHEN);
  rx->setCallbacks(this);

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);
  adv->setScanResponse(true);   // the name goes in the scan response (the 128-bit UUID fills the advert)
#ifdef MESHSYD_BLE_ADV_MS   // power: a slower advert (units of 0.625 ms); the phone finds the node within a second or so
  adv->setMinInterval(MESHSYD_BLE_ADV_MS * 8 / 10);
  adv->setMaxInterval(MESHSYD_BLE_ADV_MS * 16 / 10);
#endif
}

// -------- server callbacks (NimBLE host task)

void NimBLESerialInterface::onConnect(NimBLEServer* s, ble_gap_conn_desc* desc) {
  last_conn_handle = desc->conn_handle;
}

void NimBLESerialInterface::onDisconnect(NimBLEServer* s, ble_gap_conn_desc* desc) {
  deviceConnected = false;
  if (_isEnabled) adv_restart_time = millis() + ADVERT_RESTART_DELAY;
}

uint32_t NimBLESerialInterface::onPassKeyRequest() { return _pin_code; }

bool NimBLESerialInterface::onConfirmPIN(uint32_t pass_key) { return true; }

void NimBLESerialInterface::onAuthenticationComplete(ble_gap_conn_desc* desc) {
  if (desc->sec_state.encrypted && desc->sec_state.authenticated) {
    deviceConnected = true;
  } else {
    pServer->disconnect(desc->conn_handle);
    adv_restart_time = millis() + ADVERT_RESTART_DELAY;
  }
}

void NimBLESerialInterface::onWrite(NimBLECharacteristic* c, ble_gap_conn_desc* desc) {
  NimBLEAttValue v = c->getValue();
  if (v.length() > MAX_FRAME_SIZE) return;
  Frame frame = {};
  frame.len = v.length();
  memcpy(frame.buf, v.data(), frame.len);
  xQueueSend(recv_queue, &frame, 0);
}

// ---------- public methods

void NimBLESerialInterface::clearBuffers() {
  xQueueReset(recv_queue);
  send_queue_len = 0;
}

void NimBLESerialInterface::enable() {
  if (_isEnabled) return;
  _isEnabled = true;
  clearBuffers();
  pService->start();
  pServer->start();
  NimBLEDevice::getAdvertising()->start();
  adv_restart_time = 0;
}

void NimBLESerialInterface::disable() {
  _isEnabled = false;
  NimBLEDevice::getAdvertising()->stop();
  if (last_conn_handle != 0xFFFF) pServer->disconnect(last_conn_handle);
  oldDeviceConnected = deviceConnected = false;
  adv_restart_time = 0;
}

size_t NimBLESerialInterface::writeFrame(const uint8_t src[], size_t len) {
  if (len > MAX_FRAME_SIZE) return 0;
  if (deviceConnected && len > 0) {
    if (send_queue_len >= FRAME_QUEUE_SIZE) return 0;
    send_queue[send_queue_len].len = len;
    memcpy(send_queue[send_queue_len].buf, src, len);
    send_queue_len++;
    return len;
  }
  return 0;
}

bool NimBLESerialInterface::isWriteBusy() const {
  return millis() < _last_write + BLE_WRITE_MIN_INTERVAL;
}

size_t NimBLESerialInterface::checkRecvFrame(uint8_t dest[]) {
  if (send_queue_len > 0 && millis() >= _last_write + BLE_WRITE_MIN_INTERVAL) {
    _last_write = millis();
    pTxCharacteristic->setValue(send_queue[0].buf, send_queue[0].len);
    pTxCharacteristic->notify();
    send_queue_len--;
    for (int i = 0; i < send_queue_len; i++) send_queue[i] = send_queue[i + 1];
  }

  Frame frame;
  if (xQueueReceive(recv_queue, &frame, 0) == pdTRUE) {
    memcpy(dest, frame.buf, frame.len);
    return frame.len;
  }

  if (deviceConnected != oldDeviceConnected) {
    if (!deviceConnected) {
      clearBuffers();
      adv_restart_time = millis() + ADVERT_RESTART_DELAY;
    } else {
      NimBLEDevice::getAdvertising()->stop();
      adv_restart_time = 0;
    }
    oldDeviceConnected = deviceConnected;
  }

  if (adv_restart_time && millis() >= adv_restart_time) {
    if (pServer->getConnectedCount() == 0) NimBLEDevice::getAdvertising()->start();
    adv_restart_time = 0;
  }
  return 0;
}

#endif
