#pragma once

#include <cstring>

inline bool usesHttpsBackend(const char* url) {
  constexpr char scheme[] = "https://";
  return std::strncmp(url, scheme, sizeof(scheme) - 1) == 0 && url[sizeof(scheme) - 1] != '\0';
}
