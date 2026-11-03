
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <HTTPUpdate.h>
#include <ssl_client.h>
#include <time.h>
#include <sys/time.h>
#include <esp_sntp.h>
#include <esp_timer.h>
#include <esp_system.h>
#include <esp_ota_ops.h>
#include <esp_crt_bundle.h>
#include <mbedtls/md.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#if !defined(CONFIG_IDF_TARGET_ESP32C3)
#warning "Bmo V1 firmware is configured for ESP32-C3 Super Mini."
#endif

#include <Fonts/FreeSansBold18pt7b.h>
#include <Fonts/Picopixel.h>

#include "Petme8x8.h"
#include "BmoCharacterFrames.h"
#include "BmoFirstBootWaveFrames.h"
#include "globe_48_48_28f.h"
#include "load_from_cloud_48_48_28f.h"
#include "BmoSettingsWeb.h"
#include "BmoScratchPadWeb.h"
#include "BmoFirstSetupWeb.h"
#include "BmoDailyGoalWeb.h"
#include "BmoProgressPortalAssets.h"
#include "BmoProgressAssets.h"
#include "BmoAchievementAnimations.h"


#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1
#define SCREEN_ADDRESS 0x3C

// Bmo V1 target hardware: ESP32-C3 Super Mini
// Bmo V1 validated ESP32-C3 Super Mini wiring:
// OLED SDA = GPIO6 (board label D4)
// OLED SCL = GPIO7 (board label D5)
// TTP223 OUT = GPIO10 (board label D10)
#define OLED_SDA_PIN 6
#define OLED_SCL_PIN 7
#define TOUCH_PIN 10

#define DNS_PORT 53
#define BMO_OS_VERSION "2.1.0"
#define BMO_FIRMWARE_VERSION "BMO OS " BMO_OS_VERSION

// These are deliberately build-time defaults, not user settings.  A factory
// provisioner writes the actual production date and per-device hub secret into
// bmo_factory.  An unprovisioned development unit stays offline by design.
#define BMO_FACTORY_BUILD_CODE "01"
#define BMO_FACTORY_DATE_DECIMAL 0UL

// Production BMO identity and persistent-storage namespaces.
static constexpr const char* BMO_STORAGE_NAMESPACE = "bmo";
static constexpr const char* BMO_FACTORY_NAMESPACE = "bmo_factory";
static constexpr const char* BMO_DEVICE_ID_PREFIX = "BMO-";


#define TOUCH_DEBOUNCE 60
#define HOLD_TIME 800
#define CONTINUE_WITHOUT_SETUP_TIME 2000
#define FACTORY_RESET_HOLD_TIME 7000
#define DOUBLE_TAP_TIME 280

Adafruit_SH1106G display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
WebServer server(80);
DNSServer dnsServer;
Preferences prefs;

// Arduino-ESP32 exposes the normal certificate-bundle switch only through a
// small protected SSL context. This wrapper selects the core's embedded IDF
// CA bundle without copying certificates into the firmware or disabling TLS.
class BmoSecureClient : public WiFiClientSecure {
 public:
  void useSystemBundle() { attach_ssl_certificate_bundle(sslclient.get(), true); }
};


static const unsigned char PROGMEM image_wifi_not_connected_bits[] = {
  0x0c,0x03,0xff,0x00,0x00,0x0c,0x03,0xff,0x00,0x00,0x03,0x3c,0x00,0xf0,0x00,0x03,
  0x3c,0x00,0xf0,0x00,0x00,0xc0,0x00,0x0f,0x00,0x00,0xc0,0x00,0x0f,0x00,0x0c,0x33,
  0xff,0x00,0xc0,0x0c,0x33,0xff,0x00,0xc0,0x30,0x0c,0x00,0xf0,0x30,0x30,0x0c,0x00,
  0xf0,0x30,0xc0,0xc3,0x00,0x0c,0x0c,0xc0,0xc3,0x00,0x0c,0x0c,0x03,0x00,0xcc,0x03,
  0x00,0x03,0x00,0xcc,0x03,0x00,0x0c,0x0f,0x33,0xc0,0xc0,0x0c,0x0f,0x33,0xc0,0xc0,
  0x00,0x30,0x0c,0x30,0x00,0x00,0x30,0x0c,0x30,0x00,0x00,0xc0,0x33,0x0c,0x00,0x00,
  0xc0,0x33,0x0c,0x00,0x00,0x03,0xcc,0xc0,0x00,0x00,0x03,0xcc,0xc0,0x00,0x00,0x0c,
  0x00,0x30,0x00,0x00,0x0c,0x00,0x30,0x00,0x00,0x00,0x30,0x0c,0x00,0x00,0x00,0x30,
  0x0c,0x00,0x00,0x00,0xcc,0x03,0x00,0x00,0x00,0xcc,0x03,0x00,0x00,0x00,0x30,0x00,
  0xc0,0x00,0x00,0x30,0x00,0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
};


enum Gesture {
  NONE,
  TAP,
  DOUBLE_TAP,
  HOLD
};

int16_t bmoUiTextWidth(const char* text, uint8_t scale = 1, uint8_t spacing = 1);
void drawBmoUiText(const char* text, int16_t x, int16_t y, uint16_t color,
                   uint8_t scale = 1, uint8_t spacing = 1);
void drawBmoMainMenuIcon(uint8_t index, int16_t x, int16_t y, uint16_t color);

#include "BmoNotifications.h"

bool lastTouchState = false;
unsigned long touchStartTime = 0;
unsigned long lastTapTime = 0;
int tapCount = 0;

enum AppMode {
  CHARACTER_MODE,
  MENU_MODE,
  FOCUS_MENU_MODE,
  FOCUS_GOAL_GATE_MODE,
  CLOCK_MODE,
  FOCUS_TRACKER_MODE,
  TOOLS_MENU_MODE,
  FREE_DRAW_MODE,
  SETTINGS_PORTAL_MODE,
  FOCUS_GOAL_SYNC_MODE,
  CONFIG_MODE,
  NOTIFICATIONS_MODE
};

AppMode appMode = CHARACTER_MODE;

enum CharState {
  CHAR_IDLE,
  CHAR_BLINK,
  CHAR_LOOK,
  CHAR_YAWN,
  CHAR_SLEEP_START,
  CHAR_SLEEP_LOOP,
  CHAR_WAKE,
  CHAR_PET_START,
  CHAR_PET_LOOP,
  CHAR_PET_END,
  CHAR_HUNGER,
  CHAR_HUNGER_WINDOW,
  CHAR_EATING,
  CHAR_MUSIC_START,
  CHAR_MUSIC_LOOP,
  CHAR_MUSIC_END,
  CHAR_MUSIC_ANGRY,
  CHAR_DRINK_START,
  CHAR_DRINK_LOOP,
  CHAR_DRINK_END,
  CHAR_DRINK_ANGRY,
  CHAR_ANGER,
  CHAR_WAVE
};

enum FirstBootState {
  FB_WAVE,
  FB_INTRO_MESSAGE,
  FB_CONNECT_WAIT,
  FB_CONNECT_RETRY,
  FB_PORTAL_OPENING,
  FB_PORTAL_FALLBACK,
  FB_WEB_WAIT,
  FB_GREETING_WAVE,
  FB_GREETING_MESSAGE,
  FB_DONE
};

bool firstBootOnboardingActive = false;
volatile bool firstSetupPortalOpened = false;
volatile bool firstSetupCompleteRequested = false;
FirstBootState firstBootState = FB_WAVE;
unsigned long firstBootStateStartedAt = 0;
unsigned long firstBootLastDrawAt = 0;
String firstBootSSID = "";
const uint8_t FIRST_BOOT_WAVE_FREEZE_FRAME = BMO_FIRST_BOOT_WAVE_FRAME_COUNT - 1;
const unsigned long FIRST_BOOT_CONNECT_WINDOW_MS = 30000UL;
const unsigned long FIRST_BOOT_PORTAL_WINDOW_MS = 15000UL;
const unsigned long FIRST_BOOT_TYPE_CHAR_MS = 85UL;
const unsigned long FIRST_BOOT_LINE_PAUSE_MS = 420UL;
const unsigned long FIRST_BOOT_GREETING_HOLD_MS = 1200UL;

CharState charState = CHAR_IDLE;
CharState nextCharState = CHAR_IDLE;

const BmoDeltaFrame* characterFrames = nullptr;
uint16_t characterFrameCount = 0;
uint16_t characterFrameIndex = 0;
uint16_t characterFrameMs = 65;
unsigned long characterLastFrameAt = 0;
bool characterLoop = false;
int8_t characterFrameDirection = 1;  // +1 forward, -1 backward (used by sleep ping-pong)
uint8_t bmoDecodedFrameBuffer[BMO_OLED_FRAME_BYTES] = {};

unsigned long characterLastInteractionAt = 0;
unsigned long nextBlinkAt = 0;
unsigned long nextLookAt = 0;
unsigned long nextHungerAt = 0;
unsigned long nextIdleActivityAt = 0;
unsigned long idleActivityEndsAt = 0;
unsigned long hungerResponseExpiresAt = 0;
unsigned long sleepStartedAt = 0;
unsigned long characterPausedAt = 0;
bool characterTimersInitialized = false;
bool characterTimersPaused = false;
bool lastIdleActivityWasMusic = false;

const unsigned long CHARACTER_SLEEP_AFTER_MS = 5UL * 60UL * 1000UL;
const unsigned long CHARACTER_HUNGER_MIN_MS = 2UL * 60UL * 1000UL;
const unsigned long CHARACTER_HUNGER_MAX_MS = 3UL * 60UL * 1000UL;
const unsigned long CHARACTER_HUNGER_RESPONSE_MS = 10UL * 1000UL;
// Passive activities never reset the real-interaction sleep clock.  They are
// bounded so a quiet device can always progress to yawn -> sleep.
const unsigned long CHARACTER_MUSIC_DURATION_MS = 30UL * 1000UL;
const unsigned long CHARACTER_DRINK_DURATION_MS = 10UL * 1000UL;
// Music and drinking are selected independently from this idle window.  The
// controller prevents the same activity from following itself directly.
const unsigned long CHARACTER_IDLE_ACTIVITY_MIN_MS = 90UL * 1000UL;
const unsigned long CHARACTER_IDLE_ACTIVITY_MAX_MS = 180UL * 1000UL;
const uint16_t CHARACTER_DEFAULT_FRAME_MS = 70;

int menuIndex = 0;
int menuFirstVisible = 0;
const int menuCount = 5;
const char* menuItems[menuCount] = {
  "FOCUS/",
  "PROGRESS.DAT",
  "TOOLS/",
  "SETTINGS.SYS",
  "NOTIFY.LOG"
};


int toolsMenuIndex = 0;
const int toolsMenuCount = 2;


// Focus Tracker combines Pomodoro, Timer and Stopwatch into Daily, Weekly
// and All-Time progress. Tracker data is persisted periodically to avoid
// writing flash every second.
unsigned long dailyStudySeconds = 0;
unsigned long weeklyStudySeconds = 0;
unsigned long lifetimeFocusSeconds = 0;
unsigned long bestDayFocusSeconds = 0;
unsigned long lifetimeSessionCount = 0;
unsigned long dailyStudyMillisRemainder = 0;
int dailyStudyDateKey = 0;
int weeklyStudyWeekKey = 0;
uint16_t currentFocusStreak = 0;
uint16_t bestFocusStreak = 0;
int streakLastQualifiedDateKey = 0;
uint64_t lastFocusSessionStartedEpoch = 0;
bool missYouSentForCurrentAbsence = false;
bool dailyStudyDirty = false;
unsigned long dailyStudyLastSave = 0;
unsigned long stopwatchTrackedMillis = 0;
uint8_t focusTrackerPage = 0;

const unsigned long STREAK_DAY_SECONDS = 25UL * 60UL;
const unsigned long DAILY_MEDAL_THRESHOLDS[5] = {
  1UL * 3600UL, 3UL * 3600UL, 5UL * 3600UL, 9UL * 3600UL, 12UL * 3600UL
};
const unsigned long WEEKLY_MEDAL_THRESHOLDS[5] = {
  5UL * 3600UL, 15UL * 3600UL, 25UL * 3600UL, 45UL * 3600UL, 60UL * 3600UL
};
const uint16_t STREAK_MEDAL_THRESHOLDS[6] = {1, 3, 15, 40, 100, 150};


bool isConfigured = false;
String userName = "";
String savedSSID = "";
String savedPASS = "";
String savedTZ = "EET-2EEST,M4.5.5/0,M10.5.4/24";
String savedTZName = "Africa/Cairo";
bool use24HourClock = true;

const int MAX_WIFI_NETWORKS = 12;
struct SavedNetwork {
  String ssid;
  String pass;
};
SavedNetwork savedNetworks[MAX_WIFI_NETWORKS];
int savedNetworkCount = 0;
int selectedWifiIndex = 0;
bool settingsPortalActive = false;

unsigned long lastWifiCheck = 0;
int wifiScrollX = 128;
unsigned long wifiScrollTimer = 0;
bool backgroundWifiConnecting = false;
bool backgroundWifiFailed = false;
bool backgroundWifiWasConnected = false;
unsigned long backgroundWifiStart = 0;
const unsigned long BACKGROUND_WIFI_TIMEOUT = 15000;


bool freeDrawModeActive = false;
bool freeDrawHasImage = false;
uint8_t freeDrawBitmap[1024];
bool webServerRoutesReady = false;
bool webServerStarted = false;
bool captivePortalActive = false;

enum PortalContext : uint8_t {
  PORTAL_NONE = 0,
  PORTAL_FIRST_SETUP,
  PORTAL_SETTINGS,
  PORTAL_SCRATCH,
  PORTAL_PROGRESS,
  PORTAL_FOCUS_GOAL
};
PortalContext portalContext = PORTAL_NONE;
AppMode portalReturnMode = MENU_MODE;
unsigned long portalLastUserActivity = 0;
const unsigned long PORTAL_INACTIVITY_TIMEOUT_MS = 10UL * 60UL * 1000UL;

// Factory identity lives outside the user preferences namespace so Factory Reset
// never changes the device-facing BMO-XXXX network identity. A future factory
// desktop tool can provision uid4/serial here. Until then, uid4 falls back to
// the lower 16 bits of the ESP32 eFuse MAC.
String factoryUid4 = "";
String bmoApName = "";
String factorySerial = "";
String factoryRemoteHub = "";
String factoryRemoteSecret = "";
uint32_t factoryDateDecimal = BMO_FACTORY_DATE_DECIMAL;
String factoryBuildCode = BMO_FACTORY_BUILD_CODE;

// Saved-network priority state. Networks are attempted in array order.
int backgroundWifiCandidate = 0;

enum BmoClockTrustSource : uint8_t {
  BMO_CLOCK_NONE = 0,
  BMO_CLOCK_BROWSER,
  BMO_CLOCK_NTP
};
BmoClockTrustSource clockTrustSource = BMO_CLOCK_NONE;

// Master clock: every boot starts untrusted.  Once a browser or NTP provides
// UTC, this immutable boot-local anchor derives the current time from ESP32's
// 64-bit monotonic timer.  Retained RTC/NVS values are history, never trust.
struct BmoMasterClock {
  bool trusted;
  BmoClockTrustSource source;
  uint64_t utcAnchorMs;
  uint64_t monotonicAnchorMs;
};
BmoMasterClock masterClock = {false, BMO_CLOCK_NONE, 0, 0};

// `timeSynced` means the master clock is trusted, not merely that an SNTP
// request was started.
bool timeSyncRequested = false;
uint64_t lastTrustedEpoch = 0;
unsigned long lastTimeAnchorSave = 0;
const unsigned long TIME_ANCHOR_SAVE_MS = 30UL * 60UL * 1000UL;

struct PendingFocusSegment {
  uint64_t startMonoMs;
  uint64_t endMonoMs;
  uint32_t seconds;
};
const uint8_t MAX_PENDING_FOCUS_SEGMENTS = 24;
PendingFocusSegment pendingFocusSegments[MAX_PENDING_FOCUS_SEGMENTS];
uint8_t pendingFocusSegmentCount = 0;
unsigned long pendingBootFocusSeconds = 0;
unsigned long unresolvedFocusSeconds = 0;

// The Focus check-in is required once per boot.  If the captive mini-browser
// cannot provide Date.now(), this goal stays in RAM until the one-shot NTP
// fallback succeeds; it is never assigned to a guessed calendar date.
bool focusGoalBootstrapComplete = false;
uint16_t pendingFocusGoalMinutes = 0;
enum FocusGoalSyncState : uint8_t {
  FOCUS_GOAL_SYNC_IDLE = 0,
  FOCUS_GOAL_SYNC_CLOSE_PORTAL,
  FOCUS_GOAL_SYNC_CONNECTING,
  FOCUS_GOAL_SYNC_NTP,
  FOCUS_GOAL_SYNC_FINISH
};
FocusGoalSyncState focusGoalSyncState = FOCUS_GOAL_SYNC_IDLE;
unsigned long focusGoalSyncPhaseStartedAt = 0;
const unsigned long FOCUS_GOAL_PORTAL_CLOSE_DELAY_MS = 700UL;
const unsigned long FOCUS_GOAL_WIFI_TIMEOUT_MS = 15000UL;
const unsigned long FOCUS_GOAL_NTP_TIMEOUT_MS = 12000UL;

// Achievement queue. Unlocks are queued Daily -> Weekly -> Streak and the real
// approved 32-frame achievement animation is played non-blockingly.
enum AchievementKind : uint8_t { ACH_DAILY = 0, ACH_WEEKLY = 1, ACH_STREAK = 2 };
struct AchievementEvent { uint8_t kind; uint8_t index; };
const uint8_t ACHIEVEMENT_QUEUE_CAPACITY = 16;
AchievementEvent achievementQueue[ACHIEVEMENT_QUEUE_CAPACITY];
uint8_t achievementQueueHead = 0, achievementQueueTail = 0, achievementQueueCount = 0;
bool achievementAnimationActive = false;
bool achievementFinalHoldActive = false;
AchievementEvent activeAchievement = {0,0};
const uint8_t* const* activeAchievementFrames = nullptr;
uint8_t achievementFrameIndex = 0;
unsigned long achievementLastFrameAt = 0;
unsigned long achievementFinalHoldStartedAt = 0;
const unsigned long ACHIEVEMENT_FINAL_HOLD_MS = 2000UL;
uint8_t achievementFrameBuffer[BMO_ACHIEVEMENT_BITMAP_BYTES] = {};

bool timeSynced = false;
unsigned long lastClockDraw = 0;
unsigned long lastWeatherFetch = 0;
int weatherTemp = 22;
int weatherCode = 0;
int weatherIsDay = -1;  // Open-Meteo current is_day: 1 day, 0 night, -1 unknown
bool weatherLoaded = false;
volatile bool weatherFetchInProgress = false;
volatile bool weatherFetchResultReady = false;
volatile bool weatherFetchResultValid = false;
volatile int weatherPendingTemp = 22;
volatile int weatherPendingCode = 0;
volatile int weatherPendingIsDay = -1;
unsigned long weatherLastSuccess = 0;
const unsigned long WEATHER_FRESH_MS = 60UL * 60UL * 1000UL;
// Live weather uses Cairo for every Bmo.
static constexpr float WEATHER_LAT = 30.0444f;
static constexpr float WEATHER_LON = 31.2357f;
unsigned long clockLoadingTimer = 0;
int clockLoadingFrame = 0;

// Clock owns one short, explicit connectivity session when the user opens it.
// No retries are scheduled while the Clock remains open, and the radio is
// powered down immediately after NTP (and the one optional weather fetch).
enum ClockSyncState : uint8_t {
  CLOCK_SYNC_IDLE = 0,
  CLOCK_SYNC_CONNECTING,
  CLOCK_SYNC_NTP,
  CLOCK_SYNC_WEATHER,
  CLOCK_SYNC_READY,
  CLOCK_SYNC_FAILED
};
ClockSyncState clockSyncState = CLOCK_SYNC_IDLE;
bool clockSessionOwnsRadio = false;
bool clockWeatherRequested = false;
unsigned long clockSyncPhaseStartedAt = 0;
const unsigned long CLOCK_WIFI_TIMEOUT_MS = 15000UL;
const unsigned long CLOCK_NTP_TIMEOUT_MS = 12000UL;


// The Focus module shares this compact 3x5 renderer with every BMO utility
// screen.  Declare it before including the module so its menu can never fall
// back to the oversized 8x8 font.
void drawBmoUiText(const char* text, int16_t x, int16_t y, uint16_t color,
                   uint8_t scale = 1, uint8_t spacing = 1);

#include "BmoFocusController.h"

// Explicit forward declarations for functions used before their definitions.
// Arduino normally auto-generates these, but keeping them explicit also makes
// standalone C++ syntax checks deterministic.
void startTimeSync();
void changeMode(AppMode newMode);
void startBackgroundWiFi(bool forceConnect = false);
void startClockSyncSession();
void serviceClockSyncSession();
void shutdownWifiRadio();
void serviceTimeManager();
void serviceWeatherFetch();
void requestWeatherFetch();
void servicePortalTimeout();
void stopCaptivePortal();
void startFocusGoalPortal();
void drawFocusGoalGate();
void serviceFocusGoalSync();
void applyPendingFocusGoalIfReady();
void serviceAchievementAnimation(Gesture gesture);
void redrawCurrentProductionScreen();
void reconcilePendingFocusForCurrentBoot();
void drawFirstBootBmoBitmap(const uint8_t* bitmap);


