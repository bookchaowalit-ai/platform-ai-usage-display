/**
 * AI Usage Display — ESP32-2432S028 (ILI9341 320x240 + XPT2046)
 *
 * Pulls aggregated usage JSON from the local backend only.
 * NEVER store provider API keys on the device.
 *
 * Libraries (Arduino Library Manager):
 *   - TFT_eSPI (configure User_Setup.h from this folder)
 *   - XPT2046_Touchscreen
 *   - lvgl (v8.x recommended)
 *   - ArduinoJson
 *   - WiFi (built-in ESP32)
 *   - HTTPClient (built-in ESP32)
 *
 * Board: ESP32 Dev Module
 */

#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include <Update.h>
#include <mbedtls/sha256.h>
#include "ota_transport.h"
#include "root_ca.h"
#include "version.h"
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <ArduinoJson.h>

// Optional LVGL — if missing at compile time, a TFT_eSPI fallback UI is used.
#if __has_include(<lvgl.h>)
#include <lvgl.h>
#define USE_LVGL 1
#else
#define USE_LVGL 0
#endif

#if __has_include("secrets.h")
#include "secrets.h"
#else
#warning "secrets.h missing — copy secrets.h.example to secrets.h"
#define WIFI_SSID "changeme"
#define WIFI_PASSWORD "changeme"
#define BACKEND_BASE_URL "http://192.168.1.50:8787"
#define DEVICE_TOKEN "changeme"
#endif

#if __has_include("config.h")
#include "config.h"
#else
// Defaults when config.h is not present (copy config.h.example → config.h)
#define USAGE_REFRESH_MS          60000UL
#define HTTP_TIMEOUT_MS           12000
#define SCREEN_WIDTH              320
#define SCREEN_HEIGHT             240
#define LVGL_TICK_PERIOD_MS       5
#define DEBUG_SERIAL              0
#define TOUCH_MAP_X1              200
#define TOUCH_MAP_X2              3700
#define TOUCH_MAP_Y1              240
#define TOUCH_MAP_Y2              3800
#define TOUCH_SWAP_XY             0
#define TOUCH_INVERT_X            0
#define TOUCH_INVERT_Y            0
#define TIMEZONE_OFFSET_MINUTES   420
#endif

// 1 lets a LAN development build take OTA images over plain http:// (no TLS, so anyone on the
// network could serve one). Release builds keep 0: OTA only from an HTTPS backend.
#ifndef OTA_ALLOW_INSECURE_HTTP
#define OTA_ALLOW_INSECURE_HTTP   0
#endif

#ifndef TIMEZONE_OFFSET_MINUTES
#define TIMEZONE_OFFSET_MINUTES   420
#endif

#ifndef WEEKLY_RESET_WARNING_DAYS
#define WEEKLY_RESET_WARNING_DAYS 1
#endif

#ifndef WEEKLY_RESET_NOTICE_DAYS
#define WEEKLY_RESET_NOTICE_DAYS   3
#endif

// ---- Pins (project spec) ----
// TFT: MISO 12, MOSI 13, SCLK 14, CS 15, DC 2, RST -1, BL 21  (User_Setup.h)
// Touch: CLK 25, CS 33, MOSI 32, MISO 39, IRQ 36
static const int TOUCH_CLK = 25;
static const int TOUCH_CS = 33;
static const int TOUCH_MOSI = 32;
static const int TOUCH_MISO = 39;
static const int TOUCH_IRQ = 36;

TFT_eSPI tft = TFT_eSPI();
// Keep touch on a separate hardware bus. The TFT uses the default SPI bus
// on GPIO 12/13/14; remapping that same bus to GPIO 25/32/39 breaks the LCD.
SPIClass touchSpi = SPIClass(HSPI);
XPT2046_Touchscreen touch(TOUCH_CS, TOUCH_IRQ);

struct ProviderCard {
  const char *title;
  const char *provider_key;
  const char *quota_limit_prefix;
  int requests;
  long input_tokens;
  long output_tokens;
  long total_tokens;
  float cost_usd;
  char status[16];
  char updated_at[32];
  bool has_data;
  float five_hour_remaining_percent;
  char five_hour_resets_at[32];
  bool has_five_hour;
  float weekly_remaining_percent;
  char weekly_resets_at[32];
  bool has_weekly;
  char quota_status[16];
  char plan[20];
  bool has_quota;
};

static const int PROVIDER_COUNT = 4;
static const char CODEX_MAIN_LIMIT_PREFIX[] = "codex.";
// Antigravity reports two pools under "gemini": the Gemini card reads "gemini." windows,
// and the separate "Claude and GPT" pool ("claude.") shows on the card's bottom line.
static const char GEMINI_MAIN_LIMIT_PREFIX[] = "gemini.";
static const char AGY_CLAUDE_PREFIX[] = "claude.";
bool g_agy_claude_has = false;
float g_agy_claude_remaining = 0.0f;
ProviderCard cards[PROVIDER_COUNT] = {
  {"CLAUDE", "claude", "", 0, 0, 0, 0, 0.0f, "---", "-", false, 0.0f, "-", false, 0.0f, "-", false, "unavailable", "-", false},
  {"CODEX", "codex", CODEX_MAIN_LIMIT_PREFIX, 0, 0, 0, 0, 0.0f, "---", "-", false, 0.0f, "-", false, 0.0f, "-", false, "unavailable", "-", false},
  {"GROK", "grok", "", 0, 0, 0, 0, 0.0f, "---", "-", false, 0.0f, "-", false, 0.0f, "-", false, "unavailable", "-", false},
  {"GEMINI", "gemini", GEMINI_MAIN_LIMIT_PREFIX, 0, 0, 0, 0, 0.0f, "---", "-", false, 0.0f, "-", false, 0.0f, "-", false, "unavailable", "-", false},
};

bool g_online = false;
bool g_wifi_ok = false;
unsigned long g_last_fetch_ms = 0;
int64_t g_server_now_epoch = 0;
char g_last_error[64] = "";
// Server time anchor: the clock runs from the backend's generated_at, so the
// display needs no NTP server.
unsigned long g_server_epoch_at_ms = 0;
int g_relay_age_seconds = -1;

// Backend "insights": which AI to use next, the next quota reset and up to
// two host signals (for example the nightly backup).
struct UseNextEntry {
  char provider[12];
  float remaining;
  float hours;
};
static const int USE_NEXT_MAX = 3;
UseNextEntry g_use_next[USE_NEXT_MAX];
int g_use_next_count = 0;

