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

  // OTA transport: HTTPS always; plain http:// only with OTA_ALLOW_INSECURE_HTTP.
  assert(otaTransportAllowed("https://relay.example", false));
  assert(!otaTransportAllowed("http://192.0.2.10:8787", false));
  assert(otaTransportAllowed("http://192.0.2.10:8787", true));
  assert(!otaTransportAllowed("ftp://192.0.2.10", true));
  assert(!otaTransportAllowed("http://", true));
  assert(!otaTransportAllowed("", true));

  // Only the old Railway relay is replaced by the new one.
  assert(usesOldRelay(OLD_RELAY_URL));
  assert(usesOldRelay("https://ai-usage-display-production.up.railway.app/"));
  assert(!usesOldRelay("https://ai-usage-display-production.up.railway.app.example"));
  assert(!usesOldRelay(NEW_RELAY_URL));
  assert(!usesOldRelay("http://192.0.2.10:8787"));
  assert(!usesOldRelay(""));
  assert(usesHttpsBackend(NEW_RELAY_URL));

  // SHA-256 of "abc".
  const uint8_t abc[32] = {0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
                           0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
  const char* abcHex = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
  assert(isSha256Hex(abcHex));
  assert(sha256Matches(abc, abcHex));
  assert(sha256Matches(abc, "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"));
  assert(!sha256Matches(abc, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ae"));
  assert(!sha256Matches(abc, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015a"));
  assert(!sha256Matches(abc, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015adff"));
  assert(!sha256Matches(abc, "zz7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  assert(!isSha256Hex(""));
}