String tzToPosix(String tz) {
  if (tz == "UTC") return "UTC0";
  if (tz == "Africa/Cairo") return "EET-2EEST,M4.5.5/0,M10.5.4/24";
  if (tz == "Europe/London") return "GMT0BST,M3.5.0/1,M10.5.0";
  if (tz == "Europe/Berlin" || tz == "Europe/Paris") return "CET-1CEST,M3.5.0,M10.5.0/3";
  if (tz == "America/New_York") return "EST5EDT,M3.2.0,M11.1.0";
  if (tz == "America/Chicago") return "CST6CDT,M3.2.0,M11.1.0";
  if (tz == "America/Denver") return "MST7MDT,M3.2.0,M11.1.0";
  if (tz == "America/Los_Angeles") return "PST8PDT,M3.2.0,M11.1.0";
  if (tz == "Asia/Dubai") return "GST-4";
  if (tz == "Asia/Tokyo") return "JST-9";
  if (tz == "Asia/Shanghai") return "CST-8";
  if (tz == "Asia/Riyadh") return "AST-3";
  if (tz == "Asia/Kolkata") return "IST-5:30";
  return savedTZ.length() ? savedTZ : String("UTC0");
}

bool isLeapYear(int year) {
  return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int daysInMonth(int year, int month) {
  static const uint8_t days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  if (month < 1 || month > 12) return 0;
  if (month == 2 && isLeapYear(year)) return 29;
  return days[month - 1];
}

bool clockValueIsValid() {
  struct tm info;
  return getLocalTime(&info, 0) && info.tm_year >= 124;  // 2024+
}

uint64_t bmoMonotonicMillis() {
  return (uint64_t)esp_timer_get_time() / 1000ULL;
}

uint64_t bmoMasterClockUtcMillis() {
  if (!masterClock.trusted) return 0;
  return masterClock.utcAnchorMs + (bmoMonotonicMillis() - masterClock.monotonicAnchorMs);
}

void trustMasterClock(uint64_t utcMillis, BmoClockTrustSource source) {
  if (utcMillis < 1704067200000ULL) return;  // 2024-01-01 UTC
  struct timeval tv = {(time_t)(utcMillis / 1000ULL), (suseconds_t)((utcMillis % 1000ULL) * 1000ULL)};
  settimeofday(&tv, nullptr);
  masterClock = {true, source, utcMillis, bmoMonotonicMillis()};
  timeSynced = true;
  timeSyncRequested = false;
  if (source == BMO_CLOCK_BROWSER) esp_sntp_stop();
  clockTrustSource = source;
  lastTrustedEpoch = utcMillis / 1000ULL;
  reconcilePendingFocusForCurrentBoot();
  dailyStudyDirty = true;
}

bool bmoTimezoneIsSupported(const String& timezoneName) {
  static const char* const supported[] = {
    "Africa/Cairo", "UTC", "Europe/London", "Europe/Paris", "Europe/Berlin",
    "America/New_York", "America/Chicago", "America/Denver", "America/Los_Angeles",
    "Asia/Riyadh", "Asia/Dubai", "Asia/Tokyo"
  };
  for (const char* value : supported) if (timezoneName == value) return true;
  return false;
}

void applyBrowserTimezoneIfSupported(String timezoneName) {
  timezoneName.trim();
  if (!bmoTimezoneIsSupported(timezoneName)) return;
  savedTZName = timezoneName;
  savedTZ = tzToPosix(timezoneName);
  setenv("TZ", savedTZ.c_str(), 1);
  tzset();
  prefs.begin(BMO_STORAGE_NAMESPACE, false);
  prefs.putString("tzName", savedTZName);
  prefs.putString("tz", savedTZ);
  prefs.end();
}
bool isFourHexId(String value) {
  value.trim();
  value.toUpperCase();
  if (value.length() != 4) return false;
  for (uint8_t i = 0; i < 4; i++) {
    char c = value[i];
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
  }
  return true;
}

void loadFactoryIdentity() {
  Preferences factoryPrefs;
  factoryPrefs.begin(BMO_FACTORY_NAMESPACE, true);
  factoryUid4 = factoryPrefs.getString("uid4", "");
  factorySerial = factoryPrefs.getString("serial", "");
  factoryRemoteHub = factoryPrefs.getString("hub", "");
  factoryRemoteSecret = factoryPrefs.getString("hubKey", "");
  factoryDateDecimal = factoryPrefs.getULong("madeDate", BMO_FACTORY_DATE_DECIMAL);
  factoryBuildCode = factoryPrefs.getString("build", BMO_FACTORY_BUILD_CODE);
  factoryPrefs.end();

  factoryUid4.trim();
  factoryUid4.toUpperCase();
  if (!isFourHexId(factoryUid4)) {
    uint64_t chipId = ESP.getEfuseMac();
    char fallback[5];
    snprintf(fallback, sizeof(fallback), "%04X", (uint16_t)(chipId & 0xFFFF));
    factoryUid4 = String(fallback);
  }
  // One on-device network identity for setup, settings, Scratch, and Progress.
  bmoApName = String("BMO-") + factoryUid4;

  factorySerial.trim(); factorySerial.toUpperCase();
  factoryBuildCode.trim(); factoryBuildCode.toUpperCase();
  if (factoryBuildCode.length() != 2) factoryBuildCode = BMO_FACTORY_BUILD_CODE;
}

uint32_t bmoMacFingerprint(uint64_t chipId) {
  // FNV-1a over the six immutable eFuse-MAC bytes and a domain separator.
  // This supplies 32 bits (not the collision-prone five-hex-digit suffix).
  uint32_t hash = 2166136261UL;
  const char domain[] = "BMO-SERIAL-V1";
  for (char c : domain) { hash ^= (uint8_t)c; hash *= 16777619UL; }
  for (int8_t shift = 40; shift >= 0; shift -= 8) { hash ^= (uint8_t)(chipId >> shift); hash *= 16777619UL; }
  return hash;
}

String buildBmoSerial() {
  uint64_t chipId = ESP.getEfuseMac();
  char serial[32];
  // DDMMYY treated as a decimal integer, then encoded in five uppercase hex
  // characters: 191026 -> 2EA32, exactly matching the agreed serial grammar.
  snprintf(serial, sizeof(serial), "BM-%05lX-%s-%08lX",
           (unsigned long)(factoryDateDecimal & 0xFFFFFUL), factoryBuildCode.c_str(),
           (unsigned long)bmoMacFingerprint(chipId));
  return String(serial);
}

String getDeviceId() {
  if (factoryUid4.length() == 0) loadFactoryIdentity();
  return factorySerial.length() > 0 ? factorySerial : buildBmoSerial();
}

String getBmoApName() {
  if (bmoApName.length() == 0) loadFactoryIdentity();
  return bmoApName;
}

String getBmoProgressApName() {
  return getBmoApName();
}


void loadSavedNetworks() {
  savedNetworkCount = 0;
  for (int i = 0; i < MAX_WIFI_NETWORKS; i++) {
    String ssidKey = "ssid" + String(i);
    String passKey = "pass" + String(i);
    String ssid = prefs.getString(ssidKey.c_str(), "");
    if (ssid.length() > 0 && savedNetworkCount < MAX_WIFI_NETWORKS) {
      savedNetworks[savedNetworkCount].ssid = ssid;
      savedNetworks[savedNetworkCount].pass = prefs.getString(passKey.c_str(), "");
      savedNetworkCount++;
    }
  }

  if (savedNetworkCount == 0 && savedSSID.length() > 0) {
    savedNetworks[0].ssid = savedSSID;
    savedNetworks[0].pass = savedPASS;
    savedNetworkCount = 1;
  }

  for (int i = savedNetworkCount; i < MAX_WIFI_NETWORKS; i++) {
    savedNetworks[i].ssid = "";
    savedNetworks[i].pass = "";
  }
}

void persistSavedNetworks() {
  prefs.begin(BMO_STORAGE_NAMESPACE, false);
  for (int i = 0; i < MAX_WIFI_NETWORKS; i++) {
    String ssidKey = "ssid" + String(i);
    String passKey = "pass" + String(i);
    if (i < savedNetworkCount) {
      prefs.putString(ssidKey.c_str(), savedNetworks[i].ssid);
      prefs.putString(passKey.c_str(), savedNetworks[i].pass);
    } else {
      prefs.remove(ssidKey.c_str());
      prefs.remove(passKey.c_str());
    }
  }
  prefs.putString("ssid", savedSSID);
  prefs.putString("pass", savedPASS);
  prefs.end();
}

void saveNetwork(String ssid, String pass) {
  if (ssid.length() == 0) return;

  int slot = -1;
  for (int i = 0; i < savedNetworkCount; i++) {
    if (savedNetworks[i].ssid == ssid) { slot = i; break; }
  }
  if (slot < 0) {
    if (savedNetworkCount < MAX_WIFI_NETWORKS) slot = savedNetworkCount++;
    else slot = 0;
  }

  savedNetworks[slot].ssid = ssid;
  savedNetworks[slot].pass = pass;
  savedSSID = ssid;
  savedPASS = pass;
  selectedWifiIndex = slot;

  persistSavedNetworks();
}

bool deleteSavedNetwork(const String &ssid) {
  int slot = -1;
  for (int i = 0; i < savedNetworkCount; i++) {
    if (savedNetworks[i].ssid == ssid) { slot = i; break; }
  }
  if (slot < 0) return false;

  bool deletingCurrent = (savedSSID == ssid) ||
                         (WiFi.status() == WL_CONNECTED && WiFi.SSID() == ssid);
  for (int i = slot; i < savedNetworkCount - 1; i++) savedNetworks[i] = savedNetworks[i + 1];
  savedNetworkCount--;
  if (savedNetworkCount >= 0) {
    savedNetworks[savedNetworkCount].ssid = "";
    savedNetworks[savedNetworkCount].pass = "";
  }

  if (deletingCurrent) {
    WiFi.disconnect(false, false);
    if (savedNetworkCount > 0) {
      savedSSID = savedNetworks[0].ssid;
      savedPASS = savedNetworks[0].pass;
      selectedWifiIndex = 0;
    } else {
      savedSSID = "";
      savedPASS = "";
      selectedWifiIndex = 0;
    }
    backgroundWifiConnecting = false;
    backgroundWifiFailed = false;
    backgroundWifiWasConnected = false;
    persistSavedNetworks();
    // Wi-Fi has no ambient reconnect path. The next explicit owner (Clock,
    // remote check, or portal) will use the remaining priority list.
    return true;
  }

  selectedWifiIndex = 0;
  for (int i = 0; i < savedNetworkCount; i++) {
    if (savedNetworks[i].ssid == savedSSID) { selectedWifiIndex = i; break; }
  }
  persistSavedNetworks();
  return true;
}


void drawBackgroundWiFiStatus() {
  // Wi-Fi connection and retry state stays active in the background.
  // No searching or failed-connection indicator is drawn over Bmo.
}


int dateKeyFromTm(const struct tm &timeinfo) {
  return (timeinfo.tm_year + 1900) * 10000
       + (timeinfo.tm_mon + 1) * 100
       + timeinfo.tm_mday;
}

int getCurrentDateKey() {
  if (!timeSynced) return 0;
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 0) || timeinfo.tm_year < 124) return 0;
  return dateKeyFromTm(timeinfo);
}


long dateKeyToSerialDay(int dateKey) {
  if (dateKey <= 0) return 0;
  long year = dateKey / 10000;
  long month = (dateKey / 100) % 100;
  long day = dateKey % 100;
  if (month <= 2) {
    year--;
    month += 12;
  }
  return 365L * year + year / 4 - year / 100 + year / 400
       + (153L * (month - 3) + 2) / 5 + day - 1;
}

int weekKeyFromEpoch(time_t epoch) {
  struct tm timeinfo;
  localtime_r(&epoch, &timeinfo);
  if (timeinfo.tm_year < 124) return 0;
  timeinfo.tm_hour = 12;
  timeinfo.tm_min = 0;
  timeinfo.tm_sec = 0;
  int daysSinceMonday = (timeinfo.tm_wday + 6) % 7;
  time_t mondayTime = mktime(&timeinfo) - (time_t)daysSinceMonday * 86400;
  struct tm mondayInfo;
  localtime_r(&mondayTime, &mondayInfo);
  return dateKeyFromTm(mondayInfo);
}

int getCurrentWeekKey() {
  if (!timeSynced) return 0;
  time_t now = time(nullptr);
  if (now < 1704067200) return 0;
  return weekKeyFromEpoch(now);
}


void persistDailyStudyTotal() {
  prefs.begin(BMO_STORAGE_NAMESPACE, false);
  prefs.putInt("focusDay", dailyStudyDateKey);
  prefs.putULong("focusToday", dailyStudySeconds);
  prefs.putInt("focusWeek", weeklyStudyWeekKey);
  prefs.putULong("focusWkSec", weeklyStudySeconds);
  prefs.putULong("focusLife", lifetimeFocusSeconds);
  prefs.putULong("focusSess", lifetimeSessionCount);
  prefs.putULong("focusBest", bestDayFocusSeconds);
  prefs.putUShort("strCur", currentFocusStreak);
  prefs.putUShort("strBest", bestFocusStreak);
  prefs.putInt("strLast", streakLastQualifiedDateKey);
  prefs.putULong("focusPend", unresolvedFocusSeconds);
  if (timeSynced && clockValueIsValid()) {
    uint64_t epoch = (uint64_t)time(nullptr);
    prefs.putULong64("timeAnchor", epoch);
    prefs.putBool("timeTrusted", true);
    lastTrustedEpoch = epoch;
    lastTimeAnchorSave = millis();
  }
  prefs.end();
  dailyStudyDirty = false;
  dailyStudyLastSave = millis();
}


void expireStreakForTrustedDate(int currentDateKey) {
  if (currentDateKey == 0 || streakLastQualifiedDateKey == 0) return;
  // Focus logged during a previous untrusted/power-loss window cannot be
  // safely placed on a calendar day. Preserve the streak rather than falsely
  // breaking it because that unresolved focus may belong to the missing day.
  if (unresolvedFocusSeconds > 0) return;
  long gap = dateKeyToSerialDay(currentDateKey)
           - dateKeyToSerialDay(streakLastQualifiedDateKey);
  if (gap > 1) currentFocusStreak = 0;
}

void ensureDailyStudyDate(bool evaluateStreakGap = true) {
  int currentDateKey = getCurrentDateKey();
  if (currentDateKey == 0) return;
  int currentWeekKey = getCurrentWeekKey();

  if (dailyStudyDateKey == 0) {
    dailyStudyDateKey = currentDateKey;
    if (weeklyStudyWeekKey == 0) {
      weeklyStudyWeekKey = currentWeekKey;
      // Migration from the old daily-only tracker: today's saved time also
      // belongs to the current week.
      if (weeklyStudySeconds < dailyStudySeconds) weeklyStudySeconds = dailyStudySeconds;
    }
    dailyStudyDirty = true;
    if (evaluateStreakGap) expireStreakForTrustedDate(currentDateKey);
    return;
  }

  if (dailyStudyDateKey != currentDateKey) {
    dailyStudyDateKey = currentDateKey;
    dailyStudySeconds = 0;
    dailyStudyMillisRemainder = 0;
    if (evaluateStreakGap) expireStreakForTrustedDate(currentDateKey);
    dailyStudyDirty = true;
  }

  if (currentWeekKey != 0 && weeklyStudyWeekKey != currentWeekKey) {
    weeklyStudyWeekKey = currentWeekKey;
    weeklyStudySeconds = 0;
    dailyStudyDirty = true;
  }
}

void queueAchievement(uint8_t kind, uint8_t index) {
  if (achievementQueueCount >= ACHIEVEMENT_QUEUE_CAPACITY) return;
  achievementQueue[achievementQueueTail] = {kind, index};
  achievementQueueTail = (achievementQueueTail + 1) % ACHIEVEMENT_QUEUE_CAPACITY;
  achievementQueueCount++;
}

void queueThresholdCrossings(unsigned long beforeDaily, unsigned long afterDaily,
                             unsigned long beforeWeekly, unsigned long afterWeekly,
                             uint16_t beforeStreak, uint16_t afterStreak) {
  // Required priority: Daily -> Weekly -> Streak.
  for (uint8_t i = 0; i < 5; i++)
    if (beforeDaily < DAILY_MEDAL_THRESHOLDS[i] && afterDaily >= DAILY_MEDAL_THRESHOLDS[i]) {
      char message[22]; snprintf(message, sizeof(message), "DAILY FOCUS MEDAL %u", i + 1);
      queueAchievement(ACH_DAILY, i); notificationAdd(BMO_NOTE_ACHIEVEMENT, "ACHIEVEMENT UNLOCKED!", message);
    }
  for (uint8_t i = 0; i < 5; i++)
    if (beforeWeekly < WEEKLY_MEDAL_THRESHOLDS[i] && afterWeekly >= WEEKLY_MEDAL_THRESHOLDS[i]) {
      char message[23]; snprintf(message, sizeof(message), "WEEKLY FOCUS MEDAL %u", i + 1);
      queueAchievement(ACH_WEEKLY, i); notificationAdd(BMO_NOTE_ACHIEVEMENT, "ACHIEVEMENT UNLOCKED!", message);
    }
  for (uint8_t i = 0; i < 6; i++)
    if (beforeStreak < STREAK_MEDAL_THRESHOLDS[i] && afterStreak >= STREAK_MEDAL_THRESHOLDS[i]) {
      char message[18]; snprintf(message, sizeof(message), "STREAK MEDAL %u", i + 1);
      queueAchievement(ACH_STREAK, i); notificationAdd(BMO_NOTE_ACHIEVEMENT, "ACHIEVEMENT UNLOCKED!", message);
    }
}

void qualifyStreakDate(int dateKey) {
  if (dateKey <= 0 || streakLastQualifiedDateKey == dateKey) return;
  if (streakLastQualifiedDateKey == 0) currentFocusStreak = 1;
  else {
    long gap = dateKeyToSerialDay(dateKey) - dateKeyToSerialDay(streakLastQualifiedDateKey);
    if (gap <= 0) return;
    currentFocusStreak = (gap == 1) ? (uint16_t)(currentFocusStreak + 1) : 1;
  }
  streakLastQualifiedDateKey = dateKey;
  if (currentFocusStreak > bestFocusStreak) bestFocusStreak = currentFocusStreak;
  char streakTitle[20];
  snprintf(streakTitle, sizeof(streakTitle), "%u-DAY STREAK!", currentFocusStreak);
  notificationAdd(BMO_NOTE_STREAK, streakTitle, "KEEP THE FOCUS GOING");
  dailyStudyDirty = true;
}

void appendPendingFocusSegment(unsigned long seconds) {
  if (seconds == 0) return;
  const uint64_t now = bmoMonotonicMillis();
  if (pendingFocusSegmentCount > 0) {
    PendingFocusSegment &last = pendingFocusSegments[pendingFocusSegmentCount - 1];
    if (now - last.endMonoMs <= 2500ULL) {
      last.endMonoMs = now;
      last.seconds += seconds;
      pendingBootFocusSeconds += seconds;
      unresolvedFocusSeconds += seconds;
      return;
    }
  }
  if (pendingFocusSegmentCount < MAX_PENDING_FOCUS_SEGMENTS) {
    PendingFocusSegment &seg = pendingFocusSegments[pendingFocusSegmentCount++];
    seg.endMonoMs = now;
    seg.seconds = seconds;
    const uint64_t durationMs = (uint64_t)seconds * 1000ULL;
    seg.startMonoMs = now >= durationMs ? now - durationMs : 0;
  } else {
    PendingFocusSegment &seg = pendingFocusSegments[MAX_PENDING_FOCUS_SEGMENTS - 1];
    seg.endMonoMs = now;
    seg.seconds += seconds;
  }
  pendingBootFocusSeconds += seconds;
  unresolvedFocusSeconds += seconds;
}

struct ReconcileDayBucket { int dateKey; int weekKey; unsigned long seconds; };
struct ReconcileWeekBucket { int weekKey; unsigned long pendingSeconds; };