struct DisplaySignal {
  char label[10];
  char value[10];
  char level[8];
};
static const int SIGNAL_MAX = 2;
DisplaySignal g_signals[SIGNAL_MAX];
int g_signal_count = 0;

// Pay-per-use API budgets (insights.api_budget and insights.claude_api_budget).
// Without either the Today tile stays.
struct ApiBudget {
  bool present;
  float budget;
  float spent;
  float remaining;
  float today;
  char expires_at[32];
  char status[10];
};
ApiBudget g_api_budget = {false, 0.0f, 0.0f, 0.0f, 0.0f, "", ""};
ApiBudget g_claude_budget = {false, 0.0f, 0.0f, 0.0f, 0.0f, "", ""};

char g_next_reset_provider[12] = "";
char g_next_reset_window[8] = "";
char g_next_reset_at[32] = "";

// ---------- helpers ----------
static bool isLeapYear(int year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int daysInMonth(int year, int month) {
  static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month == 2 && isLeapYear(year)) return 29;
  if (month < 1 || month > 12) return 31;
  return days[month - 1];
}

static void formatResetLocal(
  const char *iso,
  char *dateOut,
  size_t dateLen,
  char *timeOut,
  size_t timeLen
) {
  int year = 0, month = 0, day = 0, hour = 0, minute = 0;
  if (!iso || sscanf(iso, "%d-%d-%dT%d:%d", &year, &month, &day, &hour, &minute) != 5) {
    snprintf(dateOut, dateLen, "--/--");
    snprintf(timeOut, timeLen, "--:--");
    return;
  }

  int localMinutes = hour * 60 + minute + TIMEZONE_OFFSET_MINUTES;
  while (localMinutes >= 1440) {
    localMinutes -= 1440;
    day++;
    if (day > daysInMonth(year, month)) {
      day = 1;
      month++;
      if (month > 12) {
        month = 1;
        year++;
      }
    }
  }
  while (localMinutes < 0) {
    localMinutes += 1440;
    day--;
    if (day < 1) {
      month--;
      if (month < 1) {
        month = 12;
        year--;
      }
      day = daysInMonth(year, month);
    }
  }

  snprintf(dateOut, dateLen, "%02d/%02d", day, month);
  snprintf(timeOut, timeLen, "%02d:%02d", localMinutes / 60, localMinutes % 60);
}

// Parse the backend's UTC ISO timestamp without depending on the ESP32 local
// timezone or NTP state. This lets the display compare reset dates reliably.
static int64_t daysFromCivil(int year, unsigned month, unsigned day) {
  year -= month <= 2;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yearOfEra = static_cast<unsigned>(year - era * 400);
  const unsigned monthPrime = static_cast<unsigned>(
    static_cast<int>(month) + (month > 2 ? -3 : 9)
  );
  const unsigned dayOfYear = (153 * monthPrime + 2) / 5 + day - 1;
  const unsigned dayOfEra =
    yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
  return static_cast<int64_t>(era) * 146097 +
    static_cast<int64_t>(dayOfEra) - 719468;
}

static bool parseIsoUtcEpoch(const char *iso, int64_t &epochOut) {
  int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
  const int fields = sscanf(
    iso ? iso : "",
    "%d-%d-%dT%d:%d:%d",
    &year,
    &month,
    &day,
    &hour,
    &minute,
    &second
  );
  if (fields < 5 ||
      month < 1 || month > 12 ||
      day < 1 || day > daysInMonth(year, month) ||
      hour < 0 || hour > 23 ||
      minute < 0 || minute > 59 ||
      second < 0 || second > 59) {
    return false;
  }
  epochOut = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) *
    86400 + hour * 3600 + minute * 60 + second;
  return true;
}

static uint16_t weeklyResetTextColor(const char *iso) {
  if (g_server_now_epoch <= 0) return TFT_LIGHTGREY;
  int64_t resetEpoch = 0;
  if (!parseIsoUtcEpoch(iso, resetEpoch)) return TFT_LIGHTGREY;

  const int64_t secondsUntilReset = resetEpoch - g_server_now_epoch;
  const int daysUntilReset = secondsUntilReset <= 0
    ? 0
    : static_cast<int>((secondsUntilReset + 86399) / 86400);
  if (daysUntilReset <= WEEKLY_RESET_WARNING_DAYS) return TFT_RED;
  if (daysUntilReset <= WEEKLY_RESET_NOTICE_DAYS) return TFT_ORANGE;
  return TFT_LIGHTGREY;
}

#ifndef OTA_CHECK_MS
#define OTA_CHECK_MS              3600000UL  // check for new firmware hourly
#endif

// ---------- device config (NVS) ----------
// secrets.h values are written to NVS on the first USB flash. OTA images are
// built with empty secrets, so they keep using what NVS already holds.
String g_wifi_ssid;
String g_wifi_password;
String g_backend_url;
String g_device_token;

static bool usableSecret(const char *value) {
  return value && value[0] && strcmp(value, "changeme") != 0;
}

static void storeIfChanged(Preferences &prefs, const char *key, const char *value) {
  if (usableSecret(value) && prefs.getString(key, "") != value) {
    prefs.putString(key, value);
  }
}

static void loadDeviceConfig() {
  Preferences prefs;
  prefs.begin("aiusage", false);
  if (usableSecret(WIFI_SSID)) {
    storeIfChanged(prefs, "ssid", WIFI_SSID);
    storeIfChanged(prefs, "pass", WIFI_PASSWORD);
  }
  storeIfChanged(prefs, "url", BACKEND_BASE_URL);
  storeIfChanged(prefs, "token", DEVICE_TOKEN);
  g_wifi_ssid = prefs.getString("ssid", "");
  g_wifi_password = prefs.getString("pass", "");
  g_backend_url = prefs.getString("url", "");
  g_device_token = prefs.getString("token", "");
  prefs.end();
}

static void copyText(char *out, size_t len, const char *value) {
  strncpy(out, value ? value : "", len - 1);
  out[len - 1] = '\0';
}

static void parseApiBudget(JsonObject api, ApiBudget &b) {
  b.present = !api.isNull();
  if (!b.present) return;
  b.budget = api["budget_usd"] | 0.0f;
  b.spent = api["spent_usd"] | 0.0f;
  b.remaining = api["remaining_usd"] | 0.0f;
  b.today = api["today_usd"] | 0.0f;
  copyText(b.expires_at, sizeof(b.expires_at), api["expires_at"] | "");
  copyText(b.status, sizeof(b.status), api["status"] | "ok");
}

