#ifndef CONFIG_H
#define CONFIG_H

// ---------------------------------------------------------------------------
// WiFi credentials live in secrets.h, which is gitignored so this file can be
// committed with the profile list and tuning intact. Copy secrets.h.example to
// secrets.h and fill it in.
// ---------------------------------------------------------------------------
#include "secrets.h"

// ---------------------------------------------------------------------------
// Letterboxd profiles to rotate through.
// These are the usernames as they appear in the profile URL, i.e. the
// "greasybacon" in https://letterboxd.com/greasybacon/
// ---------------------------------------------------------------------------
static const char *LB_PROFILES[] = {
    "greasybacon",
    "markmannion",
    "visualmedia",
    "taybenlor",
    "stieleh",
    "noodleborgy",
    "bookaboutmetals",
    "thrgamon",
    "adrianface",
    "demiadejuyigbe",
    "butterdog1",
    "guy_mont",
    "drewisgooden",
    "davidfarrier",
    "margaret_david"
};
static const int LB_PROFILE_COUNT = sizeof(LB_PROFILES) / sizeof(LB_PROFILES[0]);

// ---------------------------------------------------------------------------
// Letterboxd serves the feed to ordinary clients (curl, python-requests and
// the ESP32 default agent all get HTTP 200) but returns 403 to user agents it
// identifies as AI crawlers. A plain desktop UA sidesteps that category
// entirely, so it is cheap insurance rather than a hard requirement.
// ---------------------------------------------------------------------------
#define LB_USER_AGENT                                                          \
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, "    \
    "like Gecko) Chrome/120.0.0.0 Safari/537.36"

// ---------------------------------------------------------------------------
// Rotation
// ---------------------------------------------------------------------------
// Minutes asleep between refreshes. Wake count is what drains the battery
// (deep sleep draw is negligible next to it), so halving this roughly halves
// runtime. One profile is fetched per wake, not all of them.
#define LB_REFRESH_MINUTES 30

// How many recently shown reviews to remember, so the rotation does not repeat
// itself. Stored in RTC memory at 4 bytes each and survives deep sleep.
#define LB_RECENT_MAX 128

// ---------------------------------------------------------------------------
// Time
// ---------------------------------------------------------------------------
// POSIX timezone string, used for "watched 3 days ago" and for quiet hours.
// This form carries the DST rules, so it stays correct across changeovers.
//   Melbourne : "AEST-10AEDT,M10.1.0,M4.1.0/3"
//   UK        : "GMT0BST,M3.5.0/1,M10.5.0"
//   US East   : "EST5EDT,M3.2.0,M11.1.0"
#define LB_TZ "AEST-10AEDT,M10.1.0,M4.1.0/3"

#define LB_NTP_SERVER_1 "pool.ntp.org"
#define LB_NTP_SERVER_2 "time.google.com"

// ---------------------------------------------------------------------------
// Quiet hours (off by default)
// ---------------------------------------------------------------------------
// Set to 1 to skip refreshes overnight. The time comes from the onboard RTC,
// so a skipped wake costs no WiFi connection and no panel refresh. The panel
// keeps showing whatever was last drawn.
#define LB_QUIET_HOURS 0
#define LB_QUIET_START 23 // inclusive, local hour (0-23)
#define LB_QUIET_END 7    // exclusive, local hour (0-23)

// ---------------------------------------------------------------------------
// Battery thresholds (volts)
// ---------------------------------------------------------------------------
// Inkplate 10 measures the battery node through a voltage divider and has no
// charger-status line wired to the ESP32, so mains power has to be inferred
// from voltage rather than read directly. A single LiPo cell cannot exceed
// ~4.2 V on its own, so anything above LB_BATT_USB_V means an external supply
// is holding the rail up (or no cell is fitted at all).
//
// The measured voltage is printed to serial on every wake. If the readings on
// your board sit somewhere unexpected, calibrate these against them.
#define LB_BATT_USB_V 4.30f  // at or above this: running on cord power
#define LB_BATT_FULL_V 4.15f // treat as 100%
#define LB_BATT_LOW_V 3.50f  // at or below this: warn that it needs charging
#define LB_BATT_EMPTY_V 3.30f // treat as 0%
#define LB_BATT_SANE_V 2.50f // below this the reading is not a battery at all

#endif // CONFIG_H