void reconcilePendingFocusForCurrentBoot() {
  if (!masterClock.trusted || pendingFocusSegmentCount == 0 || pendingBootFocusSeconds == 0) return;
  const uint64_t nowUtcMs = bmoMasterClockUtcMillis();
  const uint64_t nowMonoMs = bmoMonotonicMillis();
  if (nowUtcMs < 1704067200000ULL) return;

  // Keep enough calendar buckets for long same-power offline runs. If an
  // extreme run exceeds this, only the portion we can place safely is
  // reconciled; the rest stays in unresolvedFocusSeconds rather than being
  // assigned to a guessed day.
  ReconcileDayBucket buckets[32] = {};
  uint8_t bucketCount = 0;
  unsigned long reconciledSeconds = 0;
  for (uint8_t i = 0; i < pendingFocusSegmentCount; i++) {
    const PendingFocusSegment &seg = pendingFocusSegments[i];
    const uint64_t ageMs = nowMonoMs >= seg.startMonoMs ? nowMonoMs - seg.startMonoMs : 0;
    time_t cursor = (time_t)((nowUtcMs - ageMs) / 1000ULL);
    unsigned long remain = seg.seconds;
    while (remain > 0 && bucketCount < 32) {
      struct tm local;
      localtime_r(&cursor, &local);
      int dayKey = dateKeyFromTm(local);
      int weekKey = weekKeyFromEpoch(cursor);
      struct tm next = local;
      next.tm_hour = 0; next.tm_min = 0; next.tm_sec = 0;
      next.tm_mday += 1; next.tm_isdst = -1;
      time_t nextMidnight = mktime(&next);
      unsigned long untilMidnight = nextMidnight > cursor ? (unsigned long)(nextMidnight - cursor) : remain;
      unsigned long chunk = min(remain, untilMidnight);
      uint8_t b = 0;
      for (; b < bucketCount; b++) if (buckets[b].dateKey == dayKey) break;
      if (b == bucketCount) {
        buckets[b] = {dayKey, weekKey, 0};
        bucketCount++;
      }
      buckets[b].seconds += chunk;
      reconciledSeconds += chunk;
      cursor += chunk;
      remain -= chunk;
    }
  }

  int currentDate = getCurrentDateKey();
  int currentWeek = getCurrentWeekKey();

  // Save the last trusted buckets before rotating them. This lets a pending
  // segment that belongs to the previously stored day/week combine with the
  // focus already saved for that same calendar period (important around
  // midnight/week rollover).
  int savedDateBefore = dailyStudyDateKey;
  unsigned long savedDailyBefore = dailyStudySeconds;
  int savedWeekBefore = weeklyStudyWeekKey;
  unsigned long savedWeeklyBefore = weeklyStudySeconds;

  // Rotate the visible Daily/Weekly buckets to the now-trusted calendar first,
  // but do not break a streak until recoverable pending sessions are applied.
  ensureDailyStudyDate(false);
  unsigned long beforeCurrentDaily = dailyStudySeconds;
  unsigned long beforeCurrentWeekly = weeklyStudySeconds;
  uint16_t beforeStreak = currentFocusStreak;

  bool dailyCrossed[5] = {false,false,false,false,false};
  bool weeklyCrossed[5] = {false,false,false,false,false};
  ReconcileWeekBucket weekBuckets[8] = {};
  uint8_t weekBucketCount = 0;

  for (uint8_t b = 0; b < bucketCount; b++) {
    unsigned long dayBefore = 0;
    unsigned long dayAfter = buckets[b].seconds;

    if (buckets[b].dateKey == currentDate) {
      dayBefore = dailyStudySeconds;
      dailyStudySeconds += buckets[b].seconds;
      if (dailyStudySeconds > 86400UL) dailyStudySeconds = 86400UL;
      dayAfter = dailyStudySeconds;
    } else if (buckets[b].dateKey == savedDateBefore && savedDateBefore != currentDate) {
      dayBefore = savedDailyBefore;
      dayAfter = min(86400UL, savedDailyBefore + buckets[b].seconds);
    }

    if (dayAfter > bestDayFocusSeconds) bestDayFocusSeconds = dayAfter;
    for (uint8_t i = 0; i < 5; i++) {
      if (dayBefore < DAILY_MEDAL_THRESHOLDS[i] && dayAfter >= DAILY_MEDAL_THRESHOLDS[i]) dailyCrossed[i] = true;
    }

    uint8_t wb = 0;
    for (; wb < weekBucketCount; wb++) if (weekBuckets[wb].weekKey == buckets[b].weekKey) break;
    if (wb == weekBucketCount && weekBucketCount < 8) {
      weekBuckets[wb] = {buckets[b].weekKey, 0};
      weekBucketCount++;
    }
    if (wb < weekBucketCount) weekBuckets[wb].pendingSeconds += buckets[b].seconds;

    if (dayAfter >= STREAK_DAY_SECONDS) qualifyStreakDate(buckets[b].dateKey);
  }

  // Apply the current week's pending total to the live tracker and evaluate
  // weekly achievements for every safely reconstructed week. For the one week
  // already stored in NVS, include its saved base before testing crossings.
  for (uint8_t wb = 0; wb < weekBucketCount; wb++) {
    unsigned long weekBefore = 0;
    if (weekBuckets[wb].weekKey == savedWeekBefore) weekBefore = savedWeeklyBefore;
    unsigned long weekAfter = weekBefore + weekBuckets[wb].pendingSeconds;

    if (weekBuckets[wb].weekKey == currentWeek) {
      // `weeklyStudySeconds` already contains the saved base if the stored week
      // is still current; otherwise ensureDailyStudyDate(false) reset it to 0.
      weeklyStudySeconds += weekBuckets[wb].pendingSeconds;
      weekBefore = beforeCurrentWeekly;
      weekAfter = weeklyStudySeconds;
    }

    for (uint8_t i = 0; i < 5; i++) {
      if (weekBefore < WEEKLY_MEDAL_THRESHOLDS[i] && weekAfter >= WEEKLY_MEDAL_THRESHOLDS[i]) weeklyCrossed[i] = true;
    }
  }

  // If the current day received no pending bucket, its normal before/after
  // crossing is simply empty. If it did, the per-day pass above already
  // caught it; this extra test makes the intent explicit and future-proof.
  for (uint8_t i = 0; i < 5; i++) {
    if (beforeCurrentDaily < DAILY_MEDAL_THRESHOLDS[i] && dailyStudySeconds >= DAILY_MEDAL_THRESHOLDS[i]) dailyCrossed[i] = true;
  }

  // Remove only the amount that was actually placed on a trusted calendar.
  // Any older cross-power or over-capacity amount remains deliberately
  // unresolved instead of being silently discarded or assigned falsely.
  if (unresolvedFocusSeconds >= reconciledSeconds) unresolvedFocusSeconds -= reconciledSeconds;
  else unresolvedFocusSeconds = 0;
  pendingBootFocusSeconds = 0;
  pendingFocusSegmentCount = 0;
  expireStreakForTrustedDate(currentDate);

  // Required unlock priority: every Daily medal first, then Weekly, then
  // Streak. This remains true even when NTP recovery unlocks several at once.
  for (uint8_t i = 0; i < 5; i++) if (dailyCrossed[i]) queueAchievement(ACH_DAILY, i);
  for (uint8_t i = 0; i < 5; i++) if (weeklyCrossed[i]) queueAchievement(ACH_WEEKLY, i);
  for (uint8_t i = 0; i < 6; i++) {
    if (beforeStreak < STREAK_MEDAL_THRESHOLDS[i] && currentFocusStreak >= STREAK_MEDAL_THRESHOLDS[i]) queueAchievement(ACH_STREAK, i);
  }
  dailyStudyDirty = true;
}

void updateStreakQualification() {
  if (!timeSynced || dailyStudySeconds < STREAK_DAY_SECONDS) return;
  int currentDateKey = getCurrentDateKey();
  if (currentDateKey == 0 || streakLastQualifiedDateKey == currentDateKey) return;
  qualifyStreakDate(currentDateKey);
}

// Progress Hub is included only after the established clock/date and legacy
// tracker helpers are available.  It keeps an independent versioned NVS store
// and mirrors new focus contributions without replacing legacy data.
#include "BmoProgressPortal.h"

void applyPendingFocusGoalIfReady() {
  if (!masterClock.trusted || pendingFocusGoalMinutes == 0) return;
  if (bmoProgressSetTodayGoal(pendingFocusGoalMinutes)) {
    pendingFocusGoalMinutes = 0;
    dailyStudyDirty = true;
  }
}

void addDailyStudySeconds(unsigned long seconds) {
  if (seconds == 0) return;

  // Lifetime data never depends on wall-clock trust.
  lifetimeFocusSeconds += seconds;
  bmoProgressAddFocus(seconds);
  if (bmoProgressConsumeGoalReached()) {
    notificationAdd(BMO_NOTE_DAILY_GOAL, "DAILY GOAL COMPLETE!", "NICE WORK TODAY");
  }
  const uint8_t newlyUnlocked = bmoProgressConsumeNewUnlockCount();
  for (uint8_t unlock = 0; unlock < newlyUnlocked; ++unlock) {
    char message[20]; snprintf(message, sizeof(message), "PROGRESS MEDAL %u", unlock + 1);
    notificationAdd(BMO_NOTE_ACHIEVEMENT, "ACHIEVEMENT UNLOCKED!", message);
  }
  dailyStudyDirty = true;

  if (!timeSynced) {
    appendPendingFocusSegment(seconds);
    return;
  }

  ensureDailyStudyDate();
  unsigned long beforeDaily = dailyStudySeconds;
  unsigned long beforeWeekly = weeklyStudySeconds;
  uint16_t beforeStreak = currentFocusStreak;

  dailyStudySeconds += seconds;
  if (dailyStudySeconds > 86400UL) dailyStudySeconds = 86400UL;
  weeklyStudySeconds += seconds;
  if (dailyStudySeconds > bestDayFocusSeconds) bestDayFocusSeconds = dailyStudySeconds;
  updateStreakQualification();
  queueThresholdCrossings(beforeDaily, dailyStudySeconds, beforeWeekly, weeklyStudySeconds,
                          beforeStreak, currentFocusStreak);
}


void addFocusSessionCount(unsigned long count) {
  if (count == 0) return;
  lifetimeSessionCount += count;
  bmoProgressAddCompletedSessions(count);
  dailyStudyDirty = true;
}

void recordFocusSessionStarted(unsigned long count) {
  if (count == 0) return;
  const time_t now = time(nullptr);
  if (now > 1704067200) lastFocusSessionStartedEpoch = (uint64_t)now;
  missYouSentForCurrentAbsence = false;
  prefs.begin(BMO_STORAGE_NAMESPACE, false);
  prefs.putULong64("focusOpen", lastFocusSessionStartedEpoch);
  prefs.putBool("missYou", false);
  prefs.end();
}

void serviceFocusAbsenceNotification() {
  if (!timeSynced || missYouSentForCurrentAbsence) return;
  const time_t now = time(nullptr);
  if (now <= 1704067200) return;
  // A newly configured BMO gets one seven-day grace period even if its owner
  // has never opened Focus before.  This baseline is written once, never on
  // every boot, so restarts cannot postpone the reminder.
  if (lastFocusSessionStartedEpoch == 0) {
    lastFocusSessionStartedEpoch = (uint64_t)now;
    prefs.begin(BMO_STORAGE_NAMESPACE, false); prefs.putULong64("focusOpen", lastFocusSessionStartedEpoch); prefs.end();
    return;
  }
  if ((uint64_t)now - lastFocusSessionStartedEpoch < 7ULL * 24ULL * 60ULL * 60ULL) return;
  notificationAdd(BMO_NOTE_MISS_YOU, "I MISS YOU!", "START A FOCUS SESSION SOON");
  missYouSentForCurrentAbsence = true;
  prefs.begin(BMO_STORAGE_NAMESPACE, false);
  prefs.putBool("missYou", true);
  prefs.end();
}


void serviceDailyStudyTracker() {
  if (timeSynced) {
    ensureDailyStudyDate();
    updateStreakQualification();
  }
  if (dailyStudyDirty && millis() - dailyStudyLastSave >= 60000UL) persistDailyStudyTotal();
  if (timeSynced && millis() - lastTimeAnchorSave >= TIME_ANCHOR_SAVE_MS) persistDailyStudyTotal();
  bmoProgressCommit();
}


void showBitmapFrame(const unsigned char* bitmap) {
  display.clearDisplay();
  // BMO's display is a lit blue field with black/off linework.  Approved
  // character assets encode only those black marks (1 bit = draw black).
  display.fillScreen(SH110X_WHITE);
  display.drawBitmap(0, 0, bitmap, SCREEN_WIDTH, SCREEN_HEIGHT, SH110X_BLACK);
  drawBackgroundWiFiStatus();
  display.display();
}


void drawMenu() {
  display.invertDisplay(false);
  display.clearDisplay();
  display.fillScreen(SH110X_WHITE);
  drawBmoUiText("BMO//HOME", 5, 3, SH110X_BLACK, 2, 2);
  drawBmoUiText("SYS:OK", 99, 6, SH110X_BLACK, 1, 1);
  display.drawFastHLine(4, 14, 120, SH110X_BLACK);
  for (int16_t x = 5; x < 124; x += 6) display.drawPixel(x, 16, SH110X_BLACK);

  // The approved HOME geometry stays unchanged: a fifth application scrolls
  // through the same four-row viewport instead of compressing its pixel type.
  const int16_t rowY[4] = {19, 28, 37, 46};
  if (menuIndex < menuFirstVisible) menuFirstVisible = menuIndex;
  if (menuIndex >= menuFirstVisible + 4) menuFirstVisible = menuIndex - 3;
  for (uint8_t slot = 0; slot < 4; ++slot) {
    const uint8_t i = menuFirstVisible + slot;
    if (i >= menuCount) break;
    const bool selected = i == menuIndex;
    const uint16_t ink = selected ? SH110X_WHITE : SH110X_BLACK;
    if (selected) {
      // y=17/26/35/44: clipped 9px rounded selection bar in the reference.
      display.fillRect(4, rowY[slot] - 2, 120, 9, SH110X_BLACK);
      display.fillRect(3, rowY[slot] - 1, 122, 7, SH110X_BLACK);
    }
    const int16_t iconY = slot == 0 ? 18 : (slot == 1 ? 26 : (slot == 2 ? 36 : 44));
    drawBmoMainMenuIcon(i, 7, iconY, ink);
    drawBmoUiText(menuItems[i], 23, rowY[slot], ink, 1, 2);
    if (i == 4 && notificationUnreadCount() > 0) display.fillCircle(108, rowY[slot] + 2, 1, ink);
    if (selected) drawBmoUiText(">", 116, rowY[slot], ink, 1, 1);
  }
  display.drawFastHLine(4, 55, 120, SH110X_BLACK);
  drawBmoUiText("TAP > NEXT", 16, 58, SH110X_BLACK);
  drawBmoUiText("HOLD > OPEN", 68, 58, SH110X_BLACK);
  display.display();
}


// Native 3x5 terminal face used by the approved BMO utility menus.
struct BmoUiGlyph { char character; uint8_t rows[5]; };
const BmoUiGlyph BMO_UI_FONT[] = {
  {'A', {0x2,0x5,0x7,0x5,0x5}}, {'B', {0x6,0x5,0x6,0x5,0x6}},
  {'C', {0x3,0x4,0x4,0x4,0x3}}, {'D', {0x6,0x5,0x5,0x5,0x6}},
  {'E', {0x7,0x4,0x6,0x4,0x7}}, {'F', {0x7,0x4,0x6,0x4,0x4}},
  {'G', {0x3,0x4,0x5,0x5,0x3}}, {'H', {0x5,0x5,0x7,0x5,0x5}},
  {'I', {0x7,0x2,0x2,0x2,0x7}}, {'J', {0x1,0x1,0x1,0x5,0x2}},
  {'K', {0x5,0x5,0x6,0x5,0x5}}, {'L', {0x4,0x4,0x4,0x4,0x7}},
  {'M', {0x5,0x7,0x7,0x5,0x5}}, {'N', {0x5,0x7,0x7,0x7,0x5}},
  {'O', {0x2,0x5,0x5,0x5,0x2}}, {'P', {0x6,0x5,0x6,0x4,0x4}},
  {'Q', {0x2,0x5,0x5,0x3,0x1}}, {'R', {0x6,0x5,0x6,0x5,0x5}},
  {'S', {0x3,0x4,0x2,0x1,0x6}}, {'T', {0x7,0x2,0x2,0x2,0x2}},
  {'U', {0x5,0x5,0x5,0x5,0x7}}, {'V', {0x5,0x5,0x5,0x5,0x2}},
  {'W', {0x5,0x5,0x7,0x7,0x5}}, {'X', {0x5,0x5,0x2,0x5,0x5}},
  {'Y', {0x5,0x5,0x2,0x2,0x2}}, {'Z', {0x7,0x1,0x2,0x4,0x7}},
  {'0', {0x7,0x5,0x5,0x5,0x7}}, {'1', {0x2,0x6,0x2,0x2,0x7}},
  {'2', {0x6,0x1,0x2,0x4,0x7}}, {'3', {0x6,0x1,0x2,0x1,0x6}},
  {'4', {0x5,0x5,0x7,0x1,0x1}}, {'5', {0x7,0x4,0x6,0x1,0x6}},
  {'6', {0x3,0x4,0x7,0x5,0x7}}, {'7', {0x7,0x1,0x2,0x2,0x2}},
  {'8', {0x7,0x5,0x7,0x5,0x7}}, {'9', {0x7,0x5,0x7,0x1,0x6}},
  {'/', {0x1,0x1,0x2,0x4,0x4}}, {'.', {0x0,0x0,0x0,0x0,0x2}},
  {':', {0x0,0x2,0x0,0x2,0x0}},
  {',', {0x0,0x0,0x0,0x2,0x4}}, {'\'', {0x2,0x2,0x0,0x0,0x0}},
  {'!', {0x2,0x2,0x2,0x0,0x2}},
  {'?', {0x6,0x1,0x2,0x0,0x2}},
  {'+', {0x0,0x2,0x7,0x2,0x0}},
  {'-', {0x0,0x0,0x7,0x0,0x0}}, {'>', {0x4,0x2,0x1,0x2,0x4}},
  {' ', {0x0,0x0,0x0,0x0,0x0}}
};
const size_t BMO_UI_FONT_COUNT = sizeof(BMO_UI_FONT) / sizeof(BMO_UI_FONT[0]);

uint8_t bmoUiGlyphRow(char character, uint8_t row) {
  if (character >= 'a' && character <= 'z') character -= ('a' - 'A');
  for (size_t index = 0; index < BMO_UI_FONT_COUNT; ++index) {
    if (BMO_UI_FONT[index].character == character) return BMO_UI_FONT[index].rows[row];
  }
  return 0;
}

int16_t bmoUiTextWidth(const char* text, uint8_t scale = 1, uint8_t spacing = 1) {
  const size_t length = strlen(text);
  return length == 0 ? 0 : (int16_t)(length * (3 * scale + spacing) - spacing);
}

void drawBmoUiText(const char* text, int16_t x, int16_t y, uint16_t color,
                   uint8_t scale, uint8_t spacing) {
  for (size_t index = 0; text[index] != '\0'; ++index) {
    for (uint8_t row = 0; row < 5; ++row) {
      const uint8_t bits = bmoUiGlyphRow(text[index], row);
      for (uint8_t column = 0; column < 3; ++column) {
        if (bits & (1 << (2 - column))) {
          display.fillRect(x + column * scale, y + row * scale, scale, scale, color);
        }
      }
    }
    x += 3 * scale + spacing;
  }
}

void drawBmoMainMenuIcon(uint8_t index, int16_t x, int16_t y, uint16_t color) {
  // Pixel-for-pixel HOME icons from the approved reference sheet.
  if (index == 0) {  // FOCUS folder, 9x7
    display.fillRect(x + 1, y, 4, 2, color);
    display.drawFastHLine(x, y + 2, 9, color);
    display.drawFastVLine(x, y + 3, 3, color);
    display.drawFastVLine(x + 8, y + 3, 3, color);
    display.drawFastHLine(x, y + 6, 9, color);
  } else if (index == 1 || index == 3) {  // PROGRESS / SETTINGS page, 6x8
    const int16_t px = x + 2;
    display.drawFastHLine(px, y, 6, color);
    display.drawPixel(px, y + 1, color);
    display.drawFastHLine(px + 4, y + 1, 2, color);
    display.drawFastVLine(px, y + 2, 5, color);
    display.drawFastVLine(px + 5, y + 2, 5, color);
    display.drawPixel(px + 2, y + 5, color);
    display.drawFastHLine(px, y + 7, 6, color);
  } else if (index == 2) {  // TOOLS case, 9x7
    display.fillRect(x + 1, y, 4, 2, color);
    display.drawFastHLine(x, y + 2, 9, color);
    display.drawFastVLine(x, y + 3, 3, color);
    display.drawFastVLine(x + 8, y + 3, 3, color);
    display.drawFastHLine(x, y + 6, 9, color);
  } else {  // NOTIFY.LOG: a compact BMO terminal bell, 9x8
    display.drawFastHLine(x + 2, y + 1, 5, color);
    display.drawFastVLine(x + 1, y + 3, 4, color);
    display.drawFastVLine(x + 7, y + 3, 4, color);
    display.drawPixel(x + 2, y + 2, color); display.drawPixel(x + 6, y + 2, color);
    display.drawFastHLine(x, y + 7, 9, color);
    display.drawPixel(x + 4, y + 8, color);
  }
}

void drawBmoToolsClockIcon(int16_t x, int16_t y, uint16_t color) {
  display.drawCircle(x + 5, y + 5, 5, color);
  display.drawLine(x + 5, y + 5, x + 5, y + 3, color);
  display.drawLine(x + 5, y + 5, x + 8, y + 6, color);
  display.drawPixel(x + 5, y + 5, color);
}

void drawBmoToolsScratchPadIcon(int16_t x, int16_t y, uint16_t color) {
  display.drawRect(x + 1, y + 1, 8, 10, color);
  display.drawFastHLine(x + 3, y + 4, 4, color);
  display.drawFastHLine(x + 3, y + 6, 4, color);
  display.drawLine(x + 6, y + 10, x + 11, y + 5, color);
  display.drawPixel(x + 11, y + 5, color);
}

void drawBmoPortalWifiIcon(int16_t x, int16_t y, uint16_t color) {
  // The approved compact, stepped Wi-Fi mark for this 128x64 layout.
  display.drawPixel(x + 4, y, color);
  display.drawFastHLine(x + 2, y + 1, 5, color);
  display.drawPixel(x + 1, y + 2, color);
  display.drawPixel(x + 7, y + 2, color);
  display.drawFastHLine(x + 3, y + 4, 3, color);
  display.drawPixel(x + 4, y + 6, color);
}

void drawBmoWifiPortalInstructions(bool canExit = true) {
  String accessPoint = getBmoApName();
  const int16_t cardX = 49;
  const int16_t cardW = 73;

  display.clearDisplay();
  display.fillScreen(SH110X_WHITE);
  drawBmoUiText("BMO//CONNECT", 5, 3, SH110X_BLACK, 2, 2);
  display.drawFastHLine(4, 14, 120, SH110X_BLACK);
  for (int16_t x = 5; x < 124; x += 6) display.drawPixel(x, 16, SH110X_BLACK);

  drawBmoUiText("1. JOIN", 7, 22, SH110X_BLACK);
  drawBmoPortalWifiIcon(37, 20, SH110X_BLACK);
  display.fillRect(cardX, 19, cardW, 10, SH110X_BLACK);
  const int16_t ssidX = cardX + (cardW - bmoUiTextWidth(accessPoint.c_str())) / 2;
  drawBmoUiText(accessPoint.c_str(), ssidX, 22, SH110X_WHITE);

  drawBmoUiText("2. OPEN", 7, 39, SH110X_BLACK);
  display.fillRect(cardX, 36, cardW, 10, SH110X_BLACK);
  drawBmoUiText("192.168.4.1", 54, 39, SH110X_WHITE);

  display.drawFastHLine(4, 54, 120, SH110X_BLACK);
  const char* footer = canExit ? "DOUBLE TAP > EXIT" : "OPEN ON PHONE";
  drawBmoUiText(footer, (128 - bmoUiTextWidth(footer)) / 2, 58, SH110X_BLACK);
  display.display();
}