static void parseInsights(JsonObject insights) {
  g_use_next_count = 0;
  g_signal_count = 0;
  g_next_reset_provider[0] = '\0';
  g_next_reset_window[0] = '\0';
  g_next_reset_at[0] = '\0';
  g_api_budget.present = false;
  g_claude_budget.present = false;
  if (insights.isNull()) return;

  for (JsonObject e : insights["use_next"].as<JsonArray>()) {
    if (g_use_next_count >= USE_NEXT_MAX) break;
    UseNextEntry &u = g_use_next[g_use_next_count++];
    copyText(u.provider, sizeof(u.provider), e["provider"] | "");
    u.remaining = e["remaining_percent"] | 0.0f;
    u.hours = e["hours_to_reset"].isNull() ? -1.0f : e["hours_to_reset"].as<float>();
  }

  JsonObject next = insights["next_reset"].as<JsonObject>();
  if (!next.isNull()) {
    copyText(g_next_reset_provider, sizeof(g_next_reset_provider), next["provider"] | "");
    copyText(g_next_reset_window, sizeof(g_next_reset_window), next["window"] | "");
    copyText(g_next_reset_at, sizeof(g_next_reset_at), next["resets_at"] | "");
  }

  parseApiBudget(insights["api_budget"].as<JsonObject>(), g_api_budget);
  parseApiBudget(insights["claude_api_budget"].as<JsonObject>(), g_claude_budget);

  for (JsonObject sig : insights["signals"].as<JsonArray>()) {
    if (g_signal_count >= SIGNAL_MAX) break;
    DisplaySignal &d = g_signals[g_signal_count++];
    copyText(d.label, sizeof(d.label), sig["label"] | "");
    copyText(d.value, sizeof(d.value), sig["value"] | "");
    copyText(d.level, sizeof(d.level), sig["level"] | "ok");
  }
}

// ---------- networking ----------
static bool ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) {
    g_wifi_ok = true;
#if DEBUG_SERIAL
    Serial.print("WiFi already connected IP=");
    Serial.println(WiFi.localIP());
#endif
    return true;
  }
#if DEBUG_SERIAL
  Serial.println("WiFi connecting...");
#endif
  WiFi.mode(WIFI_STA);
  WiFi.begin(g_wifi_ssid.c_str(), g_wifi_password.c_str());
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
    delay(250);
  }
  g_wifi_ok = WiFi.status() == WL_CONNECTED;
#if DEBUG_SERIAL
  if (g_wifi_ok) {
    Serial.print("WiFi connected IP=");
    Serial.println(WiFi.localIP());
  } else {
    Serial.print("WiFi failed status=");
    Serial.println(static_cast<int>(WiFi.status()));
  }
#endif
  return g_wifi_ok;
}

static void drawUi();

// HTTPS (hosted relay) verifies the server against the bundled public roots
// (root_ca.h); plain http:// stays available for a LAN backend.
static void beginRequest(HTTPClient &http, WiFiClientSecure &tls, const String &url) {
  if (usesHttpsBackend(url.c_str())) {
    tls.setCACert(ROOT_CA_BUNDLE);
    tls.setTimeout(HTTP_TIMEOUT_MS / 1000);
    http.begin(tls, url);
  } else {
    http.begin(url);
  }
}

// Pull-based OTA: only from an HTTPS backend (see OTA_ALLOW_INSECURE_HTTP), only a version newer
// than FW_VERSION, and only an image whose SHA-256 matches the one the manifest published over that
// same HTTPS connection. Update.end() also checks the MD5, and the old image keeps running unless
// the new one is fully written and verified. The image itself is not signed: whoever controls the
// backend (or its publish token) can still ship firmware; see firmware/esp32-lvgl/README.md.
static void checkFirmwareUpdate() {
  if (!g_wifi_ok || !otaTransportAllowed(g_backend_url.c_str(), OTA_ALLOW_INSECURE_HTTP)) return;

  String version;
  String md5;
  String sha256;
  int expectedSize = 0;
  {
    HTTPClient http;
    WiFiClientSecure tls;
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    beginRequest(http, tls, g_backend_url + "/api/firmware/manifest");
    http.addHeader("Authorization", String("Bearer ") + g_device_token);
    int code = http.GET();
    if (code != 200) {
      http.end();
      return;
    }
    DynamicJsonDocument manifest(1024);
    DeserializationError err = deserializeJson(manifest, http.getString());
    http.end();
    if (err) return;
    version = String(manifest["version"] | "");
    md5 = String(manifest["md5"] | "");
    sha256 = String(manifest["sha256"] | "");
    expectedSize = manifest["size"] | 0;
  }
  if (!isNewerFirmwareVersion(version.c_str(), FW_VERSION) || md5.length() != 32 || !isSha256Hex(sha256.c_str())
      || expectedSize <= 0) {
    return;
  }

#if DEBUG_SERIAL
  Serial.printf("OTA %s -> %s (%d bytes)\n", FW_VERSION, version.c_str(), expectedSize);
#endif
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("Updating firmware...", 10, 100, 2);
  tft.drawString(version, 10, 125, 2);

  HTTPClient http;
  WiFiClientSecure tls;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  beginRequest(http, tls, g_backend_url + "/api/firmware/latest.bin");
  http.addHeader("Authorization", String("Bearer ") + g_device_token);
  int code = http.GET();
  if (code != 200 || http.getSize() != expectedSize || !Update.begin(expectedSize)) {
    http.end();
    drawUi();
    return;
  }
  Update.setMD5(md5.c_str());
  // Hash while writing; the image is committed only if the SHA-256 matches the manifest.
  auto *stream = http.getStreamPtr();
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  static uint8_t chunk[1024];
  size_t written = 0;
  bool streamed = true;
  unsigned long lastData = millis();
  while (written < (size_t)expectedSize) {
    size_t available = stream->available();
    if (available == 0) {
      if (!http.connected() || millis() - lastData > HTTP_TIMEOUT_MS) {
        streamed = false;
        break;
      }
      delay(1);
      continue;
    }
    size_t want = (size_t)expectedSize - written;
    if (want > available) want = available;
    if (want > sizeof(chunk)) want = sizeof(chunk);
    size_t got = stream->readBytes(chunk, want);
    if (got == 0 || Update.write(chunk, got) != got) {
      streamed = false;
      break;
    }
    mbedtls_sha256_update(&sha, chunk, got);
    written += got;
    lastData = millis();
  }
  uint8_t digest[32];
  mbedtls_sha256_finish(&sha, digest);
  mbedtls_sha256_free(&sha);
  http.end();
  if (!streamed || written != (size_t)expectedSize || !sha256Matches(digest, sha256.c_str()) || !Update.end(true)) {
    Update.abort();
#if DEBUG_SERIAL
    Serial.printf("OTA failed: %s\n", Update.errorString());
#endif
    drawUi();
    return;
  }
  tft.drawString("Restarting...", 10, 150, 2);
  delay(500);
  ESP.restart();
}

