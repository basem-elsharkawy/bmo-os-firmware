#pragma once

// Local BMO Progress Hub implementation.  This module intentionally owns a
// separate NVS namespace so existing Bmo settings and saved Wi-Fi records
// remain authoritative and untouched.


static constexpr uint32_t BMO_PROGRESS_MAGIC = 0x424D4F50UL;  // "BMOP"
static constexpr uint16_t BMO_PROGRESS_SCHEMA = 1;
static constexpr uint8_t BMO_PROGRESS_DAYS = 31;
static constexpr uint8_t BMO_PROGRESS_CARRY = 6;
static constexpr uint8_t BMO_DAY_HAS_GOAL = 0x01;
static constexpr uint8_t BMO_DAY_GOAL_AWARDED = 0x02;
static constexpr uint8_t BMO_DAY_STREAK_QUALIFIED = 0x04;

struct BmoProgressDay {
  uint32_t focusSeconds;
  uint16_t goalMinutes;
  uint16_t revision;
  uint16_t completedSessions;
  uint8_t flags;
};

struct BmoProgressCarry {
  uint32_t dateKey;
  uint32_t focusSeconds;
};

struct BmoProgressRecord {
  uint32_t magic;
  uint16_t schema;
  uint16_t reserved;
  uint32_t generation;
  uint32_t crc;
  uint32_t monthKey;
  uint64_t lifetimeFocusSeconds;
  uint32_t completedSessions;
  uint32_t goalsReached;
  uint32_t unlockedMask;
  uint16_t currentStreak;
  uint16_t longestStreak;
  uint32_t lastStreakDateKey;
  uint32_t lastKnownDateKey;  // historical only; never treated as a running clock.
  BmoProgressDay days[BMO_PROGRESS_DAYS];
  BmoProgressCarry carry[BMO_PROGRESS_CARRY];
};

static BmoProgressRecord bmoProgress = {};
static bool bmoProgressLoaded = false;
static bool bmoProgressDirty = false;
static bool bmoProgressGoalJustReached = false;
static uint32_t bmoProgressNewUnlockMask = 0;
static unsigned long bmoProgressLastCommitAt = 0;
static constexpr unsigned long BMO_PROGRESS_CHECKPOINT_MS = 60000UL;

static uint32_t bmoProgressCrc32(const uint8_t* data, size_t length) {
  uint32_t crc = 0xFFFFFFFFUL;
  while (length--) {
    crc ^= *data++;
    for (uint8_t i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320UL & (-(int32_t)(crc & 1)));
  }
  return ~crc;
}

static uint32_t bmoProgressRecordCrc(const BmoProgressRecord& record) {
  BmoProgressRecord copy = record;
  copy.crc = 0;
  return bmoProgressCrc32(reinterpret_cast<const uint8_t*>(&copy), sizeof(copy));
}

static bool bmoProgressRecordValid(const BmoProgressRecord& record) {
  return record.magic == BMO_PROGRESS_MAGIC && record.schema == BMO_PROGRESS_SCHEMA &&
         record.crc == bmoProgressRecordCrc(record);
}

static void bmoProgressResetRecord() {
  memset(&bmoProgress, 0, sizeof(bmoProgress));
  bmoProgress.magic = BMO_PROGRESS_MAGIC;
  bmoProgress.schema = BMO_PROGRESS_SCHEMA;
  bmoProgress.generation = 1;
  bmoProgressDirty = true;
}

static void bmoProgressLoad() {
  Preferences store;
  BmoProgressRecord a = {}, b = {};
  store.begin("bmo_prog", true);
  const size_t aSize = store.getBytes("slotA", &a, sizeof(a));
  const size_t bSize = store.getBytes("slotB", &b, sizeof(b));
  store.end();
  const bool aValid = aSize == sizeof(a) && bmoProgressRecordValid(a);
  const bool bValid = bSize == sizeof(b) && bmoProgressRecordValid(b);
  if (aValid && (!bValid || a.generation >= b.generation)) bmoProgress = a;
  else if (bValid) bmoProgress = b;
  else bmoProgressResetRecord();
  bmoProgressLoaded = true;
}

