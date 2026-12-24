#pragma once
#include <stddef.h>

// Compatibility stub: Live WebSocket is bypassed in favor of REST + Voice Bridge.
namespace Cloud {
  inline bool connected = false;
  inline bool paused = false;
  inline const char* lastError = "rest_bridge_active";
  inline const char* lastCloseReason = "none";

  inline bool allowed(bool manual = false) { (void)manual; return false; }
  inline void idlePoll() {}
  inline bool question(bool manual = false) { (void)manual; return false; }
  inline void closeSession() {}
  inline bool sendPcmChunk(const void*, size_t) { return false; }
}
