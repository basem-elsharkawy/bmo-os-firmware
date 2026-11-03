#pragma once

// BMO Notifications — compact, persistent inbox for the 128x64 OLED.
// This is intentionally an inbox, not a transient toast system: a message is
// retained until displaced by a newer entry, and each record is marked read
// only after the user opens it.  The whole record is one NVS blob to avoid a
// growing collection of individual keys.

enum BmoNotificationKind : uint8_t {
  BMO_NOTE_UPDATE = 0,
  BMO_NOTE_ACHIEVEMENT,
  BMO_NOTE_STREAK,
  BMO_NOTE_DAILY_GOAL,
  BMO_NOTE_MISS_YOU,
  BMO_NOTE_REMOTE
};

struct BmoNotificationRecord {
  char remoteId[17];
  char title[31];
  char body[57];
  uint32_t createdAt;
  uint8_t kind;
  uint8_t flags;
};

struct BmoNotificationStore {
  uint32_t magic;
  uint16_t version;
  uint8_t count;
  uint8_t reserved;
  BmoNotificationRecord items[24];
};

static constexpr uint32_t BMO_NOTIFICATION_MAGIC = 0x424E4F54UL;  // BNOT
static constexpr uint16_t BMO_NOTIFICATION_VERSION = 1;
static constexpr uint8_t BMO_NOTIFICATION_UNREAD = 0x01;
static BmoNotificationStore bmoNotifications = {};
static uint8_t notificationCursor = 0;
static bool notificationDetailOpen = false;

static bool bmoNotificationAllowed(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
         c == ' ' || c == '/' || c == '.' || c == ':' || c == ',' ||
         c == '\'' || c == '!' || c == '+' || c == '-' || c == '>';
}

static String bmoNotificationClean(const String &source, size_t maxLength) {
  String cleaned;
  cleaned.reserve(maxLength);
  for (size_t i = 0; i < source.length() && cleaned.length() < maxLength; ++i) {
    char c = source[i];
    if (c >= 'a' && c <= 'z') c -= ('a' - 'A');
    cleaned += bmoNotificationAllowed(c) ? c : ' ';
  }
  while (cleaned.length() > 0 && cleaned[cleaned.length() - 1] == ' ') cleaned.remove(cleaned.length() - 1);
  return cleaned;
}

static void notificationPersist() {
  Preferences store;
  store.begin(BMO_STORAGE_NAMESPACE, false);
  store.putBytes("notifV1", &bmoNotifications, sizeof(bmoNotifications));
  store.end();
}

static void notificationLoad() {
  Preferences store;
  store.begin(BMO_STORAGE_NAMESPACE, true);
  const size_t read = store.getBytes("notifV1", &bmoNotifications, sizeof(bmoNotifications));
  store.end();
  if (read != sizeof(bmoNotifications) || bmoNotifications.magic != BMO_NOTIFICATION_MAGIC ||
      bmoNotifications.version != BMO_NOTIFICATION_VERSION || bmoNotifications.count > 24) {
    memset(&bmoNotifications, 0, sizeof(bmoNotifications));
    bmoNotifications.magic = BMO_NOTIFICATION_MAGIC;
    bmoNotifications.version = BMO_NOTIFICATION_VERSION;
  }
}

static uint8_t notificationUnreadCount() {
  uint8_t unread = 0;
  for (uint8_t i = 0; i < bmoNotifications.count; ++i)
    if (bmoNotifications.items[i].flags & BMO_NOTIFICATION_UNREAD) ++unread;
  return unread;
}

static bool notificationHasRemoteId(const String &remoteId) {
  if (remoteId.length() == 0) return false;
  for (uint8_t i = 0; i < bmoNotifications.count; ++i)
    if (remoteId == bmoNotifications.items[i].remoteId) return true;
  return false;
}

