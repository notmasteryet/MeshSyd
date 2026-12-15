// Events the MeshSyd UI gets from its companion MyMesh (companion/) beyond MeshCore's MeshEventListener.
// Firmware: companion/MyMesh calls them (setUiEvents); the host app has the same ones in MyMesh::Listener.
#pragma once
#include <MeshCore.h>
#include <helpers/ContactInfo.h>

class MeshSydEvents {
public:
  virtual void onLoginResult(const ContactInfo& contact, bool ok, uint8_t permissions) { }   // uiSendLogin()
  virtual void onStatusResult(const ContactInfo& contact, const uint8_t* data, uint8_t len) { }   // uiSendStatusReq()
  virtual void onEchoHeard(uint32_t ui_tag, uint8_t count) { }        // our packet re-sent by a repeater
  virtual void onEchoPacket(uint32_t ui_tag, const mesh::Packet* pkt) { }   // ...and that repeat itself (path, SNR)
  virtual void onPathUpdated(const ContactInfo& contact) { }          // a returned path set the contact's route
  virtual void onRxPacket(const mesh::Packet* pkt) { }                // every packet received (radio stats current)
  // A room server's post (TXT_TYPE_SIGNED_PLAIN) and who wrote it (key prefix). Comes before the same message's
  // MeshEventListener::onMessageRecv, which therefore skips these.
  virtual void onRoomPost(mesh::Packet* pkt, const ContactInfo& room, const uint8_t* author_prefix4, uint32_t sender_timestamp,
                          const char* text) { }
  // The app (MeshSyd on a computer/phone, CMD_MESHSYD_READ) read a conversation: kind 0 contact (id6 = key
  // prefix), 1 channel (id6[0] = index)
  virtual void onConvRead(uint8_t kind, const uint8_t* id6) { }
  virtual ~MeshSydEvents() { }
};