// Changes the stored address only after the new relay accepted this board's token and sent a whole usage
// document, so a wrong name, certificate, token or page leaves the board where it was. Tried again
// before every fetch.
static void moveToNewRelay() {
  if (!usesOldRelay(g_backend_url.c_str())) return;
  WiFiClientSecure tls;  // before http, which still uses it while it is cleaned up
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  beginRequest(http, tls, String(NEW_RELAY_URL) + "/api/ai-usage?window=today");
  http.addHeader("Authorization", String("Bearer ") + g_device_token);
  const int code = http.GET();
  const String payload = code == 200 ? http.getString() : String();
  http.end();
  if (code != 200) return;
  DynamicJsonDocument doc(16384);  // as in fetchUsage()
  if (deserializeJson(doc, payload) || doc.overflowed()) return;
  bool known = false;  // at least one card of this screen, with its status
  for (JsonObject p : doc["providers"].as<JsonArray>()) {
    const char *name = p["provider"] | "";
    for (int i = 0; i < PROVIDER_COUNT; i++) {
      known = known || (strcmp(name, cards[i].provider_key) == 0 && p["status"].is<const char *>());
    }
  }
  if (!known) return;
  Preferences prefs;
  prefs.begin("aiusage", false);
  if (prefs.putString("url", NEW_RELAY_URL) > 0) g_backend_url = NEW_RELAY_URL;
  prefs.end();
}

static bool fetchUsage() {
  if (!ensureWifi()) {
    g_online = false;
    snprintf(g_last_error, sizeof(g_last_error), "WiFi down");
#if DEBUG_SERIAL
    Serial.println("Usage fetch skipped: WiFi down");
#endif
    return false;
  }
  moveToNewRelay();

  HTTPClient http;
  String url = g_backend_url + "/api/ai-usage?window=today";
#if DEBUG_SERIAL
  Serial.print("Usage GET ");
  Serial.println(url);
#endif
  http.setTimeout(HTTP_TIMEOUT_MS);
  WiFiClientSecure tls;
  beginRequest(http, tls, url);
  http.addHeader("Authorization", String("Bearer ") + g_device_token);
  http.addHeader("Accept", "application/json");

  int code = http.GET();
  if (code != 200) {
    g_online = false;
    snprintf(g_last_error, sizeof(g_last_error), "HTTP %d", code);
#if DEBUG_SERIAL
    Serial.print("Usage HTTP status=");
    Serial.println(code);
#endif
    http.end();
    return false;
  }

  String payload = http.getString();
  http.end();

#if DEBUG_SERIAL
  Serial.println(payload);
#endif

  // Five providers plus quota windows can exceed 4 KB. Keep the document on
  // heap so the network task stack remains safe.
  DynamicJsonDocument doc(16384);
  DeserializationError err = deserializeJson(doc, payload);
  if (err || doc.overflowed()) {
    g_online = false;
    snprintf(g_last_error, sizeof(g_last_error), "JSON err");
    return false;
  }

  int64_t generatedEpoch = 0;
  const char *generatedAt = doc["generated_at"] | "";
  if (parseIsoUtcEpoch(generatedAt, generatedEpoch)) {
    g_server_now_epoch = generatedEpoch;
    g_server_epoch_at_ms = millis();
  }
  g_relay_age_seconds = doc["relay"]["age_seconds"] | -1;

  JsonArray providers = doc["providers"].as<JsonArray>();
  if (providers.isNull()) {
    g_online = false;
    snprintf(g_last_error, sizeof(g_last_error), "no providers");
    return false;
  }

  for (JsonObject p : providers) {
    const char *name = p["provider"] | "";
    for (int i = 0; i < PROVIDER_COUNT; i++) {
      if (strcmp(name, cards[i].provider_key) == 0) {
        cards[i].requests = p["requests"] | 0;
        cards[i].input_tokens = p["input_tokens"] | 0;
        cards[i].output_tokens = p["output_tokens"] | 0;
        cards[i].total_tokens = p["total_tokens"] | 0;
        cards[i].cost_usd = p["cost_usd"] | 0.0f;
        const char *st = p["status"] | "unknown";
        strncpy(cards[i].status, st, sizeof(cards[i].status) - 1);
        cards[i].status[sizeof(cards[i].status) - 1] = '\0';
        const char *upd = p["updated_at"] | "-";
        strncpy(cards[i].updated_at, upd, sizeof(cards[i].updated_at) - 1);
        cards[i].updated_at[sizeof(cards[i].updated_at) - 1] = '\0';
        cards[i].has_data = strcmp(st, "no_data") != 0;

        JsonObject quota = p["quota"].as<JsonObject>();
        cards[i].has_quota = false;
        if (strcmp(cards[i].provider_key, "gemini") == 0) g_agy_claude_has = false;
        cards[i].has_five_hour = false;
        cards[i].has_weekly = false;
        cards[i].five_hour_remaining_percent = 0.0f;
        cards[i].weekly_remaining_percent = 0.0f;
        strncpy(cards[i].five_hour_resets_at, "-", sizeof(cards[i].five_hour_resets_at) - 1);
        cards[i].five_hour_resets_at[sizeof(cards[i].five_hour_resets_at) - 1] = '\0';
        strncpy(cards[i].weekly_resets_at, "-", sizeof(cards[i].weekly_resets_at) - 1);
        cards[i].weekly_resets_at[sizeof(cards[i].weekly_resets_at) - 1] = '\0';
        strncpy(cards[i].quota_status, "unavailable", sizeof(cards[i].quota_status) - 1);
        cards[i].quota_status[sizeof(cards[i].quota_status) - 1] = '\0';
        strncpy(cards[i].plan, "-", sizeof(cards[i].plan) - 1);
        cards[i].plan[sizeof(cards[i].plan) - 1] = '\0';
        if (!quota.isNull()) {
          const char *quotaStatus = quota["status"] | "unavailable";
          strncpy(cards[i].quota_status, quotaStatus, sizeof(cards[i].quota_status) - 1);
          cards[i].quota_status[sizeof(cards[i].quota_status) - 1] = '\0';

          const char *plan = quota["plan"] | "-";
          strncpy(cards[i].plan, plan, sizeof(cards[i].plan) - 1);
          cards[i].plan[sizeof(cards[i].plan) - 1] = '\0';

          if (strcmp(quotaStatus, "ok") == 0 || strcmp(quotaStatus, "stale") == 0) {
            JsonArray windows = quota["windows"].as<JsonArray>();
            for (JsonObject window : windows) {
              if (window["remaining_percent"].isNull()) continue;
              const char *windowId = window["id"] | "";
              if (strcmp(cards[i].provider_key, "gemini") == 0 &&
                  strncmp(windowId, AGY_CLAUDE_PREFIX, strlen(AGY_CLAUDE_PREFIX)) == 0) {
                // The tightest Claude-pool window is the one that limits it.
                const float left = window["remaining_percent"].as<float>();
                if (!g_agy_claude_has || left < g_agy_claude_remaining) g_agy_claude_remaining = left;
                g_agy_claude_has = true;
                continue;
              }
              const char *limitPrefix = cards[i].quota_limit_prefix;
              if (limitPrefix[0] != '\0' &&
                  strncmp(windowId, limitPrefix, strlen(limitPrefix)) != 0) {
                continue;
              }
              const float remaining = window["remaining_percent"].as<float>();
              const int duration = window["duration_minutes"] | 0;
              const char *label = window["label"] | "";
              const char *reset = window["resets_at"] | "-";

              const bool isFiveHour = duration == 300 || strcmp(label, "5h") == 0;
              const bool isWeekly = duration >= 10080 || strcmp(label, "week") == 0;

              if (isFiveHour &&
                  (!cards[i].has_five_hour ||
                   remaining < cards[i].five_hour_remaining_percent)) {
                cards[i].five_hour_remaining_percent = remaining;
                strncpy(
                  cards[i].five_hour_resets_at,
                  reset,
                  sizeof(cards[i].five_hour_resets_at) - 1
                );
                cards[i].five_hour_resets_at[sizeof(cards[i].five_hour_resets_at) - 1] = '\0';
                cards[i].has_five_hour = true;
              }

              if (isWeekly &&
                  (!cards[i].has_weekly ||
                   remaining < cards[i].weekly_remaining_percent)) {
                cards[i].weekly_remaining_percent = remaining;
                strncpy(
                  cards[i].weekly_resets_at,
                  reset,
                  sizeof(cards[i].weekly_resets_at) - 1
                );
                cards[i].weekly_resets_at[sizeof(cards[i].weekly_resets_at) - 1] = '\0';
                cards[i].has_weekly = true;
              }
            }
            cards[i].has_quota = cards[i].has_five_hour || cards[i].has_weekly;
          }
        }
#if DEBUG_SERIAL
        Serial.printf(
          "Quota %s/%s: 5h=%s %.0f%% reset=%s week=%s %.0f%% reset=%s\n",
          cards[i].provider_key,
          cards[i].quota_limit_prefix[0] ? cards[i].quota_limit_prefix : "all",
          cards[i].has_five_hour ? "yes" : "no",
          cards[i].five_hour_remaining_percent,
          cards[i].has_five_hour ? cards[i].five_hour_resets_at : "-",
          cards[i].has_weekly ? "yes" : "no",
          cards[i].weekly_remaining_percent,
          cards[i].has_weekly ? cards[i].weekly_resets_at : "-"
        );
#endif
      }
    }
  }

  parseInsights(doc["insights"].as<JsonObject>());

  g_online = true;
  g_last_error[0] = '\0';
  g_last_fetch_ms = millis();
  return true;
}