static bool bmoProgressCommit(bool force = false) {
  if (!bmoProgressLoaded || (!bmoProgressDirty && !force)) return true;
  if (!force && millis() - bmoProgressLastCommitAt < BMO_PROGRESS_CHECKPOINT_MS) return true;
  bmoProgress.generation++;
  bmoProgress.crc = bmoProgressRecordCrc(bmoProgress);
  Preferences store;
  store.begin("bmo_prog", false);
  const char* nextSlot = (bmoProgress.generation & 1U) ? "slotA" : "slotB";
  const size_t written = store.putBytes(nextSlot, &bmoProgress, sizeof(bmoProgress));
  store.end();
  if (written != sizeof(bmoProgress)) return false;
  bmoProgressDirty = false;
  bmoProgressLastCommitAt = millis();
  return true;
}

static void bmoProgressFactoryReset() {
  Preferences store;
  store.begin("bmo_prog", false);
  store.clear();
  store.end();
  bmoProgressLoaded = false;
  bmoProgressResetRecord();
}

static uint32_t bmoProgressMonthKey(uint32_t dateKey) { return dateKey / 100U; }

static uint32_t bmoProgressDateAddDays(uint32_t dateKey, int delta) {
  tm value = {};
  value.tm_year = (int)(dateKey / 10000U) - 1900;
  value.tm_mon = (int)((dateKey / 100U) % 100U) - 1;
  value.tm_mday = (int)(dateKey % 100U) + delta;
  value.tm_hour = 12;  // noon avoids local midnight DST transitions.
  value.tm_isdst = -1;
  const time_t epoch = mktime(&value);
  if (epoch < 0) return 0;
  localtime_r(&epoch, &value);
  return (uint32_t)((value.tm_year + 1900) * 10000 + (value.tm_mon + 1) * 100 + value.tm_mday);
}

static BmoProgressDay* bmoProgressDayFor(uint32_t dateKey) {
  if (bmoProgress.monthKey != bmoProgressMonthKey(dateKey)) return nullptr;
  const uint8_t day = (uint8_t)(dateKey % 100U);
  return day >= 1 && day <= BMO_PROGRESS_DAYS ? &bmoProgress.days[day - 1] : nullptr;
}

static uint32_t bmoProgressFocusForDate(uint32_t dateKey) {
  if (BmoProgressDay* day = bmoProgressDayFor(dateKey)) return day->focusSeconds;
  for (const BmoProgressCarry& carry : bmoProgress.carry)
    if (carry.dateKey == dateKey) return carry.focusSeconds;
  return 0;
}

static void bmoProgressRotateMonth(uint32_t newMonth) {
  BmoProgressCarry next[BMO_PROGRESS_CARRY] = {};
  uint8_t out = 0;
  if (bmoProgress.monthKey != 0) {
    const uint16_t year = bmoProgress.monthKey / 100U;
    const uint8_t month = bmoProgress.monthKey % 100U;
    for (int day = BMO_PROGRESS_DAYS; day >= 1 && out < BMO_PROGRESS_CARRY; --day) {
      if (bmoProgress.days[day - 1].focusSeconds == 0) continue;
      next[out++] = {(uint32_t)(year * 10000U + month * 100U + day), bmoProgress.days[day - 1].focusSeconds};
    }
  }
  memset(bmoProgress.days, 0, sizeof(bmoProgress.days));
  memcpy(bmoProgress.carry, next, sizeof(next));
  bmoProgress.monthKey = newMonth;
  bmoProgressDirty = true;
}

static void bmoProgressEnsureDate(uint32_t dateKey) {
  const uint32_t month = bmoProgressMonthKey(dateKey);
  if (bmoProgress.monthKey == 0) {
    bmoProgress.monthKey = month;
    bmoProgressDirty = true;
  } else if (bmoProgress.monthKey != month) {
    bmoProgressRotateMonth(month);
  }
  bmoProgress.lastKnownDateKey = dateKey;
}