void drawBmoToolsRow(uint8_t index, int16_t y, const char* label) {
  const bool selected = toolsMenuIndex == index;
  const uint16_t color = selected ? SH110X_WHITE : SH110X_BLACK;
  if (selected) {
    display.fillRect(3, y - 3, 122, 12, SH110X_BLACK);
    display.drawPixel(3, y - 3, SH110X_WHITE);
    display.drawPixel(124, y - 3, SH110X_WHITE);
    display.drawPixel(3, y + 8, SH110X_WHITE);
    display.drawPixel(124, y + 8, SH110X_WHITE);
  }
  if (index == 0) drawBmoToolsClockIcon(8, y - 2, color);
  else drawBmoToolsScratchPadIcon(8, y - 2, color);
  drawBmoUiText(label, 24, y, color);
  if (selected) drawBmoUiText(">", 116, y, color);
}

void drawToolsMenu() {
  // Approved BMO utility screen: blue-lit field, black marks, no extra UI.
  display.clearDisplay();
  display.fillScreen(SH110X_WHITE);
  drawBmoUiText("BMO//TOOLS", 5, 3, SH110X_BLACK, 2, 2);
  display.drawFastHLine(4, 14, 120, SH110X_BLACK);
  for (int16_t x = 5; x < 124; x += 6) display.drawPixel(x, 16, SH110X_BLACK);

  drawBmoToolsRow(0, 24, "CLOCK");
  drawBmoToolsRow(1, 40, "SCRATCH.PAD");

  display.drawFastHLine(4, 55, 120, SH110X_BLACK);
  const char* footer = "TAP > NEXT   HOLD > OPEN";
  drawBmoUiText(footer, (128 - bmoUiTextWidth(footer)) / 2, 58, SH110X_BLACK);
  display.display();
}


const uint8_t* progressBitmapAt(const uint8_t* const* list, uint8_t index) {
  return reinterpret_cast<const uint8_t*>(pgm_read_ptr(&list[index]));
}

void drawFocusTrackerTitle(const char* title) {
  display.setFont();
  display.setTextSize(1);
  display.setTextWrap(false);
  display.setTextColor(1);
  int16_t x = (SCREEN_WIDTH - (int16_t)strlen(title) * 6) / 2;
  if (x < 0) x = 0;
  display.setCursor(x, 0);
  display.print(title);
}

void drawFocusTrackerPageDots(uint8_t page) {
  const int16_t startX = 56;
  for (uint8_t i = 0; i < 3; i++) {
    int16_t x = startX + i * 8;
    if (i == page) display.fillCircle(x, 61, 2, 1);
    else display.drawCircle(x, 61, 1, 1);
  }
}

void formatFocusHoursMinutes(unsigned long seconds, char* out, size_t outSize) {
  unsigned long hours = seconds / 3600UL;
  unsigned long minutes = (seconds % 3600UL) / 60UL;
  snprintf(out, outSize, "%luH %02luM", hours, minutes);
}

void drawFocusTotalLarge(unsigned long seconds) {
  char totalText[16];
  formatFocusHoursMinutes(seconds, totalText, sizeof(totalText));
  display.setFont();
  display.setTextSize(2);
  display.setTextColor(1);
  int16_t width = (int16_t)strlen(totalText) * 12;
  int16_t x = (SCREEN_WIDTH - width) / 2;
  if (x < 0) x = 0;
  display.setCursor(x, 13);
  display.print(totalText);
  display.setTextSize(1);
}

void drawProgressMedalRow(const uint8_t* const* filled,
                          const uint8_t* const* outline,
                          const unsigned long* thresholds,
                          unsigned long progressSeconds) {
  const int16_t slotX[5] = {4, 29, 54, 79, 104};
  for (uint8_t i = 0; i < 5; i++) {
    const uint8_t* icon = progressBitmapAt(
      progressSeconds >= thresholds[i] ? filled : outline, i);
    display.drawBitmap(slotX[i], 35, icon,
                       BMO_PROGRESS_ICON_W, BMO_PROGRESS_ICON_H, 1);
  }
}

void drawFocusTrackerToday() {
  drawFocusTrackerTitle("TODAY");
  drawFocusTotalLarge(dailyStudySeconds);
  display.drawFastHLine(5, 31, 118, 1);
  drawProgressMedalRow(progress_daily_filled, progress_daily_outline,
                       DAILY_MEDAL_THRESHOLDS, dailyStudySeconds);
  drawFocusTrackerPageDots(0);
}

void drawFocusTrackerWeek() {
  drawFocusTrackerTitle("THIS WEEK");
  drawFocusTotalLarge(weeklyStudySeconds);
  display.drawFastHLine(5, 31, 118, 1);
  drawProgressMedalRow(progress_weekly_filled, progress_weekly_outline,
                       WEEKLY_MEDAL_THRESHOLDS, weeklyStudySeconds);
  drawFocusTrackerPageDots(1);
}

uint8_t currentStreakMedalIndex() {
  uint8_t index = 0;
  for (uint8_t i = 0; i < 6; i++) {
    if (currentFocusStreak >= STREAK_MEDAL_THRESHOLDS[i]) index = i;
  }
  return index;
}

void drawPicopixelRight(const char* text, int16_t rightX, int16_t baselineY) {
  int16_t x1, y1;
  uint16_t w, h;
  display.setFont(&Picopixel);
  display.setTextSize(1);
  display.getTextBounds(text, 0, baselineY, &x1, &y1, &w, &h);
  display.setCursor(rightX - (int16_t)w, baselineY);
  display.print(text);
}

void drawFocusTrackerAllTime() {
  drawFocusTrackerTitle("ALL TIME");

  uint8_t flameIndex = currentStreakMedalIndex();
  const uint8_t* flame = progressBitmapAt(
    currentFocusStreak > 0 ? progress_streak_filled : progress_streak_outline,
    flameIndex);
  display.drawBitmap(5, 11, flame, BMO_PROGRESS_ICON_W,
                     BMO_PROGRESS_ICON_H, 1);

  display.setFont();
  display.setTextSize(1);
  display.setTextColor(1);
  char streakText[20];
  snprintf(streakText, sizeof(streakText), "%u DAY STREAK", currentFocusStreak);
  display.setCursor(29, 15);
  display.print(streakText);

  display.drawFastHLine(5, 31, 118, 1);

  char value[16];
  display.setFont(&Picopixel);
  display.setTextSize(1);
  display.setCursor(5, 39);
  display.print("TOTAL MINS FOCUSED");
  snprintf(value, sizeof(value), "%lu", lifetimeFocusSeconds / 60UL);
  drawPicopixelRight(value, 123, 39);

  display.setCursor(5, 48);
  display.print("SESSIONS");
  snprintf(value, sizeof(value), "%lu", lifetimeSessionCount);
  drawPicopixelRight(value, 123, 48);

  display.setCursor(5, 56);
  display.print("BEST DAY");
  snprintf(value, sizeof(value), "%lu MIN", bestDayFocusSeconds / 60UL);
  drawPicopixelRight(value, 123, 56);

  drawFocusTrackerPageDots(2);
}

void drawFocusTracker() {
  ensureDailyStudyDate();
  display.clearDisplay();
  if (focusTrackerPage == 0) drawFocusTrackerToday();
  else if (focusTrackerPage == 1) drawFocusTrackerWeek();
  else drawFocusTrackerAllTime();
  display.display();
}


void drawFreeDrawInstructions() {
  drawBmoWifiPortalInstructions();
}

void drawFreeDrawBitmap() {
  display.clearDisplay();
  display.drawBitmap(0, 0, freeDrawBitmap, 128, 64, SH110X_WHITE);
  display.display();
}


void drawWebSettingsInstructions() {
  drawBmoWifiPortalInstructions();
}


const char* getDayText(int wday) {
  switch (wday) {
    case 0: return "SUN";
    case 1: return "MON";
    case 2: return "TUE";
    case 3: return "WED";
    case 4: return "THU";
    case 5: return "FRI";
    case 6: return "SAT";
  }
  return "---";
}

const char* getMonthText(int month) {
  static const char* months[] = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"
  };
  if (month < 0 || month > 11) return "---";
  return months[month];
}

bool clockIsDaytime(const struct tm &timeinfo) {
  if (weatherLoaded && (weatherIsDay == 0 || weatherIsDay == 1) &&
      weatherLastSuccess != 0 && millis() - weatherLastSuccess <= WEATHER_FRESH_MS) {
    return weatherIsDay == 1;
  }
  // Once weather is stale, the trusted local clock is the source of truth.
  return timeinfo.tm_hour >= 6 && timeinfo.tm_hour < 18;
}


void drawClockWifiIcon(int16_t x, int16_t y) {
  if (WiFi.status() != WL_CONNECTED) {
    display.drawLine(x, y, x + 8, y + 8, 1);
    display.drawLine(x + 1, y, x + 9, y + 8, 1);
    return;
  }

  // Tiny 11x8 Wi-Fi glyph designed for the 128x64 OLED.
  display.drawPixel(x + 5, y + 7, 1);
  display.drawLine(x + 3, y + 5, x + 5, y + 3, 1);
  display.drawLine(x + 5, y + 3, x + 7, y + 5, 1);
  display.drawLine(x + 1, y + 3, x + 5, y, 1);
  display.drawLine(x + 5, y, x + 9, y + 3, 1);
}

void drawClockSun(int16_t cx, int16_t cy) {
  display.drawCircle(cx, cy, 3, 1);
  display.drawPixel(cx, cy - 6, 1);
  display.drawPixel(cx, cy + 6, 1);
  display.drawPixel(cx - 6, cy, 1);
  display.drawPixel(cx + 6, cy, 1);
  display.drawPixel(cx - 4, cy - 4, 1);
  display.drawPixel(cx + 4, cy - 4, 1);
  display.drawPixel(cx - 4, cy + 4, 1);
  display.drawPixel(cx + 4, cy + 4, 1);
}

void drawClockMoon(int16_t cx, int16_t cy) {
  // White crescent carved with a black circle.
  display.fillCircle(cx, cy, 5, 1);
  display.fillCircle(cx + 3, cy - 2, 5, 0);
}

void drawClockSparkle(int16_t x, int16_t y) {
  display.drawPixel(x, y, 1);
  display.drawPixel(x - 1, y, 1);
  display.drawPixel(x + 1, y, 1);
  display.drawPixel(x, y - 1, 1);
  display.drawPixel(x, y + 1, 1);
}

void drawClockHorizon() {
  // Two sparse dotted waves; intentionally cheap to render and OLED-friendly.
  for (int16_t x = 0; x < 128; x += 2) {
    int16_t phase = x & 31;
    int16_t rise = phase < 16 ? phase : 31 - phase;
    int16_t y = 61 - rise / 8;
    display.drawPixel(x, y, 1);
    if ((x & 7) == 0 && y + 2 < 64) display.drawPixel(x, y + 2, 1);
  }
}

void drawNoWifiScreen() {
  display.clearDisplay();

  display.drawBitmap(45, 6, image_wifi_not_connected_bits, 38, 32, 1);

  if (millis() - wifiScrollTimer > 40) {
    wifiScrollTimer = millis();
    wifiScrollX--;
    if (wifiScrollX < -145) wifiScrollX = 128;
  }

  display.setTextColor(1);
  display.setTextWrap(false);
  display.setFont(&Petme8x8);
  display.setCursor(wifiScrollX, 52);
  display.print("WiFi is not connected");

  display.display();
}


void drawCenteredPicopixelLabel(const char* label, int16_t baselineY) {
  int16_t x1, y1;
  uint16_t textWidth, textHeight;
  display.getTextBounds(label, 0, baselineY, &x1, &y1, &textWidth, &textHeight);
  display.setCursor((SCREEN_WIDTH - textWidth) / 2 - x1, baselineY);
  display.print(label);
}

void drawGlobeLoading(const char* label) {
  globe_48_48_28f_frame = millis() / 42 % 28;
  display.clearDisplay();
  display.drawBitmap(40, 8, globe_48_48_28f_frames[globe_48_48_28f_frame], 48, 48, 1);
  display.setTextColor(1);
  display.setTextWrap(false);
  display.setFont(&Picopixel);
  drawCenteredPicopixelLabel(label, 62);
  display.display();
}

void drawCloudLoading(const char* label) {
  load_from_cloud_48_48_28f_frame = millis() / 42 % 28;
  display.clearDisplay();
  display.drawBitmap(40, 8, load_from_cloud_48_48_28f_frames[load_from_cloud_48_48_28f_frame], 48, 48, 1);
  display.setTextColor(1);
  display.setTextWrap(false);
  display.setFont(&Picopixel);
  display.setCursor(31, 62);
  display.print(label);
  display.display();
}


void drawClockLoading() {
  drawCloudLoading("SYNCING DATA");
}

void drawClockScreen() {
  struct tm timeinfo;

  if (!getLocalTime(&timeinfo, 10)) {
    drawNoWifiScreen();
    return;
  }

  int hour24 = timeinfo.tm_hour;
  bool isPM = hour24 >= 12;
  int hour12 = hour24 % 12;
  if (hour12 == 0) hour12 = 12;

  char timeText[8];
  if (use24HourClock) {
    sprintf(timeText, "%02d:%02d", hour24, timeinfo.tm_min);
  } else {
    sprintf(timeText, "%d:%02d", hour12, timeinfo.tm_min);
  }

  char secondsText[5];
  sprintf(secondsText, ":%02d", timeinfo.tm_sec);

  char dateText[16];
  sprintf(dateText, "%s %02d %s",
          getDayText(timeinfo.tm_wday),
          timeinfo.tm_mday,
          getMonthText(timeinfo.tm_mon));

  display.clearDisplay();
  display.setTextColor(1);
  display.setTextWrap(false);

  // Top status row: Wi-Fi left, live internet temperature right.
  drawClockWifiIcon(3, 1);

  display.setFont(&Petme8x8);
  char tempNumber[8];
  if (weatherLoaded) {
    sprintf(tempNumber, "%d", weatherTemp);
  } else {
    strcpy(tempNumber, "--");
  }

  int16_t tx1, ty1;
  uint16_t tw, th;
  display.getTextBounds(tempNumber, 0, 9, &tx1, &ty1, &tw, &th);
  int16_t tempX = 124 - (int16_t)tw - 10;
  if (tempX < 86) tempX = 86;
  display.setCursor(tempX, 9);
  display.print(tempNumber);
  display.drawCircle(tempX + tw + 3, 3, 1, 1);  // degree symbol
  display.setCursor(tempX + tw + 6, 9);
  display.print("C");

  // Main time. Reserve a narrow right column for seconds.
  display.setFont(&FreeSansBold18pt7b);
  int16_t x1, y1;
  uint16_t w, h;
  display.getTextBounds(timeText, 0, 35, &x1, &y1, &w, &h);
  int16_t mainX = (106 - (int16_t)w) / 2 - x1;
  if (mainX < 0) mainX = 0;
  display.setCursor(mainX, 35);
  display.print(timeText);

  display.setFont(&Picopixel);
  display.setCursor(106, 35);
  display.print(secondsText);

  if (!use24HourClock) {
    display.setCursor(110, 27);
    display.print(isPM ? "PM" : "AM");
  }

  // Date line, centered.
  display.setFont(&Petme8x8);
  int16_t dx1, dy1;
  uint16_t dw, dh;
  display.getTextBounds(dateText, 0, 48, &dx1, &dy1, &dw, &dh);
  display.setCursor((128 - (int16_t)dw) / 2 - dx1, 48);
  display.print(dateText);

  // Ambient lower strip: sun during daytime, moon at night.
  bool daytime = clockIsDaytime(timeinfo);
  if (daytime) {
    drawClockSun(11, 55);
  } else {
    drawClockMoon(11, 55);
    drawClockSparkle(27, 53);
    drawClockSparkle(48, 57);
    display.drawPixel(75, 53, 1);
    drawClockSparkle(101, 55);
    display.drawPixel(118, 52, 1);
  }

  drawClockHorizon();
  display.display();
}

int extractJsonInt(const String &body, const String &key, int fallback) {
  String pattern = "\"" + key + "\"";
  int searchFrom = 0;

  while (true) {
    int p = body.indexOf(pattern, searchFrom);
    if (p < 0) return fallback;

    p = body.indexOf(':', p);
    if (p < 0) return fallback;
    p++;

    while (p < body.length() && (body[p] == ' ' || body[p] == '"')) p++;
    if (p >= body.length()) return fallback;

    // If the matching key is from current_units rather than current values, skip it.
    if (!(isDigit(body[p]) || body[p] == '-')) {
      searchFrom = p + 1;
      continue;
    }

    int end = p;
    while (end < body.length() && (isDigit(body[end]) || body[end] == '-' || body[end] == '.')) {
      end++;
    }

    return round(body.substring(p, end).toFloat());
  }
}

void weatherFetchTask(void *parameter) {
  (void)parameter;
  bool valid = false;
  int nextTemp = weatherTemp;
  int nextCode = weatherCode;
  int nextIsDay = weatherIsDay;

  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    String url = "http://api.open-meteo.com/v1/forecast?latitude=";
    url += String(WEATHER_LAT, 4);
    url += "&longitude=";
    url += String(WEATHER_LON, 4);
    url += "&current=temperature_2m,weather_code,is_day";
    http.begin(url);
    http.setTimeout(3500);
    int code = http.GET();
    if (code == 200) {
      String body = http.getString();
      const int invalid = 32767;
      nextTemp = extractJsonInt(body, "temperature_2m", invalid);
      nextCode = extractJsonInt(body, "weather_code", invalid);
      nextIsDay = extractJsonInt(body, "is_day", invalid);
      valid = nextTemp != invalid && nextCode != invalid && (nextIsDay == 0 || nextIsDay == 1);
    }
    http.end();
  }

  weatherPendingTemp = nextTemp;
  weatherPendingCode = nextCode;
  weatherPendingIsDay = nextIsDay;
  weatherFetchResultValid = valid;
  weatherFetchResultReady = true;
  weatherFetchInProgress = false;
  vTaskDelete(nullptr);
}

void requestWeatherFetch() {
  if (WiFi.status() != WL_CONNECTED || weatherFetchInProgress) return;
  weatherFetchInProgress = true;
  weatherFetchResultReady = false;
  if (xTaskCreate(weatherFetchTask, "bmoWeather", 6144, nullptr, 1, nullptr) != pdPASS) {
    weatherFetchInProgress = false;
    lastWeatherFetch = millis();
  }
}

void serviceWeatherFetch() {
  if (!weatherFetchResultReady) return;
  weatherFetchResultReady = false;
  lastWeatherFetch = millis();
  if (weatherFetchResultValid) {
    weatherTemp = weatherPendingTemp;
    weatherCode = weatherPendingCode;
    weatherIsDay = weatherPendingIsDay;
    weatherLoaded = true;
    weatherLastSuccess = millis();
  }
}


bool tryConnectNetwork(const String &ssid, const String &pass, unsigned long timeoutMs = 7000) {
  if (ssid.length() == 0) return false;
  WiFi.mode(captivePortalActive ? WIFI_AP_STA : WIFI_STA);
  WiFi.disconnect(false, false);
  delay(80);
  WiFi.begin(ssid.c_str(), pass.c_str());
  unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < timeoutMs) {
    drawGlobeLoading("CONNECTING");
    delay(42);
  }
  return WiFi.status() == WL_CONNECTED;
}

void beginBackgroundWifiCandidate(int index) {
  if (index < 0 || index >= savedNetworkCount) return;
  backgroundWifiCandidate = index;
  WiFi.mode(captivePortalActive ? WIFI_AP_STA : WIFI_STA);
  WiFi.disconnect(false, false);
  WiFi.begin(savedNetworks[index].ssid.c_str(), savedNetworks[index].pass.c_str());
  backgroundWifiConnecting = true;
  backgroundWifiFailed = false;
  backgroundWifiStart = millis();
}


void startBackgroundWiFi(bool /* forceConnect */) {
  if (savedNetworkCount <= 0 || backgroundWifiConnecting) return;
  if (WiFi.status() == WL_CONNECTED) return;
  WiFi.setAutoReconnect(false);  // Bmo owns priority order explicitly.
  backgroundWifiCandidate = 0;
  backgroundWifiWasConnected = false;
  beginBackgroundWifiCandidate(0);
}


void processBackgroundWiFi() {
  bool connected = WiFi.status() == WL_CONNECTED;
  unsigned long now = millis();

  if (connected) {
    backgroundWifiConnecting = false;
    backgroundWifiFailed = false;
    if (!backgroundWifiWasConnected) {
      String current = WiFi.SSID();
      for (int i = 0; i < savedNetworkCount; i++) {
        if (savedNetworks[i].ssid == current) {
          selectedWifiIndex = i;
          if (savedSSID != current) {
            savedSSID = current;
            savedPASS = savedNetworks[i].pass;
            persistSavedNetworks();
          }
          break;
        }
      }
      backgroundWifiWasConnected = true;
    }
    return;
  }

  if (backgroundWifiWasConnected) {
    backgroundWifiWasConnected = false;
  }

  if (backgroundWifiConnecting) {
    if (now - backgroundWifiStart < BACKGROUND_WIFI_TIMEOUT) return;
    backgroundWifiConnecting = false;
    int next = backgroundWifiCandidate + 1;
    if (next < savedNetworkCount) {
      beginBackgroundWifiCandidate(next);
      return;
    }
    backgroundWifiFailed = true;
    return;
  }
}