// ---------- TFT fallback UI (also used if LVGL not linked) ----------
static const uint16_t UI_PANEL = 0x10A3;
static const uint16_t UI_FRAME = 0x2945;
static const uint16_t UI_MUTED = 0x9CD3;
static const uint16_t UI_GREEN = 0x5C8D;
static const int UI_INSET = 7;

static uint16_t remainingColor(float remaining) {
  if (remaining <= 10.0f) return TFT_RED;
  if (remaining <= 30.0f) return TFT_ORANGE;
  return UI_GREEN;
}

static void drawTilePanel(const char *title, int x, int y, int w, int h) {
  tft.fillRoundRect(x, y, w, h, 6, UI_PANEL);
  tft.drawRoundRect(x, y, w, h, 6, UI_FRAME);
  tft.drawFastHLine(x + UI_INSET, y + 21, w - 2 * UI_INSET, UI_FRAME);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(TFT_WHITE, UI_PANEL);
  tft.drawString(title, x + w / 2, y + 3, 2);
}

static void drawRemainingBar(bool available, float remaining, int x, int y, int w) {
  const int height = 3;
  if (!available) {
    // A dashed track distinguishes an unknown window from a known empty one.
    for (int offset = 0; offset < w; offset += 8) {
      const int dashWidth = w - offset < 4 ? w - offset : 4;
      tft.fillRect(x + offset, y, dashWidth, height, UI_FRAME);
    }
    return;
  }

  tft.fillRect(x, y, w, height, UI_FRAME);
  const float bounded = remaining < 0.0f ? 0.0f : (remaining > 100.0f ? 100.0f : remaining);
  const int filled = static_cast<int>(bounded * w / 100.0f + 0.5f);
  if (filled > 0) tft.fillRect(x, y, filled, height, remainingColor(remaining));
}

static void drawQuotaWindow(
  const char *label, bool available, float remaining, const char *resetsAt,
  uint16_t resetColor, int x, int y, int w
) {
  char line[24];
  char date[8];
  char time[8];
  formatResetLocal(available ? resetsAt : "-", date, sizeof(date), time, sizeof(time));

  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(UI_MUTED, UI_PANEL);
  tft.drawString(label, x + UI_INSET, y + 4, 1);
  tft.setTextDatum(TR_DATUM);
  tft.setTextColor(available ? TFT_WHITE : UI_MUTED, UI_PANEL);
  snprintf(line, sizeof(line), available ? "%.0f%%" : "--%%", remaining);
  tft.drawString(line, x + w - UI_INSET, y, 2);

  drawRemainingBar(available, remaining, x + UI_INSET, y + 17, w - 2 * UI_INSET);

  // Keep exact local reset dates and times beside their respective windows.
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(available ? resetColor : UI_MUTED, UI_PANEL);
  snprintf(line, sizeof(line), "R %s %s", date, time);
  tft.drawString(line, x + w / 2, y + 23, 1);
}

