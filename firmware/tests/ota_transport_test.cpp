#include "../esp32-lvgl/ota_transport.h"

#include <cassert>

int main() {
  assert(usesHttpsBackend("https://relay.example"));
  assert(usesHttpsBackend("https://relay.example:443/api/firmware/latest.bin"));
  assert(!usesHttpsBackend("http://192.0.2.10:8787"));
  assert(!usesHttpsBackend("http://relay.example/https://relay.example"));
  assert(!usesHttpsBackend("https://"));
  assert(!usesHttpsBackend(""));
}
