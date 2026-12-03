// Host: filled from the node's SELF_INFO at connect.
#pragma once
#include <stdint.h>
struct NodePrefs {
  float freq = 0, bw = 0;
  uint8_t sf = 0, cr = 0;
  int8_t tx_power_dbm = 0;
  char node_name[32] = "";
};