void startTimeSync() {
  // Browser time is the authoritative anchor for this boot.  NTP is a
  // fallback, not a later source that silently rewrites a running timeline.
  if (masterClock.trusted) return;
  if (WiFi.status() != WL_CONNECTED) return;
  setenv("TZ", savedTZ.c_str(), 1);
  tzset();
  configTzTime(savedTZ.c_str(), "pool.ntp.org", "time.nist.gov");
  timeSyncRequested = true;
  // Crucially: do NOT set timeSynced here. It becomes trusted only after SNTP
  // reports a completed sync and the clock validates.
}

void serviceTimeManager() {
  if (timeSyncRequested &&
      sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED && clockValueIsValid()) {
    trustMasterClock((uint64_t)time(nullptr) * 1000ULL, BMO_CLOCK_NTP);
    applyPendingFocusGoalIfReady();
  }
}

void shutdownWifiRadio() {
  WiFi.softAPdisconnect(true);
  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_OFF);
  backgroundWifiConnecting = false;
  backgroundWifiWasConnected = false;
  backgroundWifiFailed = false;
}

void finishClockSyncSession(bool syncedThisSession) {
  if (clockSessionOwnsRadio && portalContext == PORTAL_NONE) shutdownWifiRadio();
  clockSessionOwnsRadio = false;
  clockSyncState = (syncedThisSession || timeSynced) ? CLOCK_SYNC_READY : CLOCK_SYNC_FAILED;
}

void startClockSyncSession() {
  clockWeatherRequested = false;
  clockSyncPhaseStartedAt = millis();
  clockSessionOwnsRadio = false;
  backgroundWifiFailed = false;

  if (masterClock.trusted) {
    clockSyncState = CLOCK_SYNC_READY;
    return;
  }

  if (WiFi.status() == WL_CONNECTED) {
    startTimeSync();
    clockSyncState = CLOCK_SYNC_NTP;
    return;
  }
  if (savedNetworkCount <= 0) {
    clockSyncState = timeSynced ? CLOCK_SYNC_READY : CLOCK_SYNC_FAILED;
    return;
  }
  clockSessionOwnsRadio = true;
  clockSyncState = CLOCK_SYNC_CONNECTING;
  startBackgroundWiFi(true);
}

void serviceClockSyncSession() {
  const unsigned long now = millis();
  if (clockSyncState == CLOCK_SYNC_CONNECTING) {
    if (WiFi.status() == WL_CONNECTED) {
      startTimeSync();
      clockSyncState = CLOCK_SYNC_NTP;
      clockSyncPhaseStartedAt = now;
      return;
    }
    if (backgroundWifiFailed || now - clockSyncPhaseStartedAt >= CLOCK_WIFI_TIMEOUT_MS) {
      finishClockSyncSession(false);
    }
    return;
  }

  if (clockSyncState == CLOCK_SYNC_NTP) {
    if (!timeSyncRequested && timeSynced) {
      // Weather is refreshed at most once per explicit Clock entry. Time is
      // never held hostage by a weather failure.
      if (!weatherLoaded || now - weatherLastSuccess >= WEATHER_FRESH_MS) {
        requestWeatherFetch();
        clockWeatherRequested = weatherFetchInProgress;
      }
      if (clockWeatherRequested) {
        clockSyncState = CLOCK_SYNC_WEATHER;
        clockSyncPhaseStartedAt = now;
      } else {
        finishClockSyncSession(true);
      }
      return;
    }
    if (now - clockSyncPhaseStartedAt >= CLOCK_NTP_TIMEOUT_MS) {
      timeSyncRequested = false;
      finishClockSyncSession(false);
    }
    return;
  }

  if (clockSyncState == CLOCK_SYNC_WEATHER && !weatherFetchInProgress) {
    finishClockSyncSession(true);
  }
}


void handleRoot();
void handleFreeDrawPost();
void handleCaptivePortal();

// The Scratch Pad UI is stored as compressed PROGMEM in BmoScratchPadWeb.h.

int hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void handleFreeDrawPost() {
  String body = server.arg("plain");
  if (body.length() != 2048) {
    server.send(400, "text/plain", "Invalid bitmap");
    return;
  }

  uint8_t nextBitmap[1024];
  for (int i = 0; i < 1024; i++) {
    const int high = hexNibble(body[i * 2]);
    const int low = hexNibble(body[i * 2 + 1]);
    if (high < 0 || low < 0) {
      server.send(400, "text/plain", "Bitmap must be 2048 ASCII hex characters");
      return;
    }
    nextBitmap[i] = (uint8_t)((high << 4) | low);
  }

  memcpy(freeDrawBitmap, nextBitmap, sizeof(freeDrawBitmap));
  freeDrawHasImage = true;
  drawFreeDrawBitmap();
  server.send(200, "text/plain", "OK");
}

String jsonEscape(String value) {
  value.replace("\\", "\\\\");
  value.replace("\"", "\\\"");
  value.replace("\n", "\\n");
  value.replace("\r", "\\r");
  value.replace("\t", "\\t");
  return value;
}

void sendJson(int statusCode, const String &body) {
  server.send(statusCode, "application/json", body);
}

#include "BmoRemoteUpdate.h"

void handleSettingsStatus() {
  bool connected = WiFi.status() == WL_CONNECTED;
  struct tm clockInfo;
  bool clockValid = timeSynced && getLocalTime(&clockInfo, 0) && clockInfo.tm_year >= 124;
  String response;
  response.reserve(768);
  response = "{\"connected\":";
  response += connected ? "true" : "false";
  response += ",\"current\":\"";
  response += connected ? jsonEscape(WiFi.SSID()) : "";
  response += "\",\"ip\":\"";
  response += connected ? WiFi.localIP().toString() : "";
  response += "\",\"rssi\":";
  response += connected ? String(WiFi.RSSI()) : String(-100);
  response += ",\"focusSeconds\":";
  response += String(lifetimeFocusSeconds);
  response += ",\"name\":\"";
  response += jsonEscape(userName);
  response += ",\"time24Hour\":";
  response += use24HourClock ? "true" : "false";
  response += ",\"timeZone\":\"";
  response += jsonEscape(savedTZName);
  response += "\",\"timeValid\":";
  response += clockValid ? "true" : "false";
  response += ",\"hour\":";
  response += clockValid ? String(clockInfo.tm_hour) : String(0);
  response += ",\"minute\":";
  response += clockValid ? String(clockInfo.tm_min) : String(0);
  response += ",\"deviceId\":\"";
  response += getDeviceId();
  response += "\",\"firmware\":\"" BMO_FIRMWARE_VERSION "\"";
  response += ",\"notificationsUnread\":";
  response += String(notificationUnreadCount());
  response += ",\"saved\":[";
  for (int i = 0; i < savedNetworkCount; i++) {
    if (i > 0) response += ",";
    response += "\"";
    response += jsonEscape(savedNetworks[i].ssid);
    response += "\"";
  }
  response += "]}";
  sendJson(200, response);
}

void handleSystemUpdatesStatus() {
  sendJson(200, remoteStatusJson());
}

void handleSystemUpdatesCheck() {
  if (!remoteIsConfigured()) {
    sendJson(409, "{\"error\":\"Remote service is not factory provisioned\"}");
    return;
  }
  remoteRequestCheck(true);
  sendJson(202, "{\"ok\":true,\"message\":\"BMO is checking now\"}");
}

void handleSystemUpdatesInstall() {
  if (remotePendingVersion.length() == 0 || remotePendingUrl.length() == 0) {
    sendJson(409, "{\"error\":\"No verified update is ready\"}");
    return;
  }
  remoteQueueInstall();
  sendJson(202, "{\"ok\":true,\"message\":\"Installing update\"}");
}

void handleSettingsScan() {
  int scanCount = WiFi.scanNetworks(false, true);
  String response = "{\"networks\":[";
  response.reserve(256 + max(scanCount, 0) * 96);
  bool wroteNetwork = false;
  for (int i = 0; i < scanCount; i++) {
    String ssid = WiFi.SSID(i);
    if (ssid.length() == 0) continue;

    bool duplicate = false;
    for (int j = 0; j < i; j++) {
      if (WiFi.SSID(j) == ssid) {
        duplicate = true;
        break;
      }
    }
    if (duplicate) continue;

    if (wroteNetwork) response += ",";
    wroteNetwork = true;
    response += "{\"name\":\"";
    response += jsonEscape(ssid);
    response += "\",\"rssi\":";
    response += String(WiFi.RSSI(i));
    response += ",\"secure\":";
    response += WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "false" : "true";
    response += "}";
  }
  WiFi.scanDelete();
  response += "]}";
  sendJson(200, response);
}

void handleSettingsConnect() {
  String ssid = server.arg("ssid");
  String pass = server.arg("pass");
  bool shouldSave = server.arg("save") != "0";

  if (ssid.length() == 0) {
    sendJson(400, "{\"error\":\"Network name is required\"}");
    return;
  }
  if (pass.length() > 0 && pass.length() < 8) {
    sendJson(400, "{\"error\":\"Wi-Fi password must be at least 8 characters\"}");
    return;
  }

  bool connected = tryConnectNetwork(ssid, pass, 15000);
  if (settingsPortalActive) drawWebSettingsInstructions();
  if (!connected) {
    sendJson(503, "{\"error\":\"Could not connect. Check the password and try again\"}");
    return;
  }

  if (shouldSave) {
    saveNetwork(ssid, pass);
  } else {
    savedSSID = ssid;
    savedPASS = pass;
  }
  backgroundWifiConnecting = false;
  backgroundWifiFailed = false;
  backgroundWifiWasConnected = true;
  sendJson(200, "{\"ok\":true}");
}

void handleSettingsDeleteNetwork() {
  String ssid = server.arg("ssid");
  if (ssid.length() == 0) {
    sendJson(400, "{\"error\":\"Network name is required\"}");
    return;
  }
  if (!deleteSavedNetwork(ssid)) {
    sendJson(404, "{\"error\":\"Saved network not found\"}");
    return;
  }
  sendJson(200, "{\"ok\":true}");
}

void handleSettingsReorderNetwork() {
  int from = server.arg("from").toInt();
  int to = server.arg("to").toInt();
  if (from < 0 || to < 0 || from >= savedNetworkCount || to >= savedNetworkCount) {
    sendJson(400, "{\"error\":\"Invalid network order\"}");
    return;
  }

  SavedNetwork moved = savedNetworks[from];
  if (from < to) {
    for (int i = from; i < to; i++) savedNetworks[i] = savedNetworks[i + 1];
  } else if (from > to) {
    for (int i = from; i > to; i--) savedNetworks[i] = savedNetworks[i - 1];
  }
  savedNetworks[to] = moved;

  selectedWifiIndex = 0;
  for (int i = 0; i < savedNetworkCount; i++) {
    if (savedNetworks[i].ssid == savedSSID) {
      selectedWifiIndex = i;
      break;
    }
  }
  persistSavedNetworks();
  sendJson(200, "{\"ok\":true}");
}

void handleSystemSettings() {
  String name = server.arg("name");
  String timeFormat = server.arg("format");
  String tzName = server.arg("tz");

  name.trim();
  if (name.length() == 0) {
    sendJson(400, "{\"error\":\"Name is required\"}");
    return;
  }
  if (name.length() > 10) name = name.substring(0, 10);
  if (timeFormat != "12" && timeFormat != "24") {
    sendJson(400, "{\"error\":\"Invalid time format\"}");
    return;
  }

  userName = name;
  use24HourClock = timeFormat == "24";
  if (tzName.length() == 0) tzName = "Africa/Cairo";
  savedTZName = tzName;
  savedTZ = tzToPosix(tzName);
  setenv("TZ", savedTZ.c_str(), 1);
  tzset();

  prefs.begin(BMO_STORAGE_NAMESPACE, false);
  prefs.putString("name", userName);
  prefs.putBool("time24", use24HourClock);
  prefs.putString("tzName", savedTZName);
  prefs.putString("tz", savedTZ);
  prefs.end();
  sendJson(200, "{\"ok\":true}");
}

void handleSystemRestart() {
  sendJson(200, "{\"ok\":true,\"restarting\":true}");
  delay(350);
  ESP.restart();
}

void handleSettingsFocusReset() {
  dailyStudySeconds = 0;
  weeklyStudySeconds = 0;
  lifetimeFocusSeconds = 0;
  bestDayFocusSeconds = 0;
  lifetimeSessionCount = 0;
  dailyStudyMillisRemainder = 0;
  pendingFocusSegmentCount = 0;
  pendingBootFocusSeconds = 0;
  unresolvedFocusSeconds = 0;
  dailyStudyDateKey = timeSynced ? getCurrentDateKey() : 0;
  weeklyStudyWeekKey = timeSynced ? getCurrentWeekKey() : 0;
  currentFocusStreak = 0;
  bestFocusStreak = 0;
  streakLastQualifiedDateKey = 0;
  achievementQueueHead = achievementQueueTail = achievementQueueCount = 0;
  achievementAnimationActive = false;
  achievementFinalHoldActive = false;
  achievementFinalHoldStartedAt = 0;
  dailyStudyDirty = true;
  bmoProgressResetRecord();
  bmoProgressCommit(true);
  persistDailyStudyTotal();
  sendJson(200, "{\"ok\":true}");
}


void handleSettingsFactoryReset() {
  if (server.arg("confirmation") != "RESET") {
    sendJson(400, "{\"error\":\"Type RESET to confirm\"}");
    return;
  }

  sendJson(200, "{\"ok\":true,\"restarting\":true}");
  delay(350);
  prefs.begin(BMO_STORAGE_NAMESPACE, false);
  prefs.clear();
  prefs.end();
  bmoProgressFactoryReset();
  delay(150);
  ESP.restart();
}


void handleFirstSetupPortalOpened() {
  firstSetupPortalOpened = true;
  sendJson(200, "{\"ok\":true}");
}

void handleFirstSetupComplete() {
  String name = server.arg("name");
  String timeFormat = server.arg("format");
  name.trim();

  // Name is the ONLY required onboarding field.
  if (name.length() == 0) {
    sendJson(400, "{\"error\":\"Name is required\"}");
    return;
  }
  if (name.length() > 10) name = name.substring(0, 10);

  if (timeFormat != "12" && timeFormat != "24") timeFormat = "24";

  userName = name;
  use24HourClock = timeFormat == "24";

  savedTZName = "Africa/Cairo";
  savedTZ = tzToPosix(savedTZName);

  prefs.begin(BMO_STORAGE_NAMESPACE, false);
  prefs.putBool("configured", true);
  prefs.putString("name", userName);
  prefs.putBool("time24", use24HourClock);
  prefs.putString("tzName", savedTZName);
  prefs.putString("tz", savedTZ);

  // Clean up obsolete test-build location preferences.
  prefs.remove("weatherLocSet");
  prefs.remove("city");
  prefs.remove("weatherLat");
  prefs.remove("weatherLon");
  prefs.end();

  isConfigured = true;
  weatherLoaded = false;
  weatherIsDay = -1;
  lastWeatherFetch = 0;
  firstSetupCompleteRequested = true;
  sendJson(200, "{\"ok\":true}");
}

void handleFocusBrowserTime() {
  const String body = server.arg("plain");
  int64_t epochMs = 0;
  String timezoneName;
  if (body.length() == 0 || body.length() > 512 ||
      (!bmoJsonInteger(body, "epoch_ms", epochMs) && !bmoJsonInteger(body, "unix_ms", epochMs)) ||
      epochMs < 1704067200000LL || epochMs > 4102444800000LL) {
    sendJson(422, "{\"ok\":false,\"message\":\"Invalid browser time\"}");
    return;
  }
  bmoJsonString(body, "timezone", timezoneName);  // Unsupported zones preserve the saved zone.
  // NTP, if this boot already obtained it through the Clock flow, remains the
  // higher-confidence anchor. Browser time establishes trust only when no
  // such anchor exists; it never rewinds a running NTP timeline.
  if (!masterClock.trusted || masterClock.source != BMO_CLOCK_NTP) {
    applyBrowserTimezoneIfSupported(timezoneName);
    trustMasterClock((uint64_t)epochMs, BMO_CLOCK_BROWSER);
  }
  applyPendingFocusGoalIfReady();

  // A previously completed daily check-in must not flash the goal UI again
  // after a reboot; browser time lets us verify its actual local date first.
  if (bmoProgressTodayHasGoal()) {
    focusGoalBootstrapComplete = true;
    focusGoalSyncState = FOCUS_GOAL_SYNC_CLOSE_PORTAL;
    focusGoalSyncPhaseStartedAt = millis();
  }
  sendJson(200, "{\"ok\":true,\"source\":\"browser\"}");
}

void handleDailyGoalSave() {
  const String body = server.arg("plain");
  int64_t goalMinutes = 0;
  String browserDate;
  if (body.length() == 0 || body.length() > 512 ||
      !bmoJsonInteger(body, "goal_minutes", goalMinutes) ||
      !bmoJsonString(body, "local_date", browserDate) ||
      goalMinutes < 30 || goalMinutes > 720 || (goalMinutes % 30) != 0) {
    sendJson(422, "{\"ok\":false,\"message\":\"Goal must be 30 to 720 minutes in 30-minute steps\"}");
    return;
  }
  // The browser date is required for UI compatibility but is never used for
  // accounting. BMO derives today's date only from its trusted master clock.
  if (!masterClock.trusted || !getCurrentDateKey()) {
    sendJson(409, "{\"ok\":false,\"message\":\"BMO time is still syncing. Please try again.\"}");
    return;
  }
  if (!bmoProgressSetTodayGoal((uint16_t)goalMinutes)) {
    sendJson(409, "{\"ok\":false,\"message\":\"Today's goal is locked after focus has started.\"}");
    return;
  }
  focusGoalBootstrapComplete = true;
  focusGoalSyncState = FOCUS_GOAL_SYNC_CLOSE_PORTAL;
  focusGoalSyncPhaseStartedAt = millis();
  sendJson(200, "{\"ok\":true,\"redirect_url\":\"/\"}");
}

void markPortalUserActivity() {
  if (portalContext == PORTAL_SETTINGS || portalContext == PORTAL_SCRATCH ||
      portalContext == PORTAL_PROGRESS || portalContext == PORTAL_FOCUS_GOAL) portalLastUserActivity = millis();
}

bool portalAllows(PortalContext a, PortalContext b = PORTAL_NONE) {
  return portalContext == a || (b != PORTAL_NONE && portalContext == b);
}

bool requirePortal(PortalContext a, PortalContext b = PORTAL_NONE, bool activity = true) {
  if (!portalAllows(a, b)) {
    server.send(404, "text/plain", "Not available in this Bmo mode");
    return false;
  }
  if (activity) markPortalUserActivity();
  return true;
}

void closeActivePortalAndReturn() {
  AppMode target = portalReturnMode;
  if (target == SETTINGS_PORTAL_MODE || target == FREE_DRAW_MODE || target == CONFIG_MODE) {
    target = MENU_MODE;
  }
  if (portalContext == PORTAL_FOCUS_GOAL) {
    // Explicit physical exit is an intentional offline opt-out for this boot.
    focusGoalBootstrapComplete = true;
    pendingFocusGoalMinutes = 0;
    focusGoalSyncState = FOCUS_GOAL_SYNC_IDLE;
  }
  stopCaptivePortal();
  shutdownWifiRadio();
  // A portal exit explicitly powers down radio activity.  In particular, do
  // not let the background STA retry immediately after an AP-only session.
  backgroundWifiConnecting = false;
  backgroundWifiWasConnected = false;
  backgroundWifiFailed = false;
  portalContext = PORTAL_NONE;
  settingsPortalActive = false;
  freeDrawModeActive = false;
  changeMode(target);
}

void servicePortalTimeout() {
  if (portalContext != PORTAL_SETTINGS && portalContext != PORTAL_SCRATCH &&
      portalContext != PORTAL_PROGRESS && portalContext != PORTAL_FOCUS_GOAL) return;
  if (portalLastUserActivity == 0) portalLastUserActivity = millis();
  const unsigned long limit = portalContext == PORTAL_PROGRESS ? 5UL * 60UL * 1000UL : PORTAL_INACTIVITY_TIMEOUT_MS;
  // Never time out a Progress Portal while a phone is still associated.
  if (WiFi.softAPgetStationNum() == 0 && millis() - portalLastUserActivity >= limit) closeActivePortalAndReturn();
}