static const char *quotaStateLabel(const ProviderCard &c) {
  if (!c.has_quota) return "NO DATA";
  if (!g_online) return "OFFLINE";
  if (strcmp(c.quota_status, "stale") == 0) return "STALE";
  return "LIVE";
}

static void drawProviderTile(const ProviderCard &c, int x, int y, int w, int h) {
  drawTilePanel(c.title, x, y, w, h);
  drawQuotaWindow(
    "5H", c.has_five_hour, c.five_hour_remaining_percent, c.five_hour_resets_at,
    UI_MUTED, x, y + 23, w
  );
  // Frequent 5h resets stay neutral; the weekly reset keeps day-level alerts.
  drawQuotaWindow(
    "WK", c.has_weekly, c.weekly_remaining_percent, c.weekly_resets_at,
    weeklyResetTextColor(c.weekly_resets_at), x, y + 59, w
  );

  const uint16_t stateColor = !c.has_quota ? UI_MUTED :
    (!g_online || strcmp(c.quota_status, "stale") == 0 ? TFT_ORANGE : UI_GREEN);
  tft.setTextColor(stateColor, UI_PANEL);
  if (strcmp(c.provider_key, "gemini") == 0 && c.has_quota && g_agy_claude_has) {
    // Antigravity's Claude pool, separate from the Gemini quota above.
    char line[24];
    snprintf(line, sizeof(line), "AGY CLAUDE %.0f%%", g_agy_claude_remaining);
    const bool live = g_online && strcmp(c.quota_status, "stale") != 0;
    tft.setTextColor(live ? remainingColor(g_agy_claude_remaining) : TFT_ORANGE, UI_PANEL);
    tft.drawString(line, x + w / 2, y + 91, 1);
    return;
  }
  tft.drawString(quotaStateLabel(c), x + w / 2, y + 91, 1);
}

static const char *providerTitle(const char *key) {
  for (int i = 0; i < PROVIDER_COUNT; i++) {
    if (strcmp(cards[i].provider_key, key) == 0) return cards[i].title;
  }
  return key;
}

static void formatHoursLeft(float hours, char *out, size_t len) {
  if (hours < 0.0f) snprintf(out, len, "--");
  else if (hours < 48.0f) snprintf(out, len, "%.0fh", hours);
  else snprintf(out, len, "%.0fd", hours / 24.0f);
}

// Quota that resets within two days and still has a fair share left is the
// quota most likely to go to waste: show it in orange.
static bool useSoon(const UseNextEntry &u) {
  return u.hours >= 0.0f && u.hours <= 48.0f && u.remaining >= 20.0f;
}

static void drawUseNextTile(int x, int y, int w, int h) {
  drawTilePanel("USE NEXT", x, y, w, h);
  tft.setTextDatum(TC_DATUM);
  if (g_use_next_count == 0) {
    tft.setTextColor(UI_MUTED, UI_PANEL);
    tft.drawString("NO DATA", x + w / 2, y + 45, 2);
    return;
  }

  const UseNextEntry &top = g_use_next[0];
  const char *name = providerTitle(top.provider);
  tft.setTextColor(useSoon(top) ? TFT_ORANGE : UI_GREEN, UI_PANEL);
  // Font 4 when the name fits the tile, otherwise font 2.
  tft.drawString(name, x + w / 2, y + 26, tft.textWidth(name, 4) <= w - 8 ? 4 : 2);

  char left[8];
  char line[24];
  formatHoursLeft(top.hours, left, sizeof(left));
  snprintf(line, sizeof(line), "%.0f%% LEFT, %s", top.remaining, left);
  tft.setTextColor(TFT_WHITE, UI_PANEL);
  tft.drawString(line, x + w / 2, y + 53, 1);

  for (int i = 1; i < g_use_next_count && i < 3; i++) {
    const UseNextEntry &u = g_use_next[i];
    formatHoursLeft(u.hours, left, sizeof(left));
    snprintf(line, sizeof(line), "%s %.0f%% %s", providerTitle(u.provider), u.remaining, left);
    tft.setTextColor(useSoon(u) ? TFT_ORANGE : UI_MUTED, UI_PANEL);
    tft.drawString(line, x + w / 2, y + 56 + i * 13, 1);
  }
}

// Civil date from days since 1970-01-01 (H. Hinnant's algorithm).
static void civilFromDays(int64_t z, int &year, int &month, int &day) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  year = static_cast<int>(yoe) + static_cast<int>(era) * 400 + (month <= 2);
}

static bool localNow(int64_t &localEpoch) {
  if (g_server_now_epoch <= 0) return false;
  localEpoch = g_server_now_epoch +
    static_cast<int64_t>((millis() - g_server_epoch_at_ms) / 1000UL) +
    static_cast<int64_t>(TIMEZONE_OFFSET_MINUTES) * 60;
  return true;
}

static int g_today_x = 0, g_today_y = 0, g_today_w = 0, g_today_h = 0;
static int g_today_drawn_minute = -1;

