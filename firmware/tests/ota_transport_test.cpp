#include "../esp32-lvgl/ota_transport.h"

#include <cassert>

int main() {
  assert(usesHttpsBackend("https://relay.example"));
  assert(usesHttpsBackend("https://relay.example:443/api/firmware/latest.bin"));
  assert(!usesHttpsBackend("http://192.0.2.10:8787"));
  assert(!usesHttpsBackend("http://relay.example/https://relay.example"));
  assert(!usesHttpsBackend("https://"));
  assert(!usesHttpsBackend(""));
  assert(isNewerFirmwareVersion("2026.10.11.10", "2026.10.11.2"));
  assert(isNewerFirmwareVersion("2027.1.1.0", "2026.12.31.9"));
  assert(!isNewerFirmwareVersion("2026.10.11.1", "2026.10.11.2"));
  assert(!isNewerFirmwareVersion("2026.10.11.2", "2026.10.11.2"));
  assert(!isNewerFirmwareVersion("2026.10.11.2-preview", "2026.10.11.2"));
  assert(!isNewerFirmwareVersion("2026.10.11", "2026.10.11.2"));
  assert(!isNewerFirmwareVersion("2026.10.11.42949672960", "2026.10.11.2"));
}
