#pragma once

// Remote operations are deliberately pull-only.  BMO wakes its station radio
// for a short signed check every 24 hours, stores any inbox entries locally,
// then powers the radio down again.  A portal that the user has opened owns
// its own radio session and is never shut down by this service.

static constexpr unsigned long BMO_REMOTE_CHECK_INTERVAL_MS = 24UL * 60UL * 60UL * 1000UL;
static constexpr unsigned long BMO_REMOTE_FIRST_CHECK_DELAY_MS = 90UL * 1000UL;
static constexpr unsigned long BMO_REMOTE_CONNECT_TIMEOUT_MS = 22000UL;

enum BmoRemoteState : uint8_t { REMOTE_IDLE, REMOTE_CONNECTING, REMOTE_POLLING, REMOTE_INSTALLING };
static BmoRemoteState remoteState = REMOTE_IDLE;
static bool remoteManualCheckRequested = false;
static bool remoteInstallRequested = false;
static bool remoteOwnsRadio = false;
static unsigned long remoteStateStartedAt = 0;
static unsigned long remoteLastCheckAtMillis = 0;
static uint64_t remoteLastCheckEpoch = 0;
static String remotePendingVersion = "";
static String remotePendingUrl = "";
static String remotePendingMd5 = "";
static uint32_t remotePendingSize = 0;
static uint64_t remoteUpdateFirstSeen = 0;

static String remoteJsonString(const String &json, const char *key, size_t startAt = 0, size_t stopAt = SIZE_MAX) {
  const String needle = String("\"") + key + "\":\"";
  const int found = json.indexOf(needle, startAt);
  if (found < 0 || (size_t)found >= stopAt) return "";
  const size_t begin = found + needle.length();
  String value;
  for (size_t i = begin; i < json.length() && i < stopAt; ++i) {
    char c = json[i];
    if (c == '\\' && i + 1 < json.length()) { value += json[++i]; continue; }
    if (c == '"') break;
    value += c;
  }
  return value;
}

static uint32_t remoteJsonUnsigned(const String &json, const char *key, size_t startAt = 0, size_t stopAt = SIZE_MAX) {
  const String needle = String("\"") + key + "\":";
  const int found = json.indexOf(needle, startAt);
  if (found < 0 || (size_t)found >= stopAt) return 0;
  size_t cursor = found + needle.length();
  uint32_t value = 0;
  while (cursor < json.length() && cursor < stopAt && json[cursor] >= '0' && json[cursor] <= '9') value = value * 10UL + (json[cursor++] - '0');
  return value;
}

static String remoteHmacHex(const String &secret, const String &payload) {
  if (secret.length() == 0) return "";
  mbedtls_md_context_t context;
  mbedtls_md_init(&context);
  const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (!info || mbedtls_md_setup(&context, info, 1) != 0) { mbedtls_md_free(&context); return ""; }
  uint8_t digest[32] = {};
  const int result = mbedtls_md_hmac_starts(&context, (const unsigned char *)secret.c_str(), secret.length()) ||
                     mbedtls_md_hmac_update(&context, (const unsigned char *)payload.c_str(), payload.length()) ||
                     mbedtls_md_hmac_finish(&context, digest);
  mbedtls_md_free(&context);
  if (result != 0) return "";
  char output[65];
  for (uint8_t i = 0; i < 32; ++i) snprintf(output + i * 2, 3, "%02x", digest[i]);
  output[64] = '\0';
  return String(output);
}

static bool remoteIsConfigured() {
  return factoryRemoteHub.startsWith("https://") && factoryRemoteSecret.length() >= 24 && getDeviceId().startsWith("BM-");
}

static void remotePersistState() {
  Preferences store;
  store.begin(BMO_STORAGE_NAMESPACE, false);
  store.putULong64("remCheck", remoteLastCheckEpoch);
  store.putString("updVer", remotePendingVersion);
  store.putString("updUrl", remotePendingUrl);
  store.putString("updMd5", remotePendingMd5);
  store.putULong("updSize", remotePendingSize);
  store.putULong64("updSeen", remoteUpdateFirstSeen);
  store.end();
}

static void remoteLoadState() {
  Preferences store;
  store.begin(BMO_STORAGE_NAMESPACE, true);
  remoteLastCheckEpoch = store.getULong64("remCheck", 0);
  remotePendingVersion = store.getString("updVer", "");
  remotePendingUrl = store.getString("updUrl", "");
  remotePendingMd5 = store.getString("updMd5", "");
  remotePendingSize = store.getULong("updSize", 0);
  remoteUpdateFirstSeen = store.getULong64("updSeen", 0);
  store.end();
}