static void bmoProgressEvaluateBadges() {
  const uint32_t before = bmoProgress.unlockedMask;
  static const uint32_t hours[] = {5, 25, 75, 200, 500};
  static const uint32_t sessions[] = {1, 10, 50, 150, 500};
  static const uint32_t streaks[] = {3, 7, 14, 30, 60};
  static const uint32_t goals[] = {1, 5, 15, 50, 100};
  const uint64_t seconds = bmoProgress.lifetimeFocusSeconds;
  for (uint8_t i = 0; i < 5; ++i) {
    if (seconds >= (uint64_t)hours[i] * 3600ULL) bmoProgress.unlockedMask |= (1UL << i);
    if (bmoProgress.completedSessions >= sessions[i]) bmoProgress.unlockedMask |= (1UL << (5 + i));
    if (bmoProgress.longestStreak >= streaks[i]) bmoProgress.unlockedMask |= (1UL << (10 + i));
    if (bmoProgress.goalsReached >= goals[i]) bmoProgress.unlockedMask |= (1UL << (15 + i));
  }
  bmoProgressNewUnlockMask |= bmoProgress.unlockedMask & ~before;
}

static void bmoProgressUpdateStreak(uint32_t dateKey, BmoProgressDay& day) {
  if (day.focusSeconds < 25UL * 60UL || (day.flags & BMO_DAY_STREAK_QUALIFIED)) return;
  if (bmoProgress.lastStreakDateKey == 0) bmoProgress.currentStreak = 1;
  else {
    const uint32_t yesterday = bmoProgressDateAddDays(dateKey, -1);
    bmoProgress.currentStreak = (bmoProgress.lastStreakDateKey == yesterday)
      ? (uint16_t)(bmoProgress.currentStreak + 1) : 1;
  }
  day.flags |= BMO_DAY_STREAK_QUALIFIED;
  bmoProgress.lastStreakDateKey = dateKey;
  if (bmoProgress.currentStreak > bmoProgress.longestStreak) bmoProgress.longestStreak = bmoProgress.currentStreak;
}

static bool bmoProgressUpdateGoal(BmoProgressDay& day) {
  if (!(day.flags & BMO_DAY_HAS_GOAL) || (day.flags & BMO_DAY_GOAL_AWARDED)) return false;
  if (day.focusSeconds >= (uint32_t)day.goalMinutes * 60UL) {
    day.flags |= BMO_DAY_GOAL_AWARDED;
    bmoProgress.goalsReached++;
    return true;
  }
  return false;
}

static void bmoProgressMigrateLegacy() {
  if (bmoProgress.lifetimeFocusSeconds == 0 && lifetimeFocusSeconds != 0) {
    bmoProgress.lifetimeFocusSeconds = lifetimeFocusSeconds;
    bmoProgress.completedSessions = lifetimeSessionCount;
    bmoProgress.currentStreak = currentFocusStreak;
    bmoProgress.longestStreak = bestFocusStreak;
    bmoProgress.lastStreakDateKey = streakLastQualifiedDateKey;
    bmoProgressDirty = true;
  }
}

static void bmoProgressAddFocus(uint32_t seconds) {
  if (!bmoProgressLoaded || seconds == 0) return;
  bmoProgressMigrateLegacy();
  bmoProgress.lifetimeFocusSeconds += seconds;
  if (!timeSynced) { bmoProgressDirty = true; return; }
  const uint32_t dateKey = getCurrentDateKey();
  if (!dateKey) { bmoProgressDirty = true; return; }
  bmoProgressEnsureDate(dateKey);
  BmoProgressDay* day = bmoProgressDayFor(dateKey);
  if (!day) return;
  day->focusSeconds += seconds;
  bmoProgressUpdateStreak(dateKey, *day);
  if (bmoProgressUpdateGoal(*day)) bmoProgressGoalJustReached = true;
  bmoProgressEvaluateBadges();
  bmoProgressDirty = true;
}

static bool bmoProgressConsumeGoalReached() {
  const bool reached = bmoProgressGoalJustReached;
  bmoProgressGoalJustReached = false;
  return reached;
}

static uint8_t bmoProgressConsumeNewUnlockCount() {
  uint8_t count = 0;
  uint32_t mask = bmoProgressNewUnlockMask;
  while (mask) { count += (uint8_t)(mask & 1U); mask >>= 1; }
  bmoProgressNewUnlockMask = 0;
  return count;
}

