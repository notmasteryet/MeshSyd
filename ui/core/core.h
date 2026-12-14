#pragma once
// MeshSyd core (ui/core/*.cpp): helpers shared between its parts. Not for the views.
#include "meshsyd_ui.h"

bool unique_contact_by_hash(const uint8_t* h, uint8_t hsz, uint8_t out[6]);
void hop_name(const uint8_t* h, uint8_t hsz, char* buf, size_t n);
uint8_t trace_hsz(uint8_t hsz);
uint8_t trace_flags(uint8_t thsz);

// base64.hpp is header-only (non-inline); BaseChatMesh.cpp already compiles it, so just declare what we use
unsigned int decode_base64(const unsigned char input[], unsigned char output[]);
unsigned int decode_base64_length(const unsigned char input[]);