void setupWebServerRoutes() {
  if (webServerRoutesReady) return;
  server.on("/", HTTP_GET, [](){ markPortalUserActivity(); handleRoot(); });
  server.on("/portal", HTTP_GET, [](){ markPortalUserActivity(); handleRoot(); });

  auto captive = [](){ if (portalContext == PORTAL_NONE) server.send(404, "text/plain", "Not found"); else handleCaptivePortal(); };
  server.on("/hotspot-detect.html", HTTP_GET, captive);
  server.on("/library/test/success.html", HTTP_GET, captive);
  server.on("/success.html", HTTP_GET, captive);
  server.on("/canonical.html", HTTP_GET, captive);
  server.on("/generate_204", HTTP_GET, captive);
  server.on("/gen_204", HTTP_GET, captive);
  server.on("/connecttest.txt", HTTP_GET, captive);
  server.on("/ncsi.txt", HTTP_GET, captive);
  server.on("/fwlink", HTTP_GET, captive);
  server.on("/api/portal/activity", HTTP_POST, [](){
    if (portalContext == PORTAL_SETTINGS || portalContext == PORTAL_SCRATCH ||
        portalContext == PORTAL_PROGRESS || portalContext == PORTAL_FOCUS_GOAL) {
      markPortalUserActivity(); server.send(204, "text/plain", "");
    } else server.send(404, "text/plain", "Not available");
  });
  server.on("/api/v1/time/browser", HTTP_POST, [](){
    if (requirePortal(PORTAL_FOCUS_GOAL)) handleFocusBrowserTime();
  });
  server.on("/api/v1/daily-goal", HTTP_POST, [](){
    if (requirePortal(PORTAL_FOCUS_GOAL)) handleDailyGoalSave();
  });
  server.on("/assets/fonts/dynapuff-bold.woff2", HTTP_GET, [](){
    if (!requirePortal(PORTAL_FOCUS_GOAL)) return;
    server.sendHeader("Cache-Control", "public, max-age=86400");
    server.send_P(200, "font/woff2", reinterpret_cast<PGM_P>(BMO_PROGRESS_DYNAPUFF_WOFF2), BMO_PROGRESS_DYNAPUFF_WOFF2_LEN);
  });
  server.on("/assets/fonts/baloo2-variable.woff2", HTTP_GET, [](){
    if (!requirePortal(PORTAL_FOCUS_GOAL)) return;
    server.sendHeader("Cache-Control", "public, max-age=86400");
    server.send_P(200, "font/woff2", reinterpret_cast<PGM_P>(BMO_PROGRESS_BALOO2_WOFF2), BMO_PROGRESS_BALOO2_WOFF2_LEN);
  });
  server.on("/api/v1/progress/snapshot", HTTP_GET, [](){ if (requirePortal(PORTAL_PROGRESS, PORTAL_NONE)) handleBmoProgressSnapshot(); });
  server.on("/api/v1/goal/today", HTTP_PUT, [](){ if (requirePortal(PORTAL_PROGRESS, PORTAL_NONE)) handleBmoProgressGoal(); });
  server.on("/api/v1/health", HTTP_GET, [](){ if (requirePortal(PORTAL_PROGRESS, PORTAL_NONE)) handleBmoProgressHealth(); });
  server.on("/app.js", HTTP_GET, [](){ if (requirePortal(PORTAL_PROGRESS, PORTAL_NONE)) bmoProgressServeStatic("/app.js"); });
  server.on("/achievements.json", HTTP_GET, [](){ if (requirePortal(PORTAL_PROGRESS, PORTAL_NONE)) bmoProgressServeStatic("/achievements.json"); });
  server.on("/assets/DynaPuff.woff2", HTTP_GET, [](){ if (requirePortal(PORTAL_PROGRESS, PORTAL_NONE)) bmoProgressServeStatic("/assets/DynaPuff.woff2"); });
  server.on("/assets/Baloo2.woff2", HTTP_GET, [](){ if (requirePortal(PORTAL_PROGRESS, PORTAL_NONE)) bmoProgressServeStatic("/assets/Baloo2.woff2"); });
  server.on("/api/status", HTTP_GET, [](){ if (requirePortal(PORTAL_SETTINGS, PORTAL_FIRST_SETUP, false)) handleSettingsStatus(); });
  server.on("/api/setup/portal-opened", HTTP_POST, [](){ if (requirePortal(PORTAL_FIRST_SETUP, PORTAL_NONE, false)) handleFirstSetupPortalOpened(); });
  server.on("/api/setup/complete", HTTP_POST, [](){ if (requirePortal(PORTAL_FIRST_SETUP)) handleFirstSetupComplete(); });
  server.on("/api/wifi/scan", HTTP_GET, [](){ if (requirePortal(PORTAL_SETTINGS, PORTAL_FIRST_SETUP)) handleSettingsScan(); });
  server.on("/api/wifi/connect", HTTP_POST, [](){ if (requirePortal(PORTAL_SETTINGS, PORTAL_FIRST_SETUP)) handleSettingsConnect(); });
  server.on("/api/wifi/delete", HTTP_POST, [](){ if (requirePortal(PORTAL_SETTINGS)) handleSettingsDeleteNetwork(); });
  server.on("/api/wifi/reorder", HTTP_POST, [](){ if (requirePortal(PORTAL_SETTINGS)) handleSettingsReorderNetwork(); });
  server.on("/api/system/settings", HTTP_POST, [](){ if (requirePortal(PORTAL_SETTINGS)) handleSystemSettings(); });
  server.on("/api/system/updates", HTTP_GET, [](){ if (requirePortal(PORTAL_SETTINGS)) handleSystemUpdatesStatus(); });
  server.on("/api/system/updates/check", HTTP_POST, [](){ if (requirePortal(PORTAL_SETTINGS)) handleSystemUpdatesCheck(); });
  server.on("/api/system/updates/install", HTTP_POST, [](){ if (requirePortal(PORTAL_SETTINGS)) handleSystemUpdatesInstall(); });
  server.on("/api/system/restart", HTTP_POST, [](){ if (requirePortal(PORTAL_SETTINGS)) handleSystemRestart(); });
  server.on("/api/reset/focus", HTTP_POST, [](){ if (requirePortal(PORTAL_SETTINGS)) handleSettingsFocusReset(); });
  server.on("/api/reset/factory", HTTP_POST, [](){ if (requirePortal(PORTAL_SETTINGS)) handleSettingsFactoryReset(); });
  server.on("/draw", HTTP_POST, [](){ if (requirePortal(PORTAL_SCRATCH)) handleFreeDrawPost(); });
  server.onNotFound([](){
    if (portalContext == PORTAL_PROGRESS && (server.uri().startsWith("/api/") || server.uri().startsWith("/assets/"))) server.send(404, "text/plain", "Not found");
    else if (portalContext != PORTAL_NONE) handleCaptivePortal();
    else server.send(404, "text/plain", "Not found");
  });
  webServerRoutesReady = true;
}


void startCaptivePortal() {
  dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
  dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());
  captivePortalActive = true;
}

void stopCaptivePortal() {
  if (captivePortalActive) {
    dnsServer.stop();
    captivePortalActive = false;
  }
}

void processCaptivePortal() {
  if (captivePortalActive) {
    dnsServer.processNextRequest();
  }
}

void handleCaptivePortal() {
  String target = "http://";
  target += WiFi.softAPIP().toString();
  target += "/";
  server.sendHeader("Location", target, true);
  server.sendHeader("Cache-Control", "no-store");
  server.send(302, "text/plain", "Open BMO Portal");
}

void beginBmoWebServer() {
  setupWebServerRoutes();

  // Boot-safety guard:
  // NetworkServer must not be started before the ESP32 network stack exists.
  // This matters when Bmo is configured but Wi-Fi is optional / disabled,
  // because startBackgroundWiFi() can intentionally return without WiFi.mode().
  if (WiFi.getMode() == WIFI_MODE_NULL) {
    Serial.println("Web server skipped: WiFi stack is OFF");
    return;
  }

  if (!webServerStarted) {
    server.begin();
    webServerStarted = true;
  }
}

void handleRoot() {
  if (portalContext == PORTAL_SCRATCH) {
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "text/html", reinterpret_cast<PGM_P>(BMO_SCRATCH_PAD_HTML_GZ), BMO_SCRATCH_PAD_HTML_GZ_LEN);
    return;
  }
  if (portalContext == PORTAL_SETTINGS) {
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "text/html", reinterpret_cast<PGM_P>(BMO_SETTINGS_HTML_GZ), BMO_SETTINGS_HTML_GZ_LEN);
    return;
  }
  if (portalContext == PORTAL_FIRST_SETUP) {
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "text/html", reinterpret_cast<PGM_P>(BMO_FIRST_SETUP_HTML_GZ), BMO_FIRST_SETUP_HTML_GZ_LEN);
    return;
  }
  if (portalContext == PORTAL_PROGRESS) {
    bmoProgressServeGzip(BMO_PROGRESS_HTML_GZ, BMO_PROGRESS_HTML_GZ_LEN, "text/html");
    return;
  }
  if (portalContext == PORTAL_FOCUS_GOAL) {
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "text/html; charset=utf-8", reinterpret_cast<PGM_P>(BMO_DAILY_GOAL_HTML_GZ), BMO_DAILY_GOAL_HTML_GZ_LEN);
    return;
  }
  server.send(404, "text/plain", "No Bmo portal is active");
}

void drawBmoProgressPortalInstructions() {
  const String accessPoint = getBmoProgressApName();
  display.clearDisplay(); display.fillScreen(SH110X_WHITE);
  drawBmoUiText("BMO//PROGRESS", 5, 3, SH110X_BLACK, 2, 2);
  display.drawFastHLine(4, 14, 120, SH110X_BLACK);
  drawBmoUiText("JOIN", 7, 22, SH110X_BLACK); drawBmoPortalWifiIcon(34, 20, SH110X_BLACK);
  display.fillRect(45, 19, 78, 10, SH110X_BLACK);
  drawBmoUiText(accessPoint.c_str(), 48, 22, SH110X_WHITE);
  drawBmoUiText("OPEN", 7, 40, SH110X_BLACK);
  display.fillRect(45, 36, 78, 10, SH110X_BLACK);
  drawBmoUiText("192.168.4.1", 56, 39, SH110X_WHITE);
  display.drawFastHLine(4, 55, 120, SH110X_BLACK);
  drawBmoUiText("DOUBLE TAP > EXIT", 27, 58, SH110X_BLACK); display.display();
}

void startProgressPortal() {
  // Separate, on-demand AP owner; provisioning Wi-Fi and saved STA records
  // stay intact and reconnect only after the portal closes.
  portalReturnMode = MENU_MODE;
  portalContext = PORTAL_PROGRESS;
  portalLastUserActivity = millis();
  settingsPortalActive = false;
  WiFi.mode(WIFI_AP);
  IPAddress portalIP(192, 168, 4, 1), portalMask(255, 255, 255, 0);
  WiFi.softAPConfig(portalIP, portalIP, portalMask);
  const String ap = getBmoProgressApName();
  WiFi.softAP(ap.c_str());
  startCaptivePortal(); beginBmoWebServer();
  appMode = SETTINGS_PORTAL_MODE;
  drawBmoProgressPortalInstructions();
}

void drawFocusGoalPortalInstructions() {
  const String accessPoint = getBmoApName();
  display.clearDisplay(); display.fillScreen(SH110X_WHITE);
  drawBmoUiText("BMO//FOCUS", 10, 3, SH110X_BLACK, 2, 2);
  display.drawFastHLine(4, 14, 120, SH110X_BLACK);
  drawBmoUiText("DAILY GOAL + TIME", 17, 21, SH110X_BLACK, 1, 1);
  drawBmoUiText("JOIN", 7, 31, SH110X_BLACK); drawBmoPortalWifiIcon(34, 29, SH110X_BLACK);
  display.fillRect(45, 27, 78, 10, SH110X_BLACK);
  drawBmoUiText(accessPoint.c_str(), 48, 30, SH110X_WHITE);
  drawBmoUiText("OPEN 192.168.4.1", 17, 45, SH110X_BLACK);
  display.drawFastHLine(4, 54, 120, SH110X_BLACK);
  drawBmoUiText("DOUBLE TAP > EXIT", 27, 58, SH110X_BLACK); display.display();
}

// The Focus entry point must make an intentional choice visible before turning
// on Wi-Fi.  Tap keeps the device entirely offline for this boot; hold opens
// the approved Daily Goal captive portal, whose browser timestamp anchors the
// master clock when JavaScript is available.
void drawFocusGoalGate() {
  display.clearDisplay(); display.fillScreen(SH110X_WHITE);
  drawBmoUiText("BMO//FOCUS", 10, 3, SH110X_BLACK, 2, 2);
  display.drawFastHLine(4, 14, 120, SH110X_BLACK);
  for (int16_t x = 5; x < 124; x += 6) display.drawPixel(x, 16, SH110X_BLACK);

  const char* prompt = "READY TO FOCUS?";
  drawBmoUiText(prompt, (128 - bmoUiTextWidth(prompt)) / 2, 24, SH110X_BLACK);
  const char* goal = "SET TODAY'S GOAL";
  drawBmoUiText(goal, (128 - bmoUiTextWidth(goal)) / 2, 36, SH110X_BLACK);

  display.drawFastHLine(4, 52, 120, SH110X_BLACK);
  drawBmoUiText("TAP > SKIP", 7, 57, SH110X_BLACK);
  drawBmoUiText("HOLD > SET", 82, 57, SH110X_BLACK);
  display.display();
}

void drawFocusGoalSyncScreen(const char* label) {
  drawCloudLoading(label);
}

void startFocusGoalPortal() {
  // AP-only by design.  We do not associate the STA until this portal has
  // closed, because ESP32 AP+STA shares a channel and would disrupt the phone.
  if (remoteState != REMOTE_IDLE && remoteOwnsRadio) remoteFinishCheck(true);
  portalReturnMode = FOCUS_MENU_MODE;
  portalContext = PORTAL_FOCUS_GOAL;
  portalLastUserActivity = millis();
  settingsPortalActive = false;
  focusGoalSyncState = FOCUS_GOAL_SYNC_IDLE;
  WiFi.mode(WIFI_AP);
  IPAddress portalIP(192, 168, 4, 1), portalMask(255, 255, 255, 0);
  WiFi.softAPConfig(portalIP, portalIP, portalMask);
  const String ap = getBmoApName();
  WiFi.softAP(ap.c_str());
  startCaptivePortal(); beginBmoWebServer();
  appMode = SETTINGS_PORTAL_MODE;
  drawFocusGoalPortalInstructions();
}

void serviceFocusGoalSync() {
  const unsigned long now = millis();
  if (focusGoalSyncState == FOCUS_GOAL_SYNC_IDLE) return;

  if (focusGoalSyncState == FOCUS_GOAL_SYNC_CLOSE_PORTAL) {
    if (now - focusGoalSyncPhaseStartedAt < FOCUS_GOAL_PORTAL_CLOSE_DELAY_MS) return;
    stopCaptivePortal();
    shutdownWifiRadio();
    portalContext = PORTAL_NONE;
    settingsPortalActive = false;
    if (masterClock.trusted) {
      focusGoalBootstrapComplete = true;
      focusGoalSyncState = FOCUS_GOAL_SYNC_FINISH;
    } else if (savedNetworkCount > 0) {
      appMode = FOCUS_GOAL_SYNC_MODE;
      focusGoalSyncState = FOCUS_GOAL_SYNC_CONNECTING;
      focusGoalSyncPhaseStartedAt = now;
      drawFocusGoalSyncScreen("SYNCING TIME");
      startBackgroundWiFi(true);
    } else {
      focusGoalSyncState = FOCUS_GOAL_SYNC_FINISH;
    }
    return;
  }

  if (focusGoalSyncState == FOCUS_GOAL_SYNC_CONNECTING) {
    if (WiFi.status() == WL_CONNECTED) {
      startTimeSync();
      focusGoalSyncState = FOCUS_GOAL_SYNC_NTP;
      focusGoalSyncPhaseStartedAt = now;
    } else if (backgroundWifiFailed || now - focusGoalSyncPhaseStartedAt >= FOCUS_GOAL_WIFI_TIMEOUT_MS) {
      focusGoalSyncState = FOCUS_GOAL_SYNC_FINISH;
    }
    return;
  }

  if (focusGoalSyncState == FOCUS_GOAL_SYNC_NTP) {
    if (masterClock.trusted) {
      applyPendingFocusGoalIfReady();
      focusGoalBootstrapComplete = true;
      focusGoalSyncState = FOCUS_GOAL_SYNC_FINISH;
    } else if (now - focusGoalSyncPhaseStartedAt >= FOCUS_GOAL_NTP_TIMEOUT_MS) {
      timeSyncRequested = false;
      focusGoalSyncState = FOCUS_GOAL_SYNC_FINISH;
    }
    return;
  }

  if (focusGoalSyncState == FOCUS_GOAL_SYNC_FINISH) {
    timeSyncRequested = false;
    shutdownWifiRadio();
    focusGoalBootstrapComplete = true;
    focusGoalSyncState = FOCUS_GOAL_SYNC_IDLE;
    changeMode(FOCUS_MENU_MODE);
  }
}


void startSettingsPortal() {
  portalReturnMode = appMode;
  settingsPortalActive = true;
  portalContext = PORTAL_SETTINGS;
  portalLastUserActivity = millis();
  WiFi.mode(WIFI_AP_STA);
  IPAddress portalIP(192, 168, 4, 1), portalMask(255, 255, 255, 0);
  WiFi.softAPConfig(portalIP, portalIP, portalMask);
  String ap = getBmoApName();
  WiFi.softAP(ap.c_str());
  startCaptivePortal();
  beginBmoWebServer();
  appMode = SETTINGS_PORTAL_MODE;
  drawWebSettingsInstructions();
}


Gesture readGesture() {
  bool touchState = digitalRead(TOUCH_PIN);
  unsigned long now = millis();
  const unsigned long activeHoldTime =
    appMode == CHARACTER_MODE ? 300UL : (unsigned long)HOLD_TIME;

  static bool holdSent = false;

  if (touchState && !lastTouchState) {
    touchStartTime = now;
    holdSent = false;
  }

  if (touchState && !holdSent && (now - touchStartTime >= activeHoldTime)) {
    holdSent = true;
    tapCount = 0;
    lastTapTime = 0;
    lastTouchState = touchState;
    return HOLD;
  }

  if (!touchState && lastTouchState) {
    unsigned long pressDuration = now - touchStartTime;

    if (!holdSent && pressDuration > TOUCH_DEBOUNCE && pressDuration < activeHoldTime) {
      tapCount++;

      if (now - lastTapTime <= DOUBLE_TAP_TIME && tapCount >= 2) {
        tapCount = 0;
        lastTapTime = 0;
        lastTouchState = touchState;
        return DOUBLE_TAP;
      }

      lastTapTime = now;
    }
  }

  if (tapCount == 1 && now - lastTapTime > DOUBLE_TAP_TIME) {
    tapCount = 0;
    lastTouchState = touchState;
    return TAP;
  }

  lastTouchState = touchState;
  return NONE;
}

unsigned long characterRandomDelay(unsigned long minimumMs, unsigned long maximumMs) {
  return (unsigned long)random((long)minimumMs, (long)maximumMs + 1L);
}

bool characterTimeReached(unsigned long now, unsigned long deadline) {
  return deadline != 0 && (long)(now - deadline) >= 0;
}

void resetIdleTimers() {
  const unsigned long now = millis();
  characterLastInteractionAt = now;
  nextBlinkAt = now + characterRandomDelay(7000UL, 12000UL);
  nextLookAt = now + characterRandomDelay(30000UL, 60000UL);
  nextHungerAt = now + characterRandomDelay(CHARACTER_HUNGER_MIN_MS, CHARACTER_HUNGER_MAX_MS);
  nextIdleActivityAt = now + characterRandomDelay(CHARACTER_IDLE_ACTIVITY_MIN_MS,
                                                    CHARACTER_IDLE_ACTIVITY_MAX_MS);
  idleActivityEndsAt = 0;
  hungerResponseExpiresAt = 0;
  sleepStartedAt = 0;
  lastIdleActivityWasMusic = false;
  characterTimersInitialized = true;
  characterTimersPaused = false;
}

void shiftCharacterDeadline(unsigned long &deadline, unsigned long pausedFor) {
  if (deadline != 0) deadline += pausedFor;
}

void pauseCharacterTimers(unsigned long now) {
  if (!characterTimersInitialized || characterTimersPaused) return;
  characterPausedAt = now;
  characterTimersPaused = true;
}

void resumeCharacterTimers(unsigned long now) {
  if (!characterTimersInitialized) {
    resetIdleTimers();
    return;
  }

  if (!characterTimersPaused) return;
  const unsigned long pausedFor = now - characterPausedAt;
  characterLastInteractionAt += pausedFor;
  shiftCharacterDeadline(nextBlinkAt, pausedFor);
  shiftCharacterDeadline(nextLookAt, pausedFor);
  shiftCharacterDeadline(nextHungerAt, pausedFor);
  shiftCharacterDeadline(nextIdleActivityAt, pausedFor);
  shiftCharacterDeadline(idleActivityEndsAt, pausedFor);
  shiftCharacterDeadline(hungerResponseExpiresAt, pausedFor);
  shiftCharacterDeadline(characterLastFrameAt, pausedFor);
  characterPausedAt = 0;
  characterTimersPaused = false;
}

void drawCharacterIdle() {
  showBitmapFrame(bmo_idle_frame);
}

void finishCharacterToIdle() {
  // Random intervals measure quiet Idle time, not time spent inside an
  // animation. This keeps a long music/drink loop from causing an immediate
  // unrelated event as soon as it is interrupted.
  const CharState completedState = charState;
  idleActivityEndsAt = 0;
  if (completedState != CHAR_IDLE && characterTimersInitialized) {
    const unsigned long now = millis();
    nextBlinkAt = now + characterRandomDelay(7000UL, 12000UL);
    nextLookAt = now + characterRandomDelay(30000UL, 60000UL);
    if (completedState == CHAR_MUSIC_ANGRY || completedState == CHAR_DRINK_ANGRY) {
      nextIdleActivityAt = now + characterRandomDelay(CHARACTER_IDLE_ACTIVITY_MIN_MS,
                                                        CHARACTER_IDLE_ACTIVITY_MAX_MS);
    }
  }
  charState = CHAR_IDLE;
  nextCharState = CHAR_IDLE;
  characterFrames = nullptr;
  characterFrameCount = 0;
  characterFrameIndex = 0;
  characterLoop = false;
  drawCharacterIdle();
}

void returnToIdle() {
  appMode = CHARACTER_MODE;
  resumeCharacterTimers(millis());
  finishCharacterToIdle();
}

