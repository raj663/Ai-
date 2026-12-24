#pragma once
// Stub retained for backward compatibility with REST + Voice Bridge pipeline.
namespace Cloud {
  static bool connected = false;
  static bool paused = false;
  static const char* lastError = "rest_bridge_active";
  static const char* lastCloseReason = "none";
}