static void bmoProgressAddCompletedSessions(uint32_t sessions) {
  if (!bmoProgressLoaded || sessions == 0) return;
  bmoProgressMigrateLegacy();
  bmoProgress.completedSessions += sessions;
  if (timeSynced) {
    const uint32_t dateKey = getCurrentDateKey();
    if (dateKey) {
      bmoProgressEnsureDate(dateKey);
      if (BmoProgressDay* day = bmoProgressDayFor(dateKey)) day->completedSessions += sessions;
    }
  }
  bmoProgressEvaluateBadges();
  bmoProgressDirty = true;
}

static String bmoProgressJsonString(const String& input) {
  String result = input;
  result.replace("\\", "\\\\"); result.replace("\"", "\\\"");
  result.replace("\n", "\\n"); result.replace("\r", "\\r");
  return result;
}

static bool bmoJsonInteger(const String& body, const char* key, int64_t& out) {
  const String needle = String("\"") + key + "\"";
  const int at = body.indexOf(needle);
  if (at < 0) return false;
  int cursor = body.indexOf(':', at + needle.length());
  if (cursor < 0) return false;
  while (++cursor < (int)body.length() && isspace((unsigned char)body[cursor])) {}
  int end = cursor;
  if (end < (int)body.length() && body[end] == '-') end++;
  while (end < (int)body.length() && isdigit((unsigned char)body[end])) end++;
  if (end == cursor || (end == cursor + 1 && body[cursor] == '-')) return false;
  out = strtoll(body.substring(cursor, end).c_str(), nullptr, 10);
  return true;
}

static bool bmoJsonString(const String& body, const char* key, String& out) {
  const String needle = String("\"") + key + "\"";
  const int at = body.indexOf(needle);
  if (at < 0) return false;
  int cursor = body.indexOf(':', at + needle.length());
  if (cursor < 0) return false;
  while (++cursor < (int)body.length() && isspace((unsigned char)body[cursor])) {}
  if (cursor >= (int)body.length() || body[cursor] != '\"') return false;
  const int end = body.indexOf('\"', cursor + 1);
  if (end < 0) return false;
  out = body.substring(cursor + 1, end);
  return true;
}

static void bmoProgressSendJson(int status, const String& body) {
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("X-Content-Type-Options", "nosniff");
  server.send(status, "application/json", body);
}

static void bmoProgressError(int status, const char* code, const char* message) {
  bmoProgressSendJson(status, String("{\"error\":{\"code\":\"") + code + "\",\"message\":\"" + message + "\"}}");
}

