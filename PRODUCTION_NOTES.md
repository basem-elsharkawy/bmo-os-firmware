# Bmo ESP32-C3 V1 — Production Candidate Notes

- Real-time Focus timing (`QUICK_TEST = 0`).
- Final validated GPIO mapping:
  - OLED SDA = GPIO6 (board label D4)
  - OLED SCL/SCK = GPIO7 (board label D5)
  - TTP223 OUT = GPIO10 (board label D10)
- Achievement animation final frame holds for 2 real seconds.
- Timer Setup now resets to 0 minutes every time the user enters Timer mode from the Focus menu.
- Vibration/haptic feature remains removed.
- All BMO character and first-boot frames are stored as byte-exact XOR-delta data
  in the firmware; no runtime filesystem is required for animations or portals.
- The production sketch includes only active headers. Raw art sources and retired
  headers are intentionally excluded from this release package.

## Remote operations and OTA

- Notifications are a persistent 24-entry inbox on the OLED. Newest entries
  appear first; a dot means unread; Tap advances exactly one entry and Hold
  opens it.
- Local notifications are created for every medal, daily-goal completion,
  daily streak increase, seven-day Focus absence, and completed OTA update.
- BMO checks the Update Hub once every 24 hours. It makes a short station
  connection, optionally starts time sync, polls, then turns Wi-Fi off. The
  user can also request a manual check from **Settings → System → BMO OS
  updates**.
- OTA needs the dual-slot `partitions.csv` layout. Select the matching Arduino
  **Minimal SPIFFS / OTA** partition scheme before compiling a release binary.
- The device serial is immutable: `BM-<DDMMYY-as-HEX>-<factory-build>-<FNV1a
  MAC tag>`. The AP remains the shorter `BMO-XXXX` identity.
- A device must be provisioned once with its Worker URL and unique HMAC secret
  using `../BMO_Remote_Operations/factory/BMO_FactoryProvisioner` before
  remote operations activate. Factory reset intentionally leaves those values
  untouched.
