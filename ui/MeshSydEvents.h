// Events the MeshSyd UI gets from its companion MyMesh (companion/) beyond MeshCore's MeshEventListener.
// Firmware: companion/MyMesh calls them (setUiEvents); the host app has the same ones in MyMesh::Listener.
#pragma once
#include <MeshCore.h>
#include <helpers/ContactInfo.h>
#include <helpers/ChannelDetails.h>
#include "FeedPkt.h"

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
  // The app is sending a text message (CMD_SEND_TXT_MSG plain / CMD_SEND_CHANNEL_TXT_MSG), just before it goes out:
  // kind 0 DM (id = the contact's key), 1 channel (id[0] = index); ts = the message's timestamp; attempt > 0 = the
  // app's retry of the same DM. Returns a tag to track its repeats (0 = none). Then the result: sent or not, and a
  // DM's expected ACK.
  virtual uint32_t onAppSend(uint8_t kind, const uint8_t* id, uint32_t ts, uint8_t attempt, const char* text) { return 0; }
  virtual void onAppSendResult(uint32_t ui_tag, bool ok, uint32_t expected_ack) { }
#ifdef MESHSYD_FEED   // the MQTT feed (companion/MyMeshFeed.cpp), as MyMesh::Listener's on the host
  virtual void onFeedChannel(ChannelDetails& cd, const char* text, const FeedPkt* pkt) { }   // a channel message an observer heard
  virtual void onFeedEcho(uint32_t ui_tag, const FeedPkt* pkt) { }      // our DM (tag of uiTrackNextTx)
  virtual void onFeedAck(uint32_t ack_crc, const FeedPkt* pkt) { }      // an ACK
  virtual void onFeedDm(uint8_t src_hash, const FeedPkt* pkt) { }       // a DM to us
  virtual void onFeedHeard(const char* origin, const uint8_t* okey, uint8_t path_len, const uint8_t* path,
                           const uint8_t* advert_key, int8_t snr4, int8_t rssi, bool sig) { }   // every packet
  virtual void onTraceObserved(uint32_t tag, uint8_t flags, const uint8_t* hashes, uint8_t hashes_len,
                               const int8_t* snrs, uint8_t reached, const char* origin) { }
#endif
  virtual ~MeshSydEvents() { }
};