static void drawTodayTile(int x, int y, int w, int h) {
  g_today_x = x; g_today_y = y; g_today_w = w; g_today_h = h;
  static const char *WEEKDAYS[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};

  int64_t local = 0;
  char title[16] = "TODAY";
  char clock[8] = "--:--";
  if (localNow(local)) {
    const int64_t days = local >= 0 ? local / 86400 : (local - 86399) / 86400;
    const int64_t secs = local - days * 86400;
    int year, month, day;
    civilFromDays(days, year, month, day);
    snprintf(title, sizeof(title), "%s %02d/%02d", WEEKDAYS[((days % 7) + 11) % 7], day, month);
    snprintf(clock, sizeof(clock), "%02d:%02d", static_cast<int>(secs / 3600), static_cast<int>((secs % 3600) / 60));
    g_today_drawn_minute = static_cast<int>(secs / 60);
  }

  drawTilePanel(title, x, y, w, h);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(TFT_WHITE, UI_PANEL);
  tft.drawString(clock, x + w / 2, y + 26, 4);

  // Data freshness: relay age plus time since the last good fetch.
  char line[24];
  uint16_t color = UI_GREEN;
  if (!g_online) {
    snprintf(line, sizeof(line), g_last_error[0] ? "OFFLINE %s" : "OFFLINE", g_last_error);
    color = TFT_RED;
  } else {
    const long age = (g_relay_age_seconds > 0 ? g_relay_age_seconds : 0) +
      static_cast<long>((millis() - g_last_fetch_ms) / 1000UL);
    if (age < 180) {
      snprintf(line, sizeof(line), "LIVE %lds AGO", age);
    } else {
      snprintf(line, sizeof(line), "STALE %ldm", age / 60);
      color = TFT_ORANGE;
    }
  }
  tft.setTextColor(color, UI_PANEL);
  tft.drawString(line, x + w / 2, y + 53, 1);

  int lineY = y + 66;
  if (g_next_reset_provider[0]) {
    char date[8];
    char time[8];
    formatResetLocal(g_next_reset_at, date, sizeof(date), time, sizeof(time));
    snprintf(line, sizeof(line), "R %s %s %s", providerTitle(g_next_reset_provider), g_next_reset_window, time);
    tft.setTextColor(UI_MUTED, UI_PANEL);
    tft.drawString(line, x + w / 2, lineY, 1);
    lineY += 12;
  }

  for (int i = 0; i < g_signal_count && lineY <= y + h - 10; i++) {
    const DisplaySignal &d = g_signals[i];
    const uint16_t c = strcmp(d.level, "error") == 0 ? TFT_RED :
      (strcmp(d.level, "warn") == 0 ? TFT_ORANGE : UI_GREEN);
    snprintf(line, sizeof(line), "%s %s", d.label, d.value);
    tft.setTextColor(c, UI_PANEL);
    tft.drawString(line, x + w / 2, lineY, 1);
    lineY += 12;
  }
}

// Pay-per-use API budget: dollars left, spent so far, spent today, end date.
static void drawApiTile(const char *title, const ApiBudget &b, int x, int y, int w, int h) {
  const bool expired = strcmp(b.status, "expired") == 0;
  const bool stale = strcmp(b.status, "stale") == 0;
  const float percent = b.budget > 0.0f ? constrain(b.remaining / b.budget * 100.0f, 0.0f, 100.0f) : 0.0f;
  const uint16_t color = expired ? TFT_RED : (stale ? TFT_ORANGE : remainingColor(percent));

  drawTilePanel(title, x, y, w, h);
  tft.setTextDatum(TC_DATUM);

  char line[24];
  if (expired) {
    snprintf(line, sizeof(line), "ENDED");
  } else {
    snprintf(line, sizeof(line), "%s$%.2f", b.remaining < 0.0f ? "-" : "", fabsf(b.remaining));
  }
  tft.setTextColor(color, UI_PANEL);
  tft.drawString(line, x + w / 2, y + 26, tft.textWidth(line, 4) <= w - 8 ? 4 : 2);

  snprintf(line, sizeof(line), stale ? "STALE, OF $%.0f" : "LEFT OF $%.0f", b.budget);
  tft.setTextColor(stale ? TFT_ORANGE : TFT_WHITE, UI_PANEL);
  tft.drawString(line, x + w / 2, y + 51, 1);
  drawRemainingBar(true, percent, x + UI_INSET, y + 62, w - 2 * UI_INSET);

  tft.setTextColor(UI_MUTED, UI_PANEL);
  snprintf(line, sizeof(line), "USED $%.2f", b.spent);
  tft.drawString(line, x + w / 2, y + 69, 1);
  snprintf(line, sizeof(line), "TODAY $%.2f", b.today);
  tft.drawString(line, x + w / 2, y + 79, 1);
  if (b.expires_at[0]) {
    char date[8];
    char time[8];
    formatResetLocal(b.expires_at, date, sizeof(date), time, sizeof(time));
    snprintf(line, sizeof(line), "ENDS %s", date);
    tft.drawString(line, x + w / 2, y + 89, 1);
  }
}

// One half of the tile that shows both budgets: name, dollars left, bar, spent.
static void drawApiRow(const char *name, const ApiBudget &b, int x, int y, int w) {
  const bool expired = strcmp(b.status, "expired") == 0;
  const bool stale = strcmp(b.status, "stale") == 0;
  const float percent = b.budget > 0.0f ? constrain(b.remaining / b.budget * 100.0f, 0.0f, 100.0f) : 0.0f;
  const uint16_t color = expired ? TFT_RED : (stale ? TFT_ORANGE : remainingColor(percent));
  const int left = x + UI_INSET;
  const int right = x + w - UI_INSET;

  char line[24];
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(stale ? TFT_ORANGE : TFT_WHITE, UI_PANEL);
  tft.drawString(name, left, y + 5, 1);
  if (expired) {
    snprintf(line, sizeof(line), "ENDED");
  } else {
    // Cents only while they fit beside the name.
    snprintf(line, sizeof(line), "%s$%.*f", b.remaining < 0.0f ? "-" : "",
             fabsf(b.remaining) < 1000.0f ? 2 : 0, fabsf(b.remaining));
  }
  tft.setTextDatum(TR_DATUM);
  tft.setTextColor(color, UI_PANEL);
  tft.drawString(line, right, y, 2);
  drawRemainingBar(true, percent, left, y + 18, w - 2 * UI_INSET);
  snprintf(line, sizeof(line), "USED $%.2f", b.spent);
  tft.setTextColor(UI_MUTED, UI_PANEL);
  tft.drawString(line, right, y + 25, 1);
}

static void drawApiBudgets(int x, int y, int w, int h) {
  if (!g_claude_budget.present) {
    drawApiTile("OPENAI API", g_api_budget, x, y, w, h);
  } else if (!g_api_budget.present) {
    drawApiTile("CLAUDE API", g_claude_budget, x, y, w, h);
  } else {
    drawTilePanel("API LEFT", x, y, w, h);
    drawApiRow("OPENAI", g_api_budget, x, y + 25, w);
    drawApiRow("CLAUDE", g_claude_budget, x, y + 63, w);
  }
}