static void remoteRememberAvailableUpdate(const String &version, const String &url, const String &md5, uint32_t size) {
  if (version.length() == 0 || url.length() == 0 || version == BMO_OS_VERSION) return;
  if (remotePendingVersion != version) {
    remotePendingVersion = version;
    remotePendingUrl = url;
    remotePendingMd5 = md5;
    remotePendingSize = size;
    const time_t now = time(nullptr);
    remoteUpdateFirstSeen = now > 1704067200 ? (uint64_t)now : 0;
    notificationAdd(BMO_NOTE_UPDATE, String("BMO OS ") + version + " READY!", "OPEN SYSTEM TO INSTALL");
  } else {
    remotePendingUrl = url;
    remotePendingMd5 = md5;
    remotePendingSize = size;
  }
  remotePersistState();
}

static void remoteMaybeQueueReminder() {
  if (remotePendingVersion.length() == 0 || remoteUpdateFirstSeen == 0) return;
  const time_t now = time(nullptr);
  if (now <= 1704067200 || (uint64_t)now - remoteUpdateFirstSeen < 7ULL * 24ULL * 60ULL * 60ULL) return;
  Preferences store;
  store.begin(BMO_STORAGE_NAMESPACE, false);
  const String reminded = store.getString("updRem", "");
  if (reminded != remotePendingVersion) {
    notificationAdd(BMO_NOTE_UPDATE, "UPDATE REMINDER", String("BMO OS ") + remotePendingVersion + " IS READY");
    store.putString("updRem", remotePendingVersion);
  }
  store.end();
}

static bool remoteRequest(const char *method, const String &path, const String &body, String *response = nullptr) {
  if (!remoteIsConfigured() || WiFi.status() != WL_CONNECTED) return false;
  BmoSecureClient client;
  client.useSystemBundle();
  HTTPClient http;
  const String url = factoryRemoteHub + path;
  if (!http.begin(client, url)) return false;
  const String serial = getDeviceId();
  const String signature = remoteHmacHex(factoryRemoteSecret, String(method) + "|" + path + "|" + serial + "|" + body);
  http.addHeader("X-BMO-Serial", serial);
  http.addHeader("X-BMO-Signature", signature);
  http.addHeader("X-BMO-Firmware", BMO_OS_VERSION);
  http.addHeader("Content-Type", "application/json");
  // workers.dev blocks anonymous client signatures (CF 1010). A stable,
  // descriptive device user agent is required for the authenticated poll.
  http.addHeader("User-Agent", "BMO-ESP32C3/2.1");
  const int code = String(method) == "POST" ? http.POST(body) : http.GET();
  if (response && code > 0) *response = http.getString();
  http.end();
  return code >= 200 && code < 300;
}

static void remoteAcknowledge(const String &ids) {
  if (ids.length() == 0) return;
  remoteRequest("POST", "/v1/device/ack", String("{\"ids\":\"") + ids + "\"}");
}

static void remoteHandlePollPayload(const String &payload) {
  const int updateStart = payload.indexOf("\"update\":{");
  if (updateStart >= 0) {
    const int updateEnd = payload.indexOf('}', updateStart);
    const size_t bound = updateEnd >= 0 ? (size_t)updateEnd : payload.length();
    remoteRememberAvailableUpdate(remoteJsonString(payload, "version", updateStart, bound),
                                  remoteJsonString(payload, "url", updateStart, bound),
                                  remoteJsonString(payload, "md5", updateStart, bound),
                                  remoteJsonUnsigned(payload, "size", updateStart, bound));
  }

  String ackIds;
  int cursor = payload.indexOf("\"notifications\":[");
  if (cursor >= 0) cursor = payload.indexOf('{', cursor);
  while (cursor >= 0) {
    const int end = payload.indexOf('}', cursor);
    if (end < 0) break;
    const String id = remoteJsonString(payload, "id", cursor, end);
    const String title = remoteJsonString(payload, "title", cursor, end);
    const String body = remoteJsonString(payload, "body", cursor, end);
    if (title.length()) notificationAdd(BMO_NOTE_REMOTE, title, body, id);
    if (id.length()) { if (ackIds.length()) ackIds += ','; ackIds += id; }
    cursor = payload.indexOf('{', end);
  }
  remoteAcknowledge(ackIds);
}

static void remoteFinishCheck(bool closeRadio) {
  const time_t now = time(nullptr);
  remoteLastCheckAtMillis = millis();
  if (now > 1704067200) remoteLastCheckEpoch = (uint64_t)now;
  remoteMaybeQueueReminder();
  remotePersistState();
  remoteState = REMOTE_IDLE;
  remoteManualCheckRequested = false;
  if (closeRadio && portalContext == PORTAL_NONE) {
    WiFi.disconnect(true, true);
    WiFi.mode(WIFI_OFF);
    backgroundWifiConnecting = false;
    backgroundWifiWasConnected = false;
    backgroundWifiFailed = false;
  }
  remoteOwnsRadio = false;
}