static void handleBmoProgressSnapshot() {
  if (!timeSynced || !getCurrentDateKey()) { bmoProgressError(503, "TIME_UNSYNCED", "BMO needs a trusted clock before showing calendar progress"); return; }
  const uint32_t dateKey = getCurrentDateKey();
  bmoProgressEnsureDate(dateKey);
  BmoProgressDay* today = bmoProgressDayFor(dateKey);
  const uint16_t year = dateKey / 10000U, month = (dateKey / 100U) % 100U, day = dateKey % 100U;
  String json; json.reserve(4400);
  json += "{\"schema_version\":1,\"generated_at_utc_ms\":" + String((uint64_t)time(nullptr) * 1000ULL);
  json += ",\"time\":{\"state\":\"SYNCED\",\"source\":\"";
  json += "ntp";
  char local[24]; tm localTime = {}; time_t now = time(nullptr); localtime_r(&now, &localTime);
  strftime(local, sizeof(local), "%Y-%m-%d %H:%M", &localTime);
  json += "\",\"last_sync_local\":\"" + String(local) + "\",\"timezone\":\"" + bmoProgressJsonString(savedTZName) + "\"}";
  char dateText[11]; snprintf(dateText, sizeof(dateText), "%04u-%02u-%02u", year, month, day);
  json += ",\"today\":{\"date\":\"" + String(dateText) + "\",\"focus_minutes\":" + String(today ? today->focusSeconds / 60UL : 0);
  if (today && (today->flags & BMO_DAY_HAS_GOAL)) json += ",\"goal_minutes\":" + String(today->goalMinutes);
  else json += ",\"goal_minutes\":null";
  json += ",\"goal_revision\":" + String(today ? today->revision : 0) + ",\"goal_editable\":" + String(today && today->focusSeconds ? "false" : "true") + "}";
  json += ",\"week\":{\"days\":[";
  for (uint8_t i = 0; i < 7; ++i) {
    const uint32_t key = bmoProgressDateAddDays(dateKey, (int)i - 6);
    const uint16_t wkYear = key / 10000U, wkMonth = (key / 100U) % 100U, wkDay = key % 100U;
    char label[4] = ""; tm info = {}; info.tm_year = wkYear - 1900; info.tm_mon = wkMonth - 1; info.tm_mday = wkDay; info.tm_hour = 12; info.tm_isdst = -1; time_t stamp = mktime(&info); localtime_r(&stamp, &info); strftime(label, sizeof(label), "%a", &info);
    if (i) json += ',';
    snprintf(dateText, sizeof(dateText), "%04u-%02u-%02u", wkYear, wkMonth, wkDay);
    json += "{\"date\":\"" + String(dateText) + "\",\"label\":\"" + String(label) + "\",\"focus_minutes\":" + String(bmoProgressFocusForDate(key) / 60UL) + "}";
  }
  json += "]}";
  json += ",\"month\":{\"year\":" + String(year) + ",\"month\":" + String(month) + ",\"today_day\":" + String(day) + ",\"days\":[";
  bool first = true;
  for (uint8_t i = 0; i < daysInMonth(year, month); ++i) if (bmoProgress.days[i].focusSeconds) {
    if (!first) json += ','; first = false;
    json += "{\"day\":" + String(i + 1) + ",\"focus_minutes\":" + String(bmoProgress.days[i].focusSeconds / 60UL) + "}";
  }
  json += "]}";
  json += ",\"lifetime\":{\"total_focus_minutes\":" + String((uint64_t)bmoProgress.lifetimeFocusSeconds / 60ULL) +
          ",\"completed_sessions\":" + String(bmoProgress.completedSessions) +
          ",\"current_streak_days\":" + String(bmoProgress.currentStreak) +
          ",\"longest_streak_days\":" + String(bmoProgress.longestStreak) +
          ",\"goals_reached\":" + String(bmoProgress.goalsReached) + "}";
  json += ",\"achievements\":{\"unlocked_mask\":" + String(bmoProgress.unlockedMask) + "}}";
  bmoProgressSendJson(200, json);
}

static void handleBmoProgressGoal() {
  if (!timeSynced || !getCurrentDateKey()) { bmoProgressError(409, "TIME_UNSYNCED", "Sync BMO's clock before setting a daily goal"); return; }
  const String body = server.arg("plain"); int64_t minutes = 0, revision = 0; String expected;
  if (!bmoJsonInteger(body, "goal_minutes", minutes) || !bmoJsonInteger(body, "revision", revision) || !bmoJsonString(body, "expected_local_date", expected) || minutes < 15 || minutes > 960 || minutes % 15) {
    bmoProgressError(422, "INVALID_GOAL", "Goals must be 15 to 960 minutes in 15-minute steps"); return;
  }
  const uint32_t dateKey = getCurrentDateKey(); char todayText[11]; snprintf(todayText, sizeof(todayText), "%04u-%02u-%02u", dateKey / 10000U, (dateKey / 100U) % 100U, dateKey % 100U);
  if (expected != todayText) { bmoProgressError(409, "DATE_CHANGED", "The local date changed; refresh BMO Progress"); return; }
  bmoProgressEnsureDate(dateKey); BmoProgressDay* day = bmoProgressDayFor(dateKey);
  if (!day) { bmoProgressError(500, "STORE_ERROR", "BMO could not open today's record"); return; }
  if (revision != day->revision) { bmoProgressError(409, "REVISION_CONFLICT", "This goal changed in another browser; refresh first"); return; }
  if (day->focusSeconds > 0 && (day->flags & BMO_DAY_HAS_GOAL) && day->goalMinutes != (uint16_t)minutes) { bmoProgressError(409, "GOAL_LOCKED", "Today's goal locks after your first focused minute"); return; }
  day->goalMinutes = (uint16_t)minutes; day->flags |= BMO_DAY_HAS_GOAL; day->revision++; bmoProgressUpdateGoal(*day); bmoProgressEvaluateBadges(); bmoProgressDirty = true;
  if (!bmoProgressCommit(true)) { bmoProgressError(500, "STORE_ERROR", "Goal was not committed safely"); return; }
  bmoProgressSendJson(200, String("{\"date\":\"") + todayText + "\",\"goal_minutes\":" + String(day->goalMinutes) + ",\"goal_revision\":" + String(day->revision) + ",\"checkin_complete\":true}");
}