void changeMode(AppMode newMode) {
  if (appMode == CLOCK_MODE && newMode != CLOCK_MODE && clockSessionOwnsRadio) {
    shutdownWifiRadio();
    clockSessionOwnsRadio = false;
  }
  if (appMode == CHARACTER_MODE && newMode != CHARACTER_MODE) {
    pauseCharacterTimers(millis());
  }
  appMode = newMode;

  if (newMode != FREE_DRAW_MODE) {
    freeDrawModeActive = false;
  }

  if (newMode == CHARACTER_MODE) {
    returnToIdle();
  }

  if (newMode == MENU_MODE) {
    drawMenu();
  }

  if (newMode == FOCUS_MENU_MODE) {
    if (!focusGoalBootstrapComplete) {
      if (masterClock.trusted && bmoProgressTodayHasGoal()) {
        focusGoalBootstrapComplete = true;
        BmoFocus::begin();
        return;
      }
      appMode = FOCUS_GOAL_GATE_MODE;
      drawFocusGoalGate();
      return;
    }
    BmoFocus::begin();
  }


  if (newMode == TOOLS_MENU_MODE) {
    drawToolsMenu();
  }

  if (newMode == NOTIFICATIONS_MODE) {
    notificationsBegin();
  }


  if (newMode == CLOCK_MODE) {
    wifiScrollX = 128;
    clockLoadingFrame = 0;
    clockLoadingTimer = 0;
    startClockSyncSession();
    drawClockLoading();
  }


  if (newMode == FOCUS_TRACKER_MODE) {
    focusTrackerPage = 0;
    drawFocusTracker();
  }

  if (newMode == FREE_DRAW_MODE) {
    freeDrawModeActive = true;
    portalReturnMode = TOOLS_MENU_MODE;
    portalContext = PORTAL_SCRATCH;
    portalLastUserActivity = millis();
    WiFi.mode(WIFI_AP_STA);
    IPAddress portalIP(192, 168, 4, 1), portalMask(255, 255, 255, 0);
    WiFi.softAPConfig(portalIP, portalIP, portalMask);
    String ap = getBmoApName();
    WiFi.softAP(ap.c_str());
    startCaptivePortal();
    beginBmoWebServer();
    if (freeDrawHasImage) drawFreeDrawBitmap(); else drawFreeDrawInstructions();
  }


}


void drawCharacterFrame(uint16_t index) {
  if (characterFrames == nullptr || characterFrameCount == 0) {
    drawCharacterIdle();
    return;
  }
  if (index >= characterFrameCount) index = characterFrameCount - 1;
  if (!bmoDecodeDeltaFrame(bmo_idle_frame, &characterFrames[index], bmoDecodedFrameBuffer)) {
    drawCharacterIdle();
    return;
  }
  showBitmapFrame(bmoDecodedFrameBuffer);
}

// The only owner of the OLED while Character Mode is open.  A clip always
// finishes into exactly one next state; timers are inspected only in IDLE.
void startCharacterClip(const BmoDeltaFrame* frames, uint16_t count,
                        uint16_t frameMs, CharState activeState,
                        CharState afterState, bool loop = false) {
  characterFrames = frames;
  characterFrameCount = count;
  characterFrameIndex = 0;
  characterFrameMs = frameMs;
  characterLastFrameAt = millis();
  characterLoop = loop;
  characterFrameDirection = 1;
  charState = activeState;
  nextCharState = afterState;
  drawCharacterFrame(0);
}

// There are no separate calm outro sprites for music or drinking.  Their
// approved start clips begin at Idle and finish at the loop pose, so replaying
// the exact frames backwards creates the matching, calm return to Idle.
void startCharacterReverseClip(const BmoDeltaFrame* frames, uint16_t count,
                               uint16_t frameMs, CharState activeState,
                               CharState afterState) {
  startCharacterClip(frames, count, frameMs, activeState, afterState, false);
  characterFrameIndex = count ? count - 1 : 0;
  characterFrameDirection = -1;
  drawCharacterFrame(characterFrameIndex);
}

void beginMusicNaturalEnd() {
  idleActivityEndsAt = 0;
  startCharacterReverseClip(bmo_music_start_frames, BMO_MUSIC_START_FRAME_COUNT, 85,
                            CHAR_MUSIC_END, CHAR_IDLE);
}

void beginDrinkNaturalEnd() {
  idleActivityEndsAt = 0;
  startCharacterReverseClip(bmo_drink_start_frames, BMO_DRINK_START_FRAME_COUNT, 90,
                            CHAR_DRINK_END, CHAR_IDLE);
}

void beginPetEnd() {
  startCharacterClip(bmo_pet_end_frames, BMO_PET_END_FRAME_COUNT, 75,
                     CHAR_PET_END, CHAR_IDLE);
}

void finishCharacterClip(unsigned long now) {
  if (nextCharState == CHAR_PET_LOOP) {
    if (digitalRead(TOUCH_PIN)) {
      startCharacterClip(bmo_pet_loop_frames, BMO_PET_LOOP_FRAME_COUNT, 90,
                         CHAR_PET_LOOP, CHAR_PET_LOOP, true);
    } else {
      beginPetEnd();
    }
    return;
  }
  if (nextCharState == CHAR_SLEEP_START) {
    startCharacterClip(bmo_sleep_start_frames, BMO_SLEEP_START_FRAME_COUNT, 90,
                       CHAR_SLEEP_START, CHAR_SLEEP_LOOP);
    return;
  }
  if (nextCharState == CHAR_SLEEP_LOOP) {
    sleepStartedAt = now;
    startCharacterClip(bmo_sleep_loop_frames, BMO_SLEEP_LOOP_FRAME_COUNT, 110,
                       CHAR_SLEEP_LOOP, CHAR_SLEEP_LOOP, true);
    return;
  }
  if (nextCharState == CHAR_MUSIC_LOOP) {
    if (characterTimeReached(now, idleActivityEndsAt)) { beginMusicNaturalEnd(); return; }
    startCharacterClip(bmo_music_loop_frames, BMO_MUSIC_LOOP_FRAME_COUNT, 100,
                       CHAR_MUSIC_LOOP, CHAR_MUSIC_LOOP, true);
    return;
  }
  if (nextCharState == CHAR_DRINK_LOOP) {
    if (characterTimeReached(now, idleActivityEndsAt)) { beginDrinkNaturalEnd(); return; }
    startCharacterClip(bmo_drink_loop_frames, BMO_DRINK_LOOP_FRAME_COUNT, 115,
                       CHAR_DRINK_LOOP, CHAR_DRINK_LOOP, true);
    return;
  }
  if (nextCharState == CHAR_HUNGER_WINDOW) {
    charState = CHAR_HUNGER_WINDOW;
    characterFrames = nullptr;
    characterFrameCount = 0;
    hungerResponseExpiresAt = now + CHARACTER_HUNGER_RESPONSE_MS;
    drawCharacterIdle();
    return;
  }
  finishCharacterToIdle();
}

void updateCharacterClip(unsigned long now) {
  if (characterFrames == nullptr || characterFrameCount == 0) return;
  if (now - characterLastFrameAt < characterFrameMs) return;
  characterLastFrameAt = now;

  if (characterFrameDirection < 0 && characterFrameIndex > 0) {
    characterFrameIndex--;
    drawCharacterFrame(characterFrameIndex);
    return;
  }
  if (characterFrameDirection > 0 && characterFrameIndex + 1 < characterFrameCount) {
    characterFrameIndex++;
    drawCharacterFrame(characterFrameIndex);
    return;
  }
  if (characterLoop) {
    characterFrameIndex = 0;
    drawCharacterFrame(0);
    return;
  }
  finishCharacterClip(now);
}

void beginIdleActivity() {
  const unsigned long now = millis();
  const bool playMusic = random(0, 2) == 0;
  // Avoid a mechanical repeat: the same long idle action never follows itself.
  const bool chooseMusic = playMusic == lastIdleActivityWasMusic
    ? !lastIdleActivityWasMusic : playMusic;
  lastIdleActivityWasMusic = chooseMusic;
  nextIdleActivityAt = now + characterRandomDelay(
    CHARACTER_IDLE_ACTIVITY_MIN_MS, CHARACTER_IDLE_ACTIVITY_MAX_MS);
  if (chooseMusic) {
    idleActivityEndsAt = now + CHARACTER_MUSIC_DURATION_MS;
    startCharacterClip(bmo_music_start_frames, BMO_MUSIC_START_FRAME_COUNT, 85,
                       CHAR_MUSIC_START, CHAR_MUSIC_LOOP);
  } else {
    idleActivityEndsAt = now + CHARACTER_DRINK_DURATION_MS;
    startCharacterClip(bmo_drink_start_frames, BMO_DRINK_START_FRAME_COUNT, 90,
                       CHAR_DRINK_START, CHAR_DRINK_LOOP);
  }
}

void beginWake(unsigned long now) {
  const unsigned long sleptFor = sleepStartedAt == 0 ? 0 : now - sleepStartedAt;
  shiftCharacterDeadline(nextBlinkAt, sleptFor);
  shiftCharacterDeadline(nextLookAt, sleptFor);
  shiftCharacterDeadline(nextHungerAt, sleptFor);
  shiftCharacterDeadline(nextIdleActivityAt, sleptFor);
  sleepStartedAt = 0;
  startCharacterClip(bmo_wake_frames, BMO_WAKE_FRAME_COUNT, 75,
                     CHAR_WAKE, CHAR_IDLE);
}

void handleCharacterMode(Gesture g) {
  const unsigned long now = millis();
  const bool touching = digitalRead(TOUCH_PIN);

  // Any user input counts as real interaction; passive animations never do.
  if (touching || g != NONE) characterLastInteractionAt = now;

  if (charState == CHAR_SLEEP_LOOP && touching) {
    beginWake(now);
    return;
  }

  if ((charState == CHAR_IDLE || charState == CHAR_HUNGER_WINDOW) && g == DOUBLE_TAP) {
    changeMode(MENU_MODE);
    return;
  }

  if (charState == CHAR_HUNGER_WINDOW) {
    if (g == TAP) {
      hungerResponseExpiresAt = 0;
      nextHungerAt = now + characterRandomDelay(CHARACTER_HUNGER_MIN_MS,
                                                  CHARACTER_HUNGER_MAX_MS);
      startCharacterClip(bmo_eating_frames, BMO_EATING_FRAME_COUNT, 85,
                         CHAR_EATING, CHAR_IDLE);
    } else if (characterTimeReached(now, hungerResponseExpiresAt)) {
      hungerResponseExpiresAt = 0;
      nextHungerAt = now + characterRandomDelay(CHARACTER_HUNGER_MIN_MS,
                                                  CHARACTER_HUNGER_MAX_MS);
      finishCharacterToIdle();
    }
    return;
  }

  if ((charState == CHAR_MUSIC_START || charState == CHAR_MUSIC_LOOP) && g == TAP) {
    startCharacterClip(bmo_music_angry_frames, BMO_MUSIC_ANGRY_FRAME_COUNT, 80,
                       CHAR_MUSIC_ANGRY, CHAR_IDLE);
    return;
  }
  if ((charState == CHAR_DRINK_START || charState == CHAR_DRINK_LOOP) && g == TAP) {
    startCharacterClip(bmo_drink_angry_frames, BMO_DRINK_ANGRY_FRAME_COUNT, 80,
                       CHAR_DRINK_ANGRY, CHAR_IDLE);
    return;
  }
  if ((charState == CHAR_MUSIC_START || charState == CHAR_MUSIC_LOOP) &&
      characterTimeReached(now, idleActivityEndsAt)) {
    beginMusicNaturalEnd();
    return;
  }
  if ((charState == CHAR_DRINK_START || charState == CHAR_DRINK_LOOP) &&
      characterTimeReached(now, idleActivityEndsAt)) {
    beginDrinkNaturalEnd();
    return;
  }
  if (charState == CHAR_PET_LOOP && !touching) {
    beginPetEnd();
    return;
  }
  if (charState != CHAR_IDLE) {
    updateCharacterClip(now);
    return;
  }

  if (g == HOLD) {
    startCharacterClip(bmo_pet_start_frames, BMO_PET_START_FRAME_COUNT, 80,
                       CHAR_PET_START, CHAR_PET_LOOP);
    return;
  }
  if (now - characterLastInteractionAt >= CHARACTER_SLEEP_AFTER_MS) {
    // This is deliberately the only yawn trigger: yawn -> sleep start -> loop.
    startCharacterClip(bmo_yawn_frames, BMO_YAWN_FRAME_COUNT, 95,
                       CHAR_YAWN, CHAR_SLEEP_START);
    return;
  }
  if (characterTimeReached(now, nextHungerAt)) {
    nextHungerAt = 0;
    startCharacterClip(bmo_hunger_frames, BMO_HUNGER_FRAME_COUNT, 85,
                       CHAR_HUNGER, CHAR_HUNGER_WINDOW);
    return;
  }
  if (characterTimeReached(now, nextIdleActivityAt)) {
    beginIdleActivity();
    return;
  }
  if (characterTimeReached(now, nextBlinkAt)) {
    nextBlinkAt = now + characterRandomDelay(7000UL, 12000UL);
    startCharacterClip(bmo_blink_frames, BMO_BLINK_FRAME_COUNT, 70,
                       CHAR_BLINK, CHAR_IDLE);
    return;
  }
  if (characterTimeReached(now, nextLookAt)) {
    nextLookAt = now + characterRandomDelay(30000UL, 60000UL);
    startCharacterClip(bmo_look_frames, BMO_LOOK_FRAME_COUNT, 115,
                       CHAR_LOOK, CHAR_IDLE);
  }
}

void handleMenuMode(Gesture g) {
  if (g == TAP) {
    menuIndex++;
    if (menuIndex >= menuCount) menuIndex = 0;
    drawMenu();
  }

  else if (g == HOLD) {
    if (menuIndex == 0) changeMode(FOCUS_MENU_MODE);
    if (menuIndex == 1) startProgressPortal();
    if (menuIndex == 2) changeMode(TOOLS_MENU_MODE);
    if (menuIndex == 3) startSettingsPortal();
    if (menuIndex == 4) changeMode(NOTIFICATIONS_MODE);
  }

  else if (g == DOUBLE_TAP) {
    changeMode(CHARACTER_MODE);
  }
}

void handleNotificationsMode(Gesture g) {
  if (notificationsHandleGesture(g)) changeMode(MENU_MODE);
}

void handleFocusMenuMode(Gesture g) {
  BmoFocus::update(static_cast<int>(g));
  recordFocusSessionStarted(BmoFocus::consumeSessionStarts());
  addDailyStudySeconds(BmoFocus::consumeStudySeconds());
  addFocusSessionCount(BmoFocus::consumeSessionCount());
  if (BmoFocus::consumeExitToMainMenu()) {
    changeMode(MENU_MODE);
  }
}


void handleToolsMenuMode(Gesture g) {
  if (g == TAP) {
    toolsMenuIndex = (toolsMenuIndex + 1) % toolsMenuCount;
    drawToolsMenu();
  } else if (g == HOLD) {
    if (toolsMenuIndex == 0) changeMode(CLOCK_MODE);
    else changeMode(FREE_DRAW_MODE);
  } else if (g == DOUBLE_TAP) {
    changeMode(MENU_MODE);
  }
}


void handleFreeDrawMode(Gesture g) {
  processCaptivePortal();
  if (webServerStarted) server.handleClient();
  if (g == DOUBLE_TAP) closeActivePortalAndReturn();
}


void handleFocusTrackerMode(Gesture g) {
  if (g == DOUBLE_TAP) {
    changeMode(MENU_MODE);
    return;
  }
  if (g == TAP) {
    focusTrackerPage = (focusTrackerPage + 1) % 3;
    drawFocusTracker();
  }
}

void handleClockMode(Gesture g) {
  if (g == DOUBLE_TAP || g == HOLD) { changeMode(TOOLS_MENU_MODE); return; }

  if (clockSyncState == CLOCK_SYNC_CONNECTING || clockSyncState == CLOCK_SYNC_NTP ||
      clockSyncState == CLOCK_SYNC_WEATHER) {
    serviceClockSyncSession();
    if (millis() - lastClockDraw > 80UL) {
      lastClockDraw = millis();
      drawClockLoading();
    }
    return;
  }

  if (clockSyncState == CLOCK_SYNC_FAILED && !timeSynced) {
    if (millis() - lastClockDraw > 250UL) { lastClockDraw = millis(); drawNoWifiScreen(); }
    return;
  }

  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 10) || timeinfo.tm_year < 124) {
    timeSynced = false;
    clockSyncState = CLOCK_SYNC_FAILED;
    drawNoWifiScreen();
    return;
  }

  if (millis() - lastClockDraw > 1000UL) { lastClockDraw = millis(); drawClockScreen(); }
}


String buildFirstBootSSID() {
  return getBmoApName();
}


void drawFirstBootWaveFrame(uint8_t index) {
  if (index >= BMO_FIRST_BOOT_WAVE_FRAME_COUNT) index = BMO_FIRST_BOOT_WAVE_FRAME_COUNT - 1;
  if (!bmoDecodeDeltaFrame(bmo_first_boot_wave_base, &bmo_first_boot_wave_frames[index],
                           bmoDecodedFrameBuffer)) {
    drawFirstBootBmoBitmap(bmo_first_boot_wave_base);
    return;
  }
  drawFirstBootBmoBitmap(bmoDecodedFrameBuffer);
}

void drawFirstBootBmoBitmap(const uint8_t* bitmap) {
  // BMO's established visual contract is the inverse of the legacy Bmo art:
  // the OLED is lit as a blue field and the face/hand are unlit black marks.
  display.clearDisplay();
  display.fillScreen(SH110X_WHITE);
  display.drawBitmap(0, 0, bitmap, SCREEN_WIDTH, SCREEN_HEIGHT, SH110X_BLACK);
  display.display();
}

void drawFirstBootTopTouchHint() {
  // The physical touch area is at the top-centre of the enclosure.  Its
  // indicator sits above the message and never competes with the copy.
  const int16_t cx = SCREEN_WIDTH / 2;
  const bool pulse = ((millis() / 260UL) & 1U) == 0U;
  display.drawFastVLine(cx, 2, 5, SH110X_BLACK);
  display.drawLine(cx - 3, 5, cx, 8, SH110X_BLACK);
  display.drawLine(cx + 3, 5, cx, 8, SH110X_BLACK);
  if (pulse) {
    display.drawPixel(cx - 6, 3, SH110X_BLACK);
    display.drawPixel(cx + 6, 3, SH110X_BLACK);
  }
}

uint8_t firstBootTypedChars(const char* text, unsigned long elapsed) {
  const uint8_t length = (uint8_t)strlen(text);
  const unsigned long count = elapsed / FIRST_BOOT_TYPE_CHAR_MS;
  return (uint8_t)min((unsigned long)length, count);
}

unsigned long firstBootLineDuration(const char* text) {
  return (unsigned long)strlen(text) * FIRST_BOOT_TYPE_CHAR_MS;
}

void drawFirstBootTypedLine(const char* fullText, uint8_t visibleChars,
                            int16_t y, uint8_t scale, bool cursorVisible) {
  const uint8_t length = (uint8_t)strlen(fullText);
  if (visibleChars > length) visibleChars = length;
  char shown[28] = {};
  memcpy(shown, fullText, visibleChars);
  const uint8_t spacing = scale == 2 ? 2 : 1;
  const int16_t x = (SCREEN_WIDTH - bmoUiTextWidth(fullText, scale, spacing)) / 2;
  drawBmoUiText(shown, x, y, SH110X_BLACK, scale, spacing);
  if (cursorVisible) {
    const int16_t cursorX = x + visibleChars * (3 * scale + spacing);
    display.drawFastVLine(cursorX, y, 5 * scale, SH110X_BLACK);
  }
}

bool firstBootTwoLineComplete(const char* title, const char* subtitle,
                              unsigned long elapsed) {
  return elapsed >= firstBootLineDuration(title) + FIRST_BOOT_LINE_PAUSE_MS +
                    firstBootLineDuration(subtitle);
}

void drawFirstBootWelcome(unsigned long elapsed) {
  const char* title = "HI, I'M BMO";
  const char* subtitle = "LET'S SET THINGS UP!";
  const unsigned long titleDuration = firstBootLineDuration(title);
  const uint8_t titleChars = firstBootTypedChars(title, elapsed);
  const unsigned long subtitleElapsed = elapsed > titleDuration + FIRST_BOOT_LINE_PAUSE_MS
    ? elapsed - titleDuration - FIRST_BOOT_LINE_PAUSE_MS : 0;
  const uint8_t subtitleChars = firstBootTypedChars(subtitle, subtitleElapsed);
  const bool complete = firstBootTwoLineComplete(title, subtitle, elapsed);
  const bool cursorOn = ((millis() / 220UL) & 1U) == 0U;

  display.clearDisplay();
  display.fillScreen(SH110X_WHITE);
  drawFirstBootTypedLine(title, titleChars, 20, 2,
                          !complete && titleChars < strlen(title) && cursorOn);
  if (elapsed >= titleDuration + FIRST_BOOT_LINE_PAUSE_MS) {
    drawFirstBootTypedLine(subtitle, subtitleChars, 42, 1,
                            !complete && subtitleChars < strlen(subtitle) && cursorOn);
  }
  if (complete) {
    drawFirstBootTopTouchHint();
    const char* prompt = "TAP TO CONTINUE";
    drawBmoUiText(prompt, (SCREEN_WIDTH - bmoUiTextWidth(prompt)) / 2,
                  56, SH110X_BLACK);
  }
  display.display();
}

void drawFirstBootGreeting(const char* greeting, unsigned long elapsed) {
  const uint8_t chars = firstBootTypedChars(greeting, elapsed);
  const bool complete = chars >= strlen(greeting);
  const bool cursorOn = ((millis() / 220UL) & 1U) == 0U;
  display.clearDisplay();
  display.fillScreen(SH110X_WHITE);
  drawFirstBootTypedLine(greeting, chars, 28, 2, !complete && cursorOn);
  display.display();
}