static bool notificationAdd(BmoNotificationKind kind, const String &title, const String &body,
                            const String &remoteId = "") {
  if (notificationHasRemoteId(remoteId)) return false;
  if (bmoNotifications.count > 0) {
    const BmoNotificationRecord &latest = bmoNotifications.items[0];
    if (remoteId.length() == 0 && latest.kind == kind && title == latest.title && body == latest.body) return false;
  }
  const uint8_t retained = bmoNotifications.count > 23 ? 23 : bmoNotifications.count;
  if (retained > 0) memmove(&bmoNotifications.items[1], &bmoNotifications.items[0], retained * sizeof(BmoNotificationRecord));
  BmoNotificationRecord &entry = bmoNotifications.items[0];
  memset(&entry, 0, sizeof(entry));
  String safeId = bmoNotificationClean(remoteId, sizeof(entry.remoteId) - 1);
  String safeTitle = bmoNotificationClean(title, sizeof(entry.title) - 1);
  String safeBody = bmoNotificationClean(body, sizeof(entry.body) - 1);
  safeId.toCharArray(entry.remoteId, sizeof(entry.remoteId));
  safeTitle.toCharArray(entry.title, sizeof(entry.title));
  safeBody.toCharArray(entry.body, sizeof(entry.body));
  entry.kind = kind;
  entry.flags = BMO_NOTIFICATION_UNREAD;
  const time_t now = time(nullptr);
  entry.createdAt = now > 1704067200 ? (uint32_t)now : 0;
  if (bmoNotifications.count < 24) ++bmoNotifications.count;
  notificationPersist();
  return true;
}

static void notificationMarkRead(uint8_t index) {
  if (index >= bmoNotifications.count) return;
  if (!(bmoNotifications.items[index].flags & BMO_NOTIFICATION_UNREAD)) return;
  bmoNotifications.items[index].flags &= ~BMO_NOTIFICATION_UNREAD;
  notificationPersist();
}

static void drawNotificationIcon(BmoNotificationKind kind, int16_t x, int16_t y, uint16_t ink) {
  if (kind == BMO_NOTE_UPDATE) {
    display.drawRect(x + 1, y + 1, 7, 6, ink);
    display.drawFastHLine(x + 3, y, 3, ink);
    display.drawFastVLine(x + 4, y + 2, 3, ink);
    display.drawPixel(x + 3, y + 4, ink); display.drawPixel(x + 5, y + 4, ink);
  } else if (kind == BMO_NOTE_ACHIEVEMENT || kind == BMO_NOTE_DAILY_GOAL) {
    display.drawCircle(x + 4, y + 4, 3, ink);
    display.drawPixel(x + 4, y + 1, ink); display.drawPixel(x + 4, y + 7, ink);
    display.drawPixel(x + 1, y + 4, ink); display.drawPixel(x + 7, y + 4, ink);
  } else if (kind == BMO_NOTE_STREAK) {
    display.drawFastVLine(x + 4, y, 8, ink);
    display.drawPixel(x + 3, y + 2, ink); display.drawPixel(x + 5, y + 3, ink);
    display.drawPixel(x + 3, y + 5, ink); display.drawPixel(x + 5, y + 6, ink);
  } else if (kind == BMO_NOTE_MISS_YOU) {
    display.drawPixel(x + 2, y + 2, ink); display.drawPixel(x + 6, y + 2, ink);
    display.drawFastHLine(x + 3, y + 6, 3, ink);
    display.drawPixel(x + 1, y + 3, ink); display.drawPixel(x + 7, y + 3, ink);
  } else {
    display.drawRect(x + 1, y + 1, 7, 6, ink);
    display.drawFastHLine(x + 3, y + 7, 3, ink);
  }
}

static void drawNotificationScrollRail() {
  const int16_t y = 20, h = 31;
  display.drawFastVLine(122, y, h, SH110X_BLACK);
  if (bmoNotifications.count <= 3) { display.fillRect(121, y, 3, h, SH110X_BLACK); return; }
  const int16_t calculatedThumb = (h * 3) / bmoNotifications.count;
  const int16_t thumbH = calculatedThumb < 6 ? 6 : calculatedThumb;
  const int16_t travel = h - thumbH;
  const int16_t position = (travel * notificationCursor) / (bmoNotifications.count - 1);
  display.fillRect(121, y + position, 3, thumbH, SH110X_BLACK);
}