// Native Focus Goal portal helper.  Unlike the Progress Hub API it does not
// expose revision semantics: it is a once-per-boot check-in, and is called
// only after the master clock has been trusted for this boot.
static bool bmoProgressSetTodayGoal(uint16_t minutes) {
  if (!timeSynced || minutes < 15 || minutes > 960 || (minutes % 15) != 0) return false;
  const uint32_t dateKey = getCurrentDateKey();
  if (!dateKey) return false;
  bmoProgressEnsureDate(dateKey);
  BmoProgressDay* day = bmoProgressDayFor(dateKey);
  if (!day) return false;
  // Do not silently rewrite a goal once actual focus time has begun.
  if (day->focusSeconds > 0 && (day->flags & BMO_DAY_HAS_GOAL) && day->goalMinutes != minutes) return false;
  if (!(day->flags & BMO_DAY_HAS_GOAL) || day->goalMinutes != minutes) {
    day->goalMinutes = minutes;
    day->flags |= BMO_DAY_HAS_GOAL;
    day->revision++;
    bmoProgressUpdateGoal(*day);
    bmoProgressEvaluateBadges();
    bmoProgressDirty = true;
  }
  return bmoProgressCommit(true);
}

static bool bmoProgressTodayHasGoal() {
  if (!timeSynced) return false;
  const uint32_t dateKey = getCurrentDateKey();
  if (!dateKey) return false;
  BmoProgressDay* day = bmoProgressDayFor(dateKey);
  return day && (day->flags & BMO_DAY_HAS_GOAL) && day->goalMinutes >= 30;
}

static void handleBmoProgressHealth() {
  bmoProgressSendJson(200, String("{\"clock\":\"") + (timeSynced ? "SYNCED" : "UNSYNCED") +
                      "\",\"storage_generation\":" + String(bmoProgress.generation) + ",\"unresolved_seconds\":" + String(unresolvedFocusSeconds) + "}");
}

static void bmoProgressServeGzip(const uint8_t* data, size_t length, const char* mime) {
  server.sendHeader("Cache-Control", "no-store"); server.sendHeader("Content-Encoding", "gzip");
  server.send_P(200, mime, reinterpret_cast<PGM_P>(data), length);
}

static void bmoProgressServeStatic(const String& uri) {
  if (uri == "/app.js") bmoProgressServeGzip(BMO_PROGRESS_APP_JS_GZ, BMO_PROGRESS_APP_JS_GZ_LEN, "application/javascript");
  else if (uri == "/achievements.json") bmoProgressServeGzip(BMO_PROGRESS_ACHIEVEMENTS_JSON_GZ, BMO_PROGRESS_ACHIEVEMENTS_JSON_GZ_LEN, "application/json");
  else if (uri == "/assets/DynaPuff.woff2") server.send_P(200, "font/woff2", reinterpret_cast<PGM_P>(BMO_PROGRESS_DYNAPUFF_WOFF2), BMO_PROGRESS_DYNAPUFF_WOFF2_LEN);
  else if (uri == "/assets/Baloo2.woff2") server.send_P(200, "font/woff2", reinterpret_cast<PGM_P>(BMO_PROGRESS_BALOO2_WOFF2), BMO_PROGRESS_BALOO2_WOFF2_LEN);
  else server.send(404, "text/plain", "Progress asset not found");
}
