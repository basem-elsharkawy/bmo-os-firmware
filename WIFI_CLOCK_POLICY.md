# BMO Wi-Fi & Master Clock Policy

This is the production policy for BMO OS. It supersedes the earlier NTP-only-clock wording.

## Radio ownership

Wi-Fi is OFF by default. A subsystem owns a short, explicit radio session:

- First Boot, Settings, Scratch Pad, Progress Hub, and Focus Goal own a captive AP only while their portal is open. Closing or timing out the portal powers the radio down.
- Focus Goal is AP-only while the owner is completing its form. It never runs a saved-network STA connection at the same time as that AP.
- Clock owns one saved-network station session when the user enters Clock.
- Remote update/notification polling owns one station session for its scheduled 24-hour check or an explicit update check.

There is no ambient reconnect loop, no Wi-Fi retry while an app is left open, and no permanent radio-on state. Saved-network priority is preserved for the next explicit owner.

## Master clock and Focus check-in

Every power-on begins with an **untrusted** clock, even if the ESP32 RTC or a previous NVS anchor appears valid. Calendar writes wait for this boot to earn trust.

On the first Focus entry that needs a goal, BMO first shows the `SET DAILY GOAL` gate while Wi-Fi remains off. Holding touch opens the Daily Goal captive portal. Its approved page posts browser `Date.now()` to `/api/v1/time/browser`, then saves the selected goal through `/api/v1/daily-goal`. That timestamp is the authoritative `BROWSER_TRUSTED` source for the current boot. The firmware stores an UTC anchor plus ESP32's 64-bit monotonic timer; all later time is derived from that pair, so normal `millis()` wraparound does not affect it.

If a captive assistant browser blocks JavaScript, the page cannot make either JSON request; no goal or date is fabricated. The owner can use the existing physical double-tap exit to continue Focus offline. The dedicated Clock flow remains the one-shot saved-Wi-Fi/NTP fallback. A valid NTP anchor is never replaced by lower-confidence browser time; browser time is otherwise the first trusted anchor for the boot.

Completed Focus segments before a trusted time are held only in RAM with monotonic timestamps. When a same-boot browser/NTP anchor arrives, BMO places them on their correct local dates. Segments from a previous power cycle remain unresolved lifetime time rather than being assigned to a guessed calendar day.

## UI contract

- The `SET DAILY GOAL` gate appears on the first Focus entry of each boot when today’s goal is not already known. **Tap** skips directly into offline Focus for that boot; **hold** opens the Daily Goal portal and its Wi-Fi instructions. Double-tap returns to the main menu.
- The goal is assigned only after a trusted calendar exists; a failed fallback never silently assigns it to an arbitrary date.
- Settings retains timezone and 12/24-hour display preferences. Browser timezone is adopted only when it is in BMO's supported timezone map.
- Closing any portal or leaving Clock must not leave the radio on.

## Timing constants

- Daily Goal response-to-close delay: 700 ms after a successful API save.
- Clock saved-Wi-Fi association budget: 15 seconds.
- Clock NTP budget: 12 seconds.
- Remote background check cadence: 24 hours.
- Portal inactivity: Settings/Scratch/Focus Goal 10 minutes; Progress 5 minutes without associated clients.
