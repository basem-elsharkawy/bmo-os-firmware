# BMO OS Firmware

Production firmware for the BMO ESP32-C3 SuperMini device.

## Release contract

- Target: ESP32-C3 SuperMini with the project's `partitions.csv` OTA layout.
- Version source of truth: `BMO_OS_VERSION` in `BMO_ESP32C3_SuperMini_V1.ino`.
- Compile a release before publishing it. Upload only the generated application
  `.bin` as a GitHub Release asset; do not commit build outputs.
- The BMO Factory Console registers release metadata with the BMO Update Hub.
  The Update Hub fetches private Release assets through a Cloudflare-held
  fine-grained GitHub token, which is never stored in device firmware.

See `PRODUCTION_NOTES.md` and `WIFI_CLOCK_POLICY.md` for operational details.
