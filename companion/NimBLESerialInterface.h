#pragma once
// MeshSyd: the companion's Bluetooth link on the NimBLE stack (NimBLE-Arduino 1.4) instead of Bluedroid.
// Same service, characteristics, PIN pairing and framing as MeshCore's helpers/esp32/SerialBLEInterface;
// about 30 KB less heap, which the CYD (no PSRAM) needs. Built when MESHSYD_NIMBLE is defined.
#ifdef MESHSYD_NIMBLE

#include <helpers/BaseSerialInterface.h>
#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

class NimBLESerialInterface : public BaseSerialInterface, NimBLEServerCallbacks, NimBLECharacteristicCallbacks {
  NimBLEServer* pServer = nullptr;
  NimBLEService* pService = nullptr;
  NimBLECharacteristic* pTxCharacteristic = nullptr;
  volatile bool deviceConnected = false;
  bool oldDeviceConnected = false;
  bool _isEnabled = false;
  uint16_t last_conn_handle = 0xFFFF;
  uint32_t _pin_code = 0;
  unsigned long _last_write = 0;
  unsigned long adv_restart_time = 0;

  struct Frame {
    uint8_t len;
    uint8_t buf[MAX_FRAME_SIZE];
  };

  #define FRAME_QUEUE_SIZE  4
  StaticQueue_t recv_queue_state;
  uint8_t recv_queue_storage[FRAME_QUEUE_SIZE * sizeof(Frame)];
  QueueHandle_t recv_queue;
  int send_queue_len = 0;
  Frame send_queue[FRAME_QUEUE_SIZE];

  void clearBuffers();

protected:
  // NimBLEServerCallbacks
  void onConnect(NimBLEServer* s, ble_gap_conn_desc* desc) override;
  void onDisconnect(NimBLEServer* s, ble_gap_conn_desc* desc) override;
  uint32_t onPassKeyRequest() override;
  bool onConfirmPIN(uint32_t pass_key) override;
  void onAuthenticationComplete(ble_gap_conn_desc* desc) override;

  // NimBLECharacteristicCallbacks
  void onWrite(NimBLECharacteristic* c, ble_gap_conn_desc* desc) override;

public:
  NimBLESerialInterface() {
    recv_queue = xQueueCreateStatic(FRAME_QUEUE_SIZE, sizeof(Frame), recv_queue_storage, &recv_queue_state);
  }

  void begin(const char* prefix, char* name, uint32_t pin_code);

  void enable() override;
  void disable() override;
  bool isEnabled() const override { return _isEnabled; }
  bool isConnected() const override { return deviceConnected; }
  bool isWriteBusy() const override;
  size_t writeFrame(const uint8_t src[], size_t len) override;
  size_t checkRecvFrame(uint8_t dest[]) override;
};

#endif
