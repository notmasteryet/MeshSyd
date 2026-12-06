// Host copy of meshcore/src/helpers/ui/AbstractUITask.h (same interface).
#pragma once
#include <MeshCore.h>
#include <helpers/ui/DisplayDriver.h>
#include <helpers/SensorManager.h>
#include <helpers/MultiSerialInterface.h>
#include <Arduino.h>
#include <helpers/CompanionNodePrefs.h>
#include "MyMesh.h"

enum class UIEventType { none, contactMessage, channelMessage, roomMessage, newContactMessage, ack };

class AbstractUITask : public MyMesh::Listener {
protected:
  mesh::MainBoard* _board;
  MultiSerialInterface* _interfaceManager;
  AbstractUITask(mesh::MainBoard* board, MultiSerialInterface* im = nullptr) : _board(board), _interfaceManager(im) {}
public:
  bool hasConnection() const { return _interfaceManager->isConnected(); }
  uint16_t getBattMilliVolts() const { return _board->getBattMilliVolts(); }
  bool isBluetoothEnabled() const { return _interfaceManager->isBluetoothEnabled(); }
  void enableBluetooth() { _interfaceManager->enableBluetooth(); }
  void disableBluetooth() { _interfaceManager->disableBluetooth(); }
  virtual void notify(UIEventType t = UIEventType::none) = 0;
  virtual void loop() = 0;
};
