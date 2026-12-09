#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>

inline bool usesHttpsBackend(const char* url) {
  constexpr char scheme[] = "https://";
  return std::strncmp(url, scheme, sizeof(scheme) - 1) == 0 && url[sizeof(scheme) - 1] != '\0';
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