static void drawNotificationList() {
  display.invertDisplay(false);
  display.clearDisplay(); display.fillScreen(SH110X_WHITE);
  drawBmoUiText("BMO//NOTIFY", 5, 3, SH110X_BLACK, 2, 2);
  char countText[10]; snprintf(countText, sizeof(countText), "NEW:%02u", notificationUnreadCount());
  drawBmoUiText(countText, 97, 6, SH110X_BLACK);
  display.drawFastHLine(4, 14, 120, SH110X_BLACK);
  for (int16_t x = 5; x < 124; x += 6) display.drawPixel(x, 16, SH110X_BLACK);
  if (bmoNotifications.count == 0) {
    drawBmoUiText("INBOX EMPTY", 36, 31, SH110X_BLACK, 1, 1);
    drawBmoUiText("BMO IS ALL CAUGHT UP", 22, 40, SH110X_BLACK, 1, 1);
  } else {
    uint8_t first = notificationCursor >= 3 ? notificationCursor - 2 : 0;
    if (first + 3 > bmoNotifications.count) first = bmoNotifications.count > 3 ? bmoNotifications.count - 3 : 0;
    for (uint8_t slot = 0; slot < 3 && first + slot < bmoNotifications.count; ++slot) {
      const uint8_t index = first + slot;
      const int16_t rowY = 21 + slot * 11;
      const bool selected = index == notificationCursor;
      const uint16_t ink = selected ? SH110X_WHITE : SH110X_BLACK;
      if (selected) { display.fillRect(4, rowY - 2, 116, 10, SH110X_BLACK); display.fillRect(3, rowY - 1, 118, 8, SH110X_BLACK); }
      const BmoNotificationRecord &entry = bmoNotifications.items[index];
      drawNotificationIcon((BmoNotificationKind)entry.kind, 7, rowY - 1, ink);
      drawBmoUiText(entry.title, 19, rowY, ink, 1, 1);
      if (entry.flags & BMO_NOTIFICATION_UNREAD) display.fillCircle(112, rowY + 2, 1, ink);
      if (selected) drawBmoUiText(">", 116, rowY, ink);
    }
    drawNotificationScrollRail();
  }
  display.drawFastHLine(4, 55, 120, SH110X_BLACK);
  drawBmoUiText("TAP > NEXT", 16, 58, SH110X_BLACK);
  drawBmoUiText("HOLD > OPEN", 68, 58, SH110X_BLACK);
  display.display();
}

static void drawNotificationDetail() {
  display.invertDisplay(false);
  display.clearDisplay(); display.fillScreen(SH110X_WHITE);
  drawBmoUiText("BMO//NOTIFY", 5, 3, SH110X_BLACK, 2, 2);
  display.drawFastHLine(4, 14, 120, SH110X_BLACK);
  for (int16_t x = 5; x < 124; x += 6) display.drawPixel(x, 16, SH110X_BLACK);
  if (notificationCursor < bmoNotifications.count) {
    const BmoNotificationRecord &entry = bmoNotifications.items[notificationCursor];
    drawNotificationIcon((BmoNotificationKind)entry.kind, 8, 21, SH110X_BLACK);
    String title(entry.title), body(entry.body);
    const String firstTitle = title.substring(0, title.length() < 26 ? title.length() : 26);
    drawBmoUiText(firstTitle.c_str(), 20, 21, SH110X_BLACK, 1, 1);
    if (title.length() > 26) drawBmoUiText(title.substring(26, 52).c_str(), 20, 29, SH110X_BLACK, 1, 1);
    for (uint8_t line = 0; line < 2 && body.length(); ++line) {
      const size_t end = body.length() < (size_t)((line + 1) * 29) ? body.length() : (size_t)((line + 1) * 29);
      String part = body.substring(line * 29, end);
      drawBmoUiText(part.c_str(), 7, 39 + line * 7, SH110X_BLACK, 1, 1);
    }
  }
  display.drawFastHLine(4, 55, 120, SH110X_BLACK);
  drawBmoUiText("TAP > BACK", 39, 58, SH110X_BLACK);
  display.display();
}

static void notificationsBegin() {
  notificationDetailOpen = false;
  notificationCursor = bmoNotifications.count ? 0 : 0;
  drawNotificationList();
}

static bool notificationsHandleGesture(Gesture gesture) {
  if (notificationDetailOpen) {
    if (gesture == TAP || gesture == DOUBLE_TAP || gesture == HOLD) { notificationDetailOpen = false; drawNotificationList(); }
    return false;
  }
  if (gesture == DOUBLE_TAP) return true;
  if (gesture == TAP && bmoNotifications.count) {
    notificationCursor = (notificationCursor + 1) % bmoNotifications.count;
    drawNotificationList();
  } else if (gesture == HOLD && bmoNotifications.count) {
    notificationMarkRead(notificationCursor);
    notificationDetailOpen = true;
    drawNotificationDetail();
  }
  return false;
}