void drawFirstBootConnectScreen(unsigned long elapsed) {
  (void)elapsed;
  // Reuse the approved BMO screen: it states both the local AP and the exact
  // setup address, without any legacy Bmo graphics.
  drawBmoWifiPortalInstructions(false);
}

void drawFirstBootStatus(const char* line1, const char* line2) {
  display.clearDisplay();
  display.fillScreen(SH110X_WHITE);
  drawBmoUiText("BMO//SETUP", 5, 3, SH110X_BLACK, 2, 2);
  display.drawFastHLine(4, 14, 120, SH110X_BLACK);
  for (int16_t x = 5; x < 124; x += 6) display.drawPixel(x, 16, SH110X_BLACK);
  const uint8_t phase = (millis() / 240UL) % 3;
  for (uint8_t index = 0; index < 3; ++index) {
    if (index == phase) display.fillCircle(58 + index * 6, 29, 2, SH110X_BLACK);
    else display.drawCircle(58 + index * 6, 29, 2, SH110X_BLACK);
  }
  drawBmoUiText(line1, (SCREEN_WIDTH - bmoUiTextWidth(line1)) / 2, 40, SH110X_BLACK);
  if (line2 && line2[0]) {
    drawBmoUiText(line2, (SCREEN_WIDTH - bmoUiTextWidth(line2)) / 2, 49, SH110X_BLACK);
  }
  display.display();
}

void drawFirstBootPortalFallback() {
  drawBmoWifiPortalInstructions(false);
}

void enterFirstBootState(FirstBootState state) {
  firstBootState = state;
  firstBootStateStartedAt = millis();
  firstBootLastDrawAt = 0;
}

void beginFirstBootAccessPoint() {
  firstBootSSID = buildFirstBootSSID();
  firstSetupPortalOpened = false;
  firstSetupCompleteRequested = false;
  settingsPortalActive = false;
  portalContext = PORTAL_FIRST_SETUP;
  WiFi.mode(WIFI_AP_STA);
  IPAddress portalIP(192, 168, 4, 1);
  IPAddress portalMask(255, 255, 255, 0);
  WiFi.softAPConfig(portalIP, portalIP, portalMask);
  WiFi.softAP(firstBootSSID.c_str());
  startCaptivePortal();
  beginBmoWebServer();
  enterFirstBootState(FB_CONNECT_WAIT);
  drawFirstBootConnectScreen(0);
}

void startFirstBootOnboarding() {
  firstBootOnboardingActive = true;
  firstSetupPortalOpened = false;
  firstSetupCompleteRequested = false;
  firstBootSSID = "";
  appMode = CONFIG_MODE;
  enterFirstBootState(FB_WAVE);
  drawFirstBootWaveFrame(0);
}

void finishFirstBootOnboarding() {
  stopCaptivePortal();
  shutdownWifiRadio();
  settingsPortalActive = false;
  portalContext = PORTAL_NONE;
  firstBootOnboardingActive = false;
  firstSetupPortalOpened = false;
  firstSetupCompleteRequested = false;
  appMode = CHARACTER_MODE;
  returnToIdle();
  // Post-setup connectivity is handled only by explicit owners; never leave
  // the station radio running after the onboarding portal closes.
  beginBmoWebServer();
}

void updateFirstBootOnboarding(Gesture g) {
  const unsigned long now = millis();

  // The phone-side form is the sole authority for setup completion.  Once it
  // confirms, play the same approved BMO wave once more before greeting.
  if (firstSetupCompleteRequested && firstBootState < FB_GREETING_WAVE) {
    enterFirstBootState(FB_GREETING_WAVE);
    drawFirstBootWaveFrame(0);
    return;
  }

  switch (firstBootState) {
    case FB_WAVE: {
      uint16_t frame = (now - firstBootStateStartedAt) / 65UL;
      if (frame > FIRST_BOOT_WAVE_FREEZE_FRAME) frame = FIRST_BOOT_WAVE_FREEZE_FRAME;
      if (now - firstBootLastDrawAt >= 55UL) {
        drawFirstBootWaveFrame(frame);
        firstBootLastDrawAt = now;
      }
      if (frame >= FIRST_BOOT_WAVE_FREEZE_FRAME) {
        enterFirstBootState(FB_INTRO_MESSAGE);
        drawFirstBootWelcome(0);
      }
      break;
    }

    case FB_INTRO_MESSAGE: {
      const char* title = "HI, I'M BMO";
      const char* subtitle = "LET'S SET THINGS UP!";
      const unsigned long elapsed = now - firstBootStateStartedAt;
      const bool complete = firstBootTwoLineComplete(title, subtitle, elapsed);
      if (now - firstBootLastDrawAt >= 45UL) {
        drawFirstBootWelcome(elapsed);
        firstBootLastDrawAt = now;
      }
      if (g == TAP) {
        if (!complete) {
          firstBootStateStartedAt = now - firstBootLineDuration(title) -
                                    FIRST_BOOT_LINE_PAUSE_MS -
                                    firstBootLineDuration(subtitle);
          drawFirstBootWelcome(now - firstBootStateStartedAt);
          firstBootLastDrawAt = now;
        } else {
          beginFirstBootAccessPoint();
        }
      }
      break;
    }

    case FB_CONNECT_WAIT: {
      const unsigned long elapsed = now - firstBootStateStartedAt;
      if (WiFi.softAPgetStationNum() > 0) {
        enterFirstBootState(FB_PORTAL_OPENING);
        drawFirstBootStatus("OPENING SETUP", "");
        break;
      }
      if (now - firstBootLastDrawAt >= 100UL) {
        drawFirstBootConnectScreen(elapsed);
        firstBootLastDrawAt = now;
      }
      if (elapsed >= FIRST_BOOT_CONNECT_WINDOW_MS) {
        enterFirstBootState(FB_CONNECT_RETRY);
        drawFirstBootStatus("WAITING FOR", "PHONE");
      }
      break;
    }

    case FB_CONNECT_RETRY:
      if (WiFi.softAPgetStationNum() > 0) {
        enterFirstBootState(FB_PORTAL_OPENING);
        drawFirstBootStatus("OPENING SETUP", "");
      } else if (now - firstBootStateStartedAt >= 1300UL) {
        enterFirstBootState(FB_CONNECT_WAIT);
        drawFirstBootConnectScreen(0);
      }
      break;

    case FB_PORTAL_OPENING: {
      if (WiFi.softAPgetStationNum() == 0) {
        enterFirstBootState(FB_CONNECT_WAIT);
        drawFirstBootConnectScreen(0);
        break;
      }
      if (firstSetupPortalOpened) {
        enterFirstBootState(FB_WEB_WAIT);
        drawFirstBootStatus("FINISH SETUP", "ON YOUR PHONE");
        break;
      }
      if (now - firstBootLastDrawAt >= 110UL) {
        drawFirstBootStatus("OPENING SETUP", "");
        firstBootLastDrawAt = now;
      }
      if (now - firstBootStateStartedAt >= FIRST_BOOT_PORTAL_WINDOW_MS) {
        enterFirstBootState(FB_PORTAL_FALLBACK);
        drawFirstBootPortalFallback();
      }
      break;
    }

    case FB_PORTAL_FALLBACK:
      if (firstSetupPortalOpened) {
        enterFirstBootState(FB_WEB_WAIT);
        drawFirstBootStatus("FINISH SETUP", "ON YOUR PHONE");
      } else if (WiFi.softAPgetStationNum() == 0) {
        enterFirstBootState(FB_CONNECT_WAIT);
        drawFirstBootConnectScreen(0);
      }
      break;

    case FB_WEB_WAIT:
      if (now - firstBootLastDrawAt >= 110UL) {
        drawFirstBootStatus("FINISH SETUP", "ON YOUR PHONE");
        firstBootLastDrawAt = now;
      }
      break;

    case FB_GREETING_WAVE: {
      uint16_t frame = (now - firstBootStateStartedAt) / 65UL;
      if (frame > FIRST_BOOT_WAVE_FREEZE_FRAME) frame = FIRST_BOOT_WAVE_FREEZE_FRAME;
      if (now - firstBootLastDrawAt >= 55UL) {
        drawFirstBootWaveFrame(frame);
        firstBootLastDrawAt = now;
      }
      if (frame >= FIRST_BOOT_WAVE_FREEZE_FRAME) {
        enterFirstBootState(FB_GREETING_MESSAGE);
      }
      break;
    }

    case FB_GREETING_MESSAGE: {
      String name = userName;
      name.trim();
      if (!name.length()) name = "FRIEND";
      if (name.length() > 10) name = name.substring(0, 10);
      const String greeting = "HI, " + name;
      const unsigned long elapsed = now - firstBootStateStartedAt;
      if (now - firstBootLastDrawAt >= 45UL) {
        drawFirstBootGreeting(greeting.c_str(), elapsed);
        firstBootLastDrawAt = now;
      }
      if (elapsed >= firstBootLineDuration(greeting.c_str()) + FIRST_BOOT_GREETING_HOLD_MS) {
        enterFirstBootState(FB_DONE);
        finishFirstBootOnboarding();
      }
      break;
    }

    case FB_DONE:
      break;
  }
}

void handleConfigMode(Gesture g) {
  if (firstBootOnboardingActive) {
    processCaptivePortal();
    if (webServerStarted) server.handleClient();
    updateFirstBootOnboarding(g);
    return;
  }

  // Legacy re-connect screen for a configured Bmo with no saved network.
  processCaptivePortal();
  server.handleClient();
  static unsigned long setupHoldStart = 0;
  bool touching = digitalRead(TOUCH_PIN);
  if (touching) {
    if (setupHoldStart == 0) setupHoldStart = millis();
    if (millis() - setupHoldStart >= CONTINUE_WITHOUT_SETUP_TIME) {
      stopCaptivePortal();
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_OFF);
      setupHoldStart = 0;
      changeMode(CHARACTER_MODE);
    }
  } else {
    setupHoldStart = 0;
  }
}

void handleSettingsPortalMode(Gesture g) {
  processCaptivePortal();
  if (webServerStarted) server.handleClient();
  if (g == DOUBLE_TAP) closeActivePortalAndReturn();
}

void handleFocusGoalSyncMode(Gesture g) {
  // Sync is deliberately non-interactive, except a physical double-tap can
  // abandon the one-shot attempt and continue Focus offline.
  if (g == DOUBLE_TAP) {
    shutdownWifiRadio();
    focusGoalBootstrapComplete = true;
    focusGoalSyncState = FOCUS_GOAL_SYNC_IDLE;
    changeMode(FOCUS_MENU_MODE);
  }
}

void handleFocusGoalGateMode(Gesture g) {
  if (g == TAP) {
    // A skip is scoped to this power cycle.  It deliberately does not create
    // a date, a daily goal, or a Wi-Fi session.
    focusGoalBootstrapComplete = true;
    focusGoalSyncState = FOCUS_GOAL_SYNC_IDLE;
    changeMode(FOCUS_MENU_MODE);
  } else if (g == HOLD) {
    startFocusGoalPortal();
  } else if (g == DOUBLE_TAP) {
    changeMode(MENU_MODE);
  }
}


const uint8_t* const* achievementFramesFor(const AchievementEvent &event) {
  if (event.kind == ACH_DAILY && event.index < 5) return achievement_daily_sets[event.index];
  if (event.kind == ACH_WEEKLY && event.index < 5) return achievement_weekly_sets[event.index];
  if (event.kind == ACH_STREAK && event.index < 6) return achievement_streak_sets[event.index];
  return nullptr;
}

bool achievementSafeToShow() {
  if (appMode != FOCUS_MENU_MODE) return true;
  return BmoFocus::canShowAchievement();
}

void redrawCurrentProductionScreen() {
  if (appMode == FOCUS_MENU_MODE) { BmoFocus::redrawCurrent(); return; }
  if (appMode == FOCUS_GOAL_GATE_MODE) { drawFocusGoalGate(); return; }
  if (appMode == MENU_MODE) { drawMenu(); return; }
  if (appMode == FOCUS_TRACKER_MODE) { drawFocusTracker(); return; }
  if (appMode == TOOLS_MENU_MODE) { drawToolsMenu(); return; }
  if (appMode == CLOCK_MODE) { if (timeSynced) drawClockScreen(); else drawNoWifiScreen(); return; }
  if (appMode == FREE_DRAW_MODE) { if (freeDrawHasImage) drawFreeDrawBitmap(); else drawFreeDrawInstructions(); return; }
  if (appMode == FOCUS_GOAL_SYNC_MODE) { drawFocusGoalSyncScreen("SYNCING TIME"); return; }
  if (appMode == CHARACTER_MODE) { drawCharacterIdle(); return; }
}

bool decodeAchievementDeltaFrame(const uint8_t *encoded) {
  if (!encoded) return false;
  uint16_t pos = 0;
  while (pos < BMO_ACHIEVEMENT_BITMAP_BYTES) {
    uint8_t zeroRun = pgm_read_byte(encoded++);
    uint8_t literalRun = pgm_read_byte(encoded++);
    if ((uint32_t)pos + zeroRun > BMO_ACHIEVEMENT_BITMAP_BYTES) return false;
    pos += zeroRun;
    if ((uint32_t)pos + literalRun > BMO_ACHIEVEMENT_BITMAP_BYTES) return false;
    for (uint8_t i = 0; i < literalRun; i++) {
      achievementFrameBuffer[pos++] ^= pgm_read_byte(encoded++);
    }
    if (zeroRun == 0 && literalRun == 0) return false;
  }
  return true;
}

void serviceAchievementAnimation(Gesture gesture) {
  if (achievementAnimationActive) {
    unsigned long now = millis();

    // Once the final achievement frame is drawn, keep it visible for a full
    // two real seconds. This hold is deliberately NOT affected by the 60x
    // focus-time test acceleration, so the medal remains readable.
    if (achievementFinalHoldActive) {
      if (now - achievementFinalHoldStartedAt >= ACHIEVEMENT_FINAL_HOLD_MS) {
        achievementAnimationActive = false;
        achievementFinalHoldActive = false;
        achievementFinalHoldStartedAt = 0;
        activeAchievementFrames = nullptr;
        redrawCurrentProductionScreen();
      }
      return;
    }

    // During the animated part, input remains live as before. A real command
    // can dismiss the animation early. Once the last frame is reached, the
    // mandatory 2-second final-frame hold begins and is not skipped by input.
    if (gesture != NONE) {
      achievementAnimationActive = false;
      achievementFinalHoldActive = false;
      achievementFinalHoldStartedAt = 0;
      activeAchievementFrames = nullptr;
      redrawCurrentProductionScreen();
      return;
    }

    if (achievementLastFrameAt == 0 || now - achievementLastFrameAt >= BMO_ACHIEVEMENT_FRAME_MS) {
      achievementLastFrameAt = now;
      const uint8_t *delta = reinterpret_cast<const uint8_t*>(pgm_read_ptr(&activeAchievementFrames[achievementFrameIndex]));
      if (!decodeAchievementDeltaFrame(delta)) {
        achievementAnimationActive = false;
        achievementFinalHoldActive = false;
        achievementFinalHoldStartedAt = 0;
        activeAchievementFrames = nullptr;
        redrawCurrentProductionScreen();
        return;
      }
      display.clearDisplay();
      display.drawBitmap(0, 0, achievementFrameBuffer,
                         BMO_ACHIEVEMENT_W, BMO_ACHIEVEMENT_H, SH110X_WHITE);
      display.display();
      achievementFrameIndex++;
      if (achievementFrameIndex >= BMO_ACHIEVEMENT_FRAME_COUNT) {
        // Do not redraw yet: the OLED already contains the final frame.
        // Freeze exactly that frame for two seconds so the user can see it.
        achievementFinalHoldActive = true;
        achievementFinalHoldStartedAt = now;
      }
    }
    return;
  }

  if (achievementQueueCount == 0 || !achievementSafeToShow()) return;
  activeAchievement = achievementQueue[achievementQueueHead];
  achievementQueueHead = (achievementQueueHead + 1) % ACHIEVEMENT_QUEUE_CAPACITY;
  achievementQueueCount--;
  activeAchievementFrames = achievementFramesFor(activeAchievement);
  if (!activeAchievementFrames) return;
  achievementAnimationActive = true;
  achievementFinalHoldActive = false;
  achievementFinalHoldStartedAt = 0;
  achievementFrameIndex = 0;
  achievementLastFrameAt = 0;
  memset(achievementFrameBuffer, 0, sizeof(achievementFrameBuffer));
}


void setup() {
  // If the bootloader has OTA rollback enabled, reaching setup is the health
  // checkpoint for the newly written slot. On ordinary Arduino bootloaders
  // this harmlessly returns ESP_ERR_NOT_SUPPORTED/INVALID_STATE.
  esp_ota_mark_app_valid_cancel_rollback();
  Serial.begin(115200);

  pinMode(TOUCH_PIN, INPUT);
  // ESP32-C3 hardware RNG avoids sampling GPIO0, which is now OLED SDA.
  randomSeed(esp_random());

  Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);
  if (!display.begin(SCREEN_ADDRESS, true)) {
    Serial.println("failed to connect OLED");
    while (1);
  }

  display.clearDisplay();
  display.display();

  prefs.begin(BMO_STORAGE_NAMESPACE, true);
  isConfigured = prefs.getBool("configured", false);
  userName = prefs.getString("name", "");
  savedSSID = prefs.getString("ssid", "");
  savedPASS = prefs.getString("pass", "");
  savedTZ = prefs.getString("tz", "EET-2EEST,M4.5.5/0,M10.5.4/24");
  savedTZName = prefs.getString("tzName", "Africa/Cairo");
  use24HourClock = prefs.getBool("time24", true);
  dailyStudyDateKey = prefs.getInt("focusDay", 0);
  dailyStudySeconds = prefs.getULong("focusToday", 0);
  weeklyStudyWeekKey = prefs.getInt("focusWeek", 0);
  weeklyStudySeconds = prefs.getULong("focusWkSec", 0);
  lifetimeFocusSeconds = prefs.getULong("focusLife", dailyStudySeconds);
  lifetimeSessionCount = prefs.getULong("focusSess", 0);
  bestDayFocusSeconds = prefs.getULong("focusBest", dailyStudySeconds);
  currentFocusStreak = prefs.getUShort("strCur", 0);
  bestFocusStreak = prefs.getUShort("strBest", 0);
  streakLastQualifiedDateKey = prefs.getInt("strLast", 0);
  unresolvedFocusSeconds = prefs.getULong("focusPend", 0);
  lastTrustedEpoch = prefs.getULong64("timeAnchor", 0);
  lastFocusSessionStartedEpoch = prefs.getULong64("focusOpen", 0);
  missYouSentForCurrentAbsence = prefs.getBool("missYou", false);
  loadSavedNetworks();
  prefs.end();

  // Load Progress Hub's independent A/B record only after the legacy values
  // are available.  Migration is one-way and never overwrites user settings.
  bmoProgressLoad();
  bmoProgressMigrateLegacy();
  bmoProgressCommit(true);

  loadFactoryIdentity();
  notificationLoad();
  remoteLoadState();
  remoteQueueWelcomeIfNeeded();
  setenv("TZ", savedTZ.c_str(), 1);
  tzset();
  // A boot never inherits clock trust.  The retained RTC may display a stale
  // value after reset, but calendar attribution remains blocked until this
  // boot receives browser time or a one-shot NTP confirmation.
  masterClock = {false, BMO_CLOCK_NONE, 0, 0};
  clockTrustSource = BMO_CLOCK_NONE;
  timeSynced = false;
  focusGoalBootstrapComplete = false;
  pendingFocusGoalMinutes = 0;
  focusGoalSyncState = FOCUS_GOAL_SYNC_IDLE;
  timeSyncRequested = false;


  if (!isConfigured) {
    startFirstBootOnboarding();
    return;
  }

  // Wi-Fi is optional after first setup. Bmo remains fully bootable offline.
  returnToIdle();

  // The remote scheduler owns Wi-Fi after boot.  It wakes once per 24 hours
  // (or on an explicit manual check), then powers the radio off again.
  beginBmoWebServer();
}

void loop() {
  processBackgroundWiFi();
  serviceTimeManager();
  serviceRemoteUpdate();
  serviceWeatherFetch();
  serviceDailyStudyTracker();
  serviceFocusAbsenceNotification();
  servicePortalTimeout();
  serviceFocusGoalSync();

  Gesture gesture = readGesture();

  // Medal animation is non-blocking. While it is on top, the touch reader keeps
  // running; double-tap skips it rather than accidentally activating the hidden UI.
  if (achievementAnimationActive) {
    serviceAchievementAnimation(gesture);
    // Keep a user command if it just dismissed the medal overlay; otherwise
    // suppress input while the overlay continues playing.
    if (achievementAnimationActive) gesture = NONE;
  }

  switch (appMode) {
    case CHARACTER_MODE: handleCharacterMode(gesture); break;
    case MENU_MODE: handleMenuMode(gesture); break;
    case FOCUS_MENU_MODE: handleFocusMenuMode(gesture); break;
    case FOCUS_GOAL_GATE_MODE: handleFocusGoalGateMode(gesture); break;
    case TOOLS_MENU_MODE: handleToolsMenuMode(gesture); break;
    case CLOCK_MODE: handleClockMode(gesture); break;
    case FOCUS_TRACKER_MODE: handleFocusTrackerMode(gesture); break;
    case FREE_DRAW_MODE: handleFreeDrawMode(gesture); break;
    case SETTINGS_PORTAL_MODE: handleSettingsPortalMode(gesture); break;
    case FOCUS_GOAL_SYNC_MODE: handleFocusGoalSyncMode(gesture); break;
    case CONFIG_MODE: handleConfigMode(gesture); break;
    case NOTIFICATIONS_MODE: handleNotificationsMode(gesture); break;
  }

  if (!achievementAnimationActive) serviceAchievementAnimation(NONE);
}

