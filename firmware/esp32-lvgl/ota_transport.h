#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>

inline bool usesHttpsBackend(const char* url) {
  constexpr char scheme[] = "https://";
  return std::strncmp(url, scheme, sizeof(scheme) - 1) == 0 && url[sizeof(scheme) - 1] != '\0';
}

// The relay moved from Railway to the owner's own server on 2027-01-02. A board that still holds the
// old address (NVS) changes to the new one by itself, see moveToNewRelay().
constexpr char OLD_RELAY_URL[] = "https://ai-usage-display-production.up.railway.app";
constexpr char NEW_RELAY_URL[] = "https://board.bookchaowalit.com";

inline bool usesOldRelay(const char* url) {
  constexpr size_t length = sizeof(OLD_RELAY_URL) - 1;
  return std::strncmp(url, OLD_RELAY_URL, length) == 0 && (url[length] == '\0' || url[length] == '/');
}

// OTA needs an HTTPS backend: the manifest's SHA-256 is only as trustworthy as the channel it came
// over. Plain http:// is refused unless the image was built with OTA_ALLOW_INSECURE_HTTP=1
// (LAN development only: anyone on the network could then serve their own image).
inline bool otaTransportAllowed(const char* url, bool allowInsecureHttp) {
  if (usesHttpsBackend(url)) return true;
  constexpr char scheme[] = "http://";
  return allowInsecureHttp && std::strncmp(url, scheme, sizeof(scheme) - 1) == 0 && url[sizeof(scheme) - 1] != '\0';
}

inline int hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Exactly 64 hex digits (a SHA-256 as the manifest publishes it).
inline bool isSha256Hex(const char* text) {
  for (int i = 0; i < 64; ++i) {
    if (hexNibble(text[i]) < 0) return false;
  }
  return text[64] == '\0';
}

// True when the 32-byte digest equals the manifest's hex SHA-256 (either case).
inline bool sha256Matches(const uint8_t (&digest)[32], const char* hex) {
  if (!isSha256Hex(hex)) return false;
  uint8_t diff = 0;
  for (int i = 0; i < 32; ++i) {
    diff |= static_cast<uint8_t>(digest[i] ^ ((hexNibble(hex[2 * i]) << 4) | hexNibble(hex[2 * i + 1])));
  }
  return diff == 0;
}

inline bool parseFirmwareVersion(const char* text, uint32_t (&parts)[4]) {
  for (int i = 0; i < 4; ++i) {
    if (*text < '0' || *text > '9') return false;
    char* end = nullptr;
    errno = 0;
    const auto value = std::strtoul(text, &end, 10);
    if (errno == ERANGE || value > UINT32_MAX || *end != (i == 3 ? '\0' : '.')) return false;
    parts[i] = static_cast<uint32_t>(value);
    text = end + 1;
  }
  return true;
}

inline bool isNewerFirmwareVersion(const char* offered, const char* installed) {
  uint32_t candidate[4], current[4];
  if (!parseFirmwareVersion(offered, candidate) || !parseFirmwareVersion(installed, current)) return false;
  for (int i = 0; i < 4; ++i) {
    if (candidate[i] != current[i]) return candidate[i] > current[i];
  }
  return false;
}