static void remotePerformUpdate() {
  if (remotePendingVersion.length() == 0 || remotePendingUrl.length() == 0 || WiFi.status() != WL_CONNECTED) {
    remoteInstallRequested = false; remoteState = REMOTE_IDLE; return;
  }
  Preferences store;
  store.begin(BMO_STORAGE_NAMESPACE, false);
  store.putString("otaHello", remotePendingVersion);
  store.end();

  BmoSecureClient client;
  client.useSystemBundle();
  httpUpdate.rebootOnUpdate(false);
  if (remotePendingMd5.length() == 32) httpUpdate.setMD5(remotePendingMd5.c_str());
  const t_httpUpdate_return result = httpUpdate.update(client, remotePendingUrl);
  if (result == HTTP_UPDATE_OK) {
    // The update has been written to the inactive OTA slot.  It is marked
    // valid only after the new firmware reaches setup and persists its hello.
    ESP.restart();
  }
  remoteInstallRequested = false;
  remoteState = REMOTE_IDLE;
  if (remoteOwnsRadio) remoteFinishCheck(true);
}

static void remoteRequestCheck(bool manual) {
  if (!remoteIsConfigured()) return;
  remoteManualCheckRequested = manual || remoteManualCheckRequested;
  if (remoteState != REMOTE_IDLE) return;
  remoteState = REMOTE_CONNECTING;
  remoteStateStartedAt = millis();
  remoteOwnsRadio = portalContext == PORTAL_NONE;
  if (WiFi.status() != WL_CONNECTED) startBackgroundWiFi(true);
}

static bool remoteCheckDue() {
  if (!remoteIsConfigured()) return false;
  if (remoteManualCheckRequested) return true;
  if (timeSynced && remoteLastCheckEpoch > 0) {
    const time_t now = time(nullptr);
    return now > 1704067200 && (uint64_t)now - remoteLastCheckEpoch >= 24ULL * 60ULL * 60ULL;
  }
  return remoteLastCheckAtMillis == 0 ? millis() >= BMO_REMOTE_FIRST_CHECK_DELAY_MS :
         millis() - remoteLastCheckAtMillis >= BMO_REMOTE_CHECK_INTERVAL_MS;
}

static void serviceRemoteUpdate() {
  // A portal owns the only radio.  Do not let scheduled cloud polling turn an
  // AP-only captive session into AP+STA or change its Wi-Fi channel.
  if (!remoteIsConfigured() || portalContext != PORTAL_NONE) return;
  if (remoteState == REMOTE_IDLE && remoteInstallRequested) remoteRequestCheck(true);
  if (remoteState == REMOTE_IDLE && remoteCheckDue()) remoteRequestCheck(false);
  if (remoteState == REMOTE_CONNECTING) {
    if (WiFi.status() == WL_CONNECTED) { startTimeSync(); remoteState = remoteInstallRequested ? REMOTE_INSTALLING : REMOTE_POLLING; }
    else if (millis() - remoteStateStartedAt >= BMO_REMOTE_CONNECT_TIMEOUT_MS) remoteFinishCheck(remoteOwnsRadio);
  }
  if (remoteState == REMOTE_POLLING) {
    String payload;
    const bool success = remoteRequest("GET", String("/v1/device/poll?firmware=") + BMO_OS_VERSION, "", &payload);
    if (success) remoteHandlePollPayload(payload);
    remoteFinishCheck(remoteOwnsRadio);
  } else if (remoteState == REMOTE_INSTALLING) {
    remotePerformUpdate();
  }
}

static String remoteStatusJson() {
  String json = "{\"configured\":";
  json += remoteIsConfigured() ? "true" : "false";
  json += ",\"checking\":"; json += remoteState != REMOTE_IDLE ? "true" : "false";
  json += ",\"available\":"; json += remotePendingVersion.length() ? "true" : "false";
  json += ",\"version\":\"" + jsonEscape(remotePendingVersion) + "\"";
  json += ",\"size\":" + String(remotePendingSize);
  json += ",\"lastCheck\":" + String((unsigned long)remoteLastCheckEpoch) + "}";
  return json;
}

static void remoteQueueInstall() {
  if (remotePendingVersion.length() && remotePendingUrl.length()) remoteInstallRequested = true;
}

static void remoteQueueWelcomeIfNeeded() {
  Preferences store;
  store.begin(BMO_STORAGE_NAMESPACE, false);
  const String hello = store.getString("otaHello", "");
  if (hello == BMO_OS_VERSION) {
    notificationAdd(BMO_NOTE_UPDATE, String("HELLO TO BMO OS ") + BMO_OS_VERSION, "UPDATE COMPLETE");
    store.remove("otaHello");
    store.remove("updVer"); store.remove("updUrl"); store.remove("updMd5");
    store.remove("updSize"); store.remove("updSeen"); store.remove("updRem");
    remotePendingVersion = remotePendingUrl = remotePendingMd5 = "";
    remotePendingSize = 0;
  }
  store.end();
}