// Redraw only the Today tile when the minute changes, so the clock keeps time
// between the 60 s data refreshes without a full-screen redraw.
static void refreshClockIfNeeded() {
  if (g_today_w == 0) return;
  int64_t local = 0;
  if (!localNow(local)) return;
  const int64_t days = local >= 0 ? local / 86400 : (local - 86399) / 86400;
  const int minute = static_cast<int>((local - days * 86400) / 60);
  if (minute != g_today_drawn_minute) {
    drawTodayTile(g_today_x, g_today_y, g_today_w, g_today_h);
  }
}

static void drawUi() {
  tft.fillScreen(TFT_BLACK);

  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("AI QUOTA", 5, 3, 2);
  tft.setTextDatum(TR_DATUM);
  tft.setTextColor(g_online ? UI_GREEN : TFT_RED, TFT_BLACK);
  tft.drawString(g_online ? "ONLINE" : "OFFLINE", SCREEN_WIDTH - 5, 3, 2);

  // One-page 3x2 grid: four providers, then the Use next and API budget (or Today) tiles.
  const int columns = 3;
  const int top = 25;
  const int w = 102;
  const int h = 101;
  const int gap = 4;
  const int x0 = 3;
  const int y0 = top;

  for (int i = 0; i < PROVIDER_COUNT; i++) {
    const int column = i % columns;
    const int row = i / columns;
    drawProviderTile(
      cards[i],
      x0 + column * (w + gap),
      y0 + row * (h + gap),
      w,
      h
    );
  }

  drawUseNextTile(x0 + 1 * (w + gap), y0 + (h + gap), w, h);
  if (g_api_budget.present || g_claude_budget.present) {
    g_today_w = 0;  // the clock is not on screen, so do not redraw it
    drawApiBudgets(x0 + 2 * (w + gap), y0 + (h + gap), w, h);
  } else {
    drawTodayTile(x0 + 2 * (w + gap), y0 + (h + gap), w, h);
  }
}

#if USE_LVGL
// Minimal LVGL flush + tick — cards still drawn via TFT for clarity on 320x240.
// Full LVGL widget tree can replace drawUi later; tick keeps library alive.
static lv_disp_draw_buf_t draw_buf;
static lv_color_t buf1[SCREEN_WIDTH * 20];

static void lvgl_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
  uint32_t w = area->x2 - area->x1 + 1;
  uint32_t h = area->y2 - area->y1 + 1;
  tft.startWrite();
  tft.setAddrWindow(area->x1, area->y1, w, h);
  tft.pushColors((uint16_t *)&color_p->full, w * h, true);
  tft.endWrite();
  lv_disp_flush_ready(disp);
}

static void lvgl_touch_read(lv_indev_drv_t *drv, lv_indev_data_t *data) {
  (void)drv;
  if (touch.tirqTouched() && touch.touched()) {
    TS_Point p = touch.getPoint();
    int16_t x = map(p.x, TOUCH_MAP_X1, TOUCH_MAP_X2, 0, SCREEN_WIDTH - 1);
    int16_t y = map(p.y, TOUCH_MAP_Y1, TOUCH_MAP_Y2, 0, SCREEN_HEIGHT - 1);
#if TOUCH_SWAP_XY
    int16_t t = x; x = y; y = t;
#endif
#if TOUCH_INVERT_X
    x = SCREEN_WIDTH - 1 - x;
#endif
#if TOUCH_INVERT_Y
    y = SCREEN_HEIGHT - 1 - y;
#endif
    data->state = LV_INDEV_STATE_PR;
    data->point.x = constrain(x, 0, SCREEN_WIDTH - 1);
    data->point.y = constrain(y, 0, SCREEN_HEIGHT - 1);
  } else {
    data->state = LV_INDEV_STATE_REL;
  }
}

static void initLvgl() {
  lv_init();
  lv_disp_draw_buf_init(&draw_buf, buf1, NULL, SCREEN_WIDTH * 20);

  static lv_disp_drv_t disp_drv;
  lv_disp_drv_init(&disp_drv);
  disp_drv.hor_res = SCREEN_WIDTH;
  disp_drv.ver_res = SCREEN_HEIGHT;
  disp_drv.flush_cb = lvgl_flush;
  disp_drv.draw_buf = &draw_buf;
  lv_disp_drv_register(&disp_drv);

  static lv_indev_drv_t indev_drv;
  lv_indev_drv_init(&indev_drv);
  indev_drv.type = LV_INDEV_TYPE_POINTER;
  indev_drv.read_cb = lvgl_touch_read;
  lv_indev_drv_register(&indev_drv);
}
#endif

// ---------- setup / loop ----------
void setup() {
#if DEBUG_SERIAL
  Serial.begin(115200);
  delay(200);
  Serial.println("AI Usage Display boot");
#endif

  pinMode(21, OUTPUT); // backlight
  digitalWrite(21, HIGH);

  tft.init();
  tft.setRotation(1); // landscape 320x240
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("Connecting WiFi...", 10, 100, 2);

  touchSpi.begin(TOUCH_CLK, TOUCH_MISO, TOUCH_MOSI, TOUCH_CS);
  touch.begin(touchSpi);
  touch.setRotation(1);

#if USE_LVGL
  initLvgl();
#endif

  loadDeviceConfig();
  ensureWifi();
  bool ok = fetchUsage();
  if (!ok) {
    // Keep last zeros; draw OFFLINE
  }
  drawUi();
}

void loop() {
#if USE_LVGL
  lv_timer_handler();
  lv_tick_inc(LVGL_TICK_PERIOD_MS);
#endif

  // Tap anywhere to force refresh
  if (touch.tirqTouched() && touch.touched()) {
    delay(50);
    if (touch.touched()) {
      fetchUsage();
      drawUi();
      delay(300);
    }
  }

  // First check ~30 s after boot, then every OTA_CHECK_MS.
  static unsigned long lastOtaCheck = 0;
  static bool otaCheckedOnce = false;
  if ((!otaCheckedOnce && millis() > 30000UL) ||
      (otaCheckedOnce && millis() - lastOtaCheck >= OTA_CHECK_MS)) {
    otaCheckedOnce = true;
    lastOtaCheck = millis();
    checkFirmwareUpdate();
  }

  refreshClockIfNeeded();

  if (millis() - g_last_fetch_ms >= USAGE_REFRESH_MS) {
    bool ok = fetchUsage();
    // On failure keep previous card numbers and show OFFLINE
    if (!ok) {
      g_online = false;
    }
    drawUi();
  }

  delay(LVGL_TICK_PERIOD_MS);
}
