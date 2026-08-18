// Letterboxd reviews on Inkplate 10.
//
// Each wake: pick the next profile in the rotation, fetch one review from it
// that has not been shown recently, draw it, and go back to deep sleep. Only
// one profile is fetched per wake, so the cost of a refresh does not grow with
// the length of the profile list.
//
// Rotation state lives in RTC memory, which survives deep sleep, so the board
// picks up where it left off without needing storage or a server.
//
// Configure everything in config.h. Serial monitor at 115200.

#include "Inkplate.h"

#include "LetterboxdFeed.h"
#include "ReviewRenderer.h"
#include "config.h"

#include <WiFi.h>
#include <esp_random.h>
#include <esp_sleep.h>
#include <sys/time.h>
#include <time.h>

Inkplate display(INKPLATE_3BIT);

// ---------------------------------------------------------------------------
// State that survives deep sleep
// ---------------------------------------------------------------------------

// RTC memory is not zeroed on wake, and initialisers only apply on a cold
// boot, so a magic value is the reliable way to tell the two apart.
#define LB_STATE_MAGIC 0x4C425231UL // "LBR1"

RTC_DATA_ATTR static uint32_t stMagic;
RTC_DATA_ATTR static int32_t stProfile;  // index of the last profile shown
RTC_DATA_ATTR static uint32_t stWakes;
RTC_DATA_ATTR static uint16_t stRecentCount;
RTC_DATA_ATTR static uint16_t stRecentHead;
RTC_DATA_ATTR static uint32_t stRecent[LB_RECENT_MAX];

// Avatar URLs, one per configured profile. Scraping one costs ~45 KB of HTML,
// but the URL barely ever changes, so it is fetched once per profile per boot
// and kept here. RTC memory does not survive a power cycle, which just means
// each profile is scraped again once after a restart.
RTC_DATA_ATTR static char stAvatar[LB_PROFILE_COUNT][LB_AVATAR_URL_MAX];

// FNV-1a. Storing a hash of each guid rather than the string itself keeps the
// recent-history ring small enough to sit in RTC memory.
static uint32_t guidHash(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s)
    {
        h ^= (uint8_t)*s++;
        h *= 16777619u;
    }
    return h;
}

static bool recentlyShown(uint32_t h)
{
    for (uint16_t i = 0; i < stRecentCount; i++)
        if (stRecent[i] == h)
            return true;
    return false;
}

static void markShown(uint32_t h)
{
    if (recentlyShown(h))
        return;
    stRecent[stRecentHead] = h;
    stRecentHead = (uint16_t)((stRecentHead + 1) % LB_RECENT_MAX);
    if (stRecentCount < LB_RECENT_MAX)
        stRecentCount++;
}

// ---------------------------------------------------------------------------
// Choosing a review
// ---------------------------------------------------------------------------

struct Selector
{
    bool haveNewest;
    bool havePick;
    uint32_t unseen;  // candidates considered so far, for the sampling below
    LbReview newest;  // newest review regardless of history, as a fallback
    LbReview pick;    // the randomly chosen not-recently-shown review
};

// Two LbReviews is ~3 KB, so keep it out of the stack.
static Selector sel;

// Reservoir sampling: hold one candidate and replace it with probability 1/n as
// the nth unseen review arrives, which leaves every unseen review equally
// likely. It picks uniformly in a single streaming pass without needing to know
// the count up front or hold more than one review in memory.
//
// The cost is that the whole feed has to be read, since any later item might win
// the draw. That is the price of a uniform pick rather than "the newest one".
static bool selectReview(const LbReview &r, void *ctx)
{
    Selector *s = (Selector *)ctx;

    if (!s->haveNewest)
    {
        s->newest = r;
        s->haveNewest = true;
    }

    if (!recentlyShown(guidHash(r.guid)))
    {
        s->unseen++;
        if (esp_random() % s->unseen == 0)
        {
            s->pick = r;
            s->havePick = true;
        }
    }
    return true; // keep reading; a later item may still be drawn
}

// ---------------------------------------------------------------------------
// Time
// ---------------------------------------------------------------------------

// Sanity threshold: anything earlier means the clock was never set.
#define LB_EPOCH_SANE 1600000000UL

// Seed the system clock from the battery-backed RTC. No network needed, which
// is what lets a quiet-hours wake skip WiFi entirely.
static bool seedClockFromRtc()
{
    setenv("TZ", LB_TZ, 1);
    tzset();

    if (!display.rtc.isSet())
        return false;

    uint32_t epoch = display.rtc.getEpoch();
    if (epoch < LB_EPOCH_SANE)
        return false;

    struct timeval tv;
    tv.tv_sec = (time_t)epoch;
    tv.tv_usec = 0;
    settimeofday(&tv, nullptr);
    return true;
}

static bool syncNtp()
{
    configTzTime(LB_TZ, LB_NTP_SERVER_1, LB_NTP_SERVER_2);

    struct tm t;
    if (!getLocalTime(&t, 8000))
    {
        Serial.println("  [warn] NTP sync failed");
        return false;
    }

    // Keep the hardware RTC in step so later wakes know the time for free.
    display.rtc.setEpoch((uint32_t)time(nullptr));
    return true;
}

#if LB_QUIET_HOURS
static bool inQuietHours(const struct tm &t)
{
    if (LB_QUIET_START == LB_QUIET_END)
        return false;
    if (LB_QUIET_START < LB_QUIET_END)
        return t.tm_hour >= LB_QUIET_START && t.tm_hour < LB_QUIET_END;
    return t.tm_hour >= LB_QUIET_START || t.tm_hour < LB_QUIET_END; // wraps midnight
}

static uint32_t secondsUntilQuietEnd(const struct tm &t)
{
    long now = t.tm_hour * 3600L + t.tm_min * 60L + t.tm_sec;
    long end = LB_QUIET_END * 3600L;
    long delta = end - now;
    if (delta <= 0)
        delta += 24 * 3600L;
    return (uint32_t)delta;
}
#endif

// ---------------------------------------------------------------------------
// Sleep
// ---------------------------------------------------------------------------

// Never returns.
static void sleepFor(uint32_t seconds)
{
    if (seconds < 5)
        seconds = 5;
    Serial.printf("sleeping %lu s\n\n", (unsigned long)seconds);
    Serial.flush();

    esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
    esp_deep_sleep_start();
}

static void sleepUntilNextRefresh()
{
    sleepFor((uint32_t)LB_REFRESH_MINUTES * 60UL);
}

// ---------------------------------------------------------------------------

static bool connectWifi(uint32_t timeoutMs)
{
    Serial.printf("WiFi \"%s\"", WIFI_SSID);
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASS);

    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < timeoutMs)
    {
        delay(400);
        Serial.print(".");
    }
    Serial.println();

    if (WiFi.status() != WL_CONNECTED)
        return false;

    Serial.printf("  %s, RSSI %d dBm\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
    return true;
}

static void wifiOff()
{
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}

void setup()
{
    Serial.begin(115200);
    delay(200);

    display.begin();

    const bool cold = (stMagic != LB_STATE_MAGIC);
    if (cold)
    {
        stMagic = LB_STATE_MAGIC;
        stProfile = -1; // so the first rotation lands on profile 0
        stWakes = 0;
        stRecentCount = 0;
        stRecentHead = 0;
        for (int i = 0; i < LB_PROFILE_COUNT; i++)
            stAvatar[i][0] = 0;
    }
    stWakes++;

    Serial.printf("\n=== wake %lu%s ===\n", (unsigned long)stWakes,
                  cold ? " (cold boot)" : "");

    seedClockFromRtc();

#if LB_QUIET_HOURS
    {
        time_t now = time(nullptr);
        struct tm lt;
        if (now > (time_t)LB_EPOCH_SANE && localtime_r(&now, &lt) && inQuietHours(lt))
        {
            Serial.printf("quiet hours (%02d:%02d local), skipping refresh\n", lt.tm_hour,
                          lt.tm_min);
            sleepFor(secondsUntilQuietEnd(lt));
        }
    }
#endif

    if (!connectWifi(30000))
    {
        // E-paper holds its last image without power, so a failed wake should
        // leave the previous review up rather than blanking the panel.
        Serial.println("no WiFi; leaving the current image up");
        if (cold)
        {
            display.clearDisplay();
            renderMessage(display, "No WiFi",
                          "Check WIFI_SSID and WIFI_PASS in config.h.");
            display.display();
        }
        sleepUntilNextRefresh();
    }

    syncNtp();

    // Visit the profiles in a fresh random order each wake. Shuffling rather
    // than picking one at random keeps the fallback unbiased: a plain random
    // index plus "try the next one" would over-pick whichever profile happens
    // to follow the ones with no reviews.
    uint8_t order[LB_PROFILE_COUNT];
    for (int i = 0; i < LB_PROFILE_COUNT; i++)
        order[i] = (uint8_t)i;
    for (int i = LB_PROFILE_COUNT - 1; i > 0; i--)
    {
        uint32_t j = esp_random() % (uint32_t)(i + 1);
        uint8_t t = order[i];
        order[i] = order[j];
        order[j] = t;
    }

    // Send last wake's profile to the back so the same person does not come up
    // twice running, unless nobody else has anything to show.
    if (stProfile >= 0 && LB_PROFILE_COUNT > 1)
    {
        for (int i = 0; i < LB_PROFILE_COUNT - 1; i++)
        {
            if (order[i] == (uint8_t)stProfile)
            {
                memmove(&order[i], &order[i + 1], (size_t)(LB_PROFILE_COUNT - 1 - i));
                order[LB_PROFILE_COUNT - 1] = (uint8_t)stProfile;
                break;
            }
        }
    }

    // Last-resort copy, kept only for the case where no profile anywhere has an
    // unseen review. It needs its own storage because `sel` is overwritten by
    // each subsequent fetch.
    static LbReview fallback;
    bool haveFallback = false;
    int fallbackIdx = -1;

    LbReview *chosen = nullptr;
    for (int tried = 0; tried < LB_PROFILE_COUNT && !chosen; tried++)
    {
        const int idx = order[tried];
        const char *user = LB_PROFILES[idx];
        Serial.printf("profile %d/%d: %s\n", idx + 1, LB_PROFILE_COUNT, user);

        sel.haveNewest = false;
        sel.havePick = false;
        sel.unseen = 0;

        uint32_t t0 = millis();
        int result = lbFetchReviews(user, selectReview, &sel);
        Serial.printf("  fetch %lu ms (result %d, %lu unseen)\n",
                      (unsigned long)(millis() - t0), result, (unsigned long)sel.unseen);

        if (sel.havePick)
        {
            chosen = &sel.pick;
            stProfile = idx;
        }
        else if (sel.haveNewest)
        {
            // Everything this profile has is still in the recent ring. Move on
            // rather than re-showing it: otherwise a profile with one or two
            // reviews would take an equal share of the rotation and repeat
            // those reviews every few hours.
            Serial.println("  all seen recently, skipping");
            if (!haveFallback)
            {
                fallback = sel.newest;
                fallbackIdx = idx;
                haveFallback = true;
            }
        }
        else
            Serial.println("  no reviews with prose, trying another profile");
    }

    if (!chosen && haveFallback)
    {
        // Every profile is exhausted, which needs the recent ring to be larger
        // than the whole corpus. Show something rather than nothing.
        Serial.println("nothing unseen anywhere, reusing newest");
        chosen = &fallback;
        stProfile = fallbackIdx;
    }

    if (!chosen)
    {
        Serial.println("no reviews found on any profile");
        if (cold)
        {
            display.clearDisplay();
            renderMessage(display, "No reviews yet",
                          "None of the configured profiles have a written review.");
            display.display();
        }
        wifiOff();
        sleepUntilNextRefresh();
    }

    markShown(guidHash(chosen->guid));

    Serial.printf("  %s (%s) by %s, rating %.1f\n", chosen->filmTitle, chosen->filmYear,
                  chosen->member, chosen->rating);
    Serial.printf("  %s\n", chosen->body);

    // Fetch this profile's avatar URL if we have not already tried. Not every
    // member has one -- accounts on the default avatar have no image in the
    // markup at all -- so a failure is cached as a sentinel rather than retried,
    // which would otherwise cost a ~45 KB page fetch on every appearance.
    if (stProfile >= 0 && stAvatar[stProfile][0] == 0)
    {
        uint32_t ta = millis();
        int rc = lbFetchAvatarUrl(LB_PROFILES[stProfile], stAvatar[stProfile],
                                  LB_AVATAR_URL_MAX);
        if (rc != 0 || stAvatar[stProfile][0] != 'h')
        {
            stAvatar[stProfile][0] = '-'; // tried, none available
            stAvatar[stProfile][1] = 0;
        }
        Serial.printf("  avatar scrape %lu ms (%d): %s\n", (unsigned long)(millis() - ta), rc,
                      stAvatar[stProfile][0] == 'h' ? stAvatar[stProfile] : "none");
    }

    // Only a real URL reaches the renderer; the sentinel means "no avatar".
    const char *avatarUrl = nullptr;
    if (stProfile >= 0 && stAvatar[stProfile][0] == 'h')
        avatarUrl = stAvatar[stProfile];

    display.clearDisplay();

    // Poster and avatar are both fetched inside renderReview(), so WiFi stays up.
    uint32_t t0 = millis();
    renderReview(display, *chosen, avatarUrl);
    Serial.printf("  render (incl. poster) %lu ms\n", (unsigned long)(millis() - t0));

    wifiOff(); // radio off before the refresh, which needs no network

    t0 = millis();
    display.display();
    Serial.printf("  panel refresh %lu ms\n", (unsigned long)(millis() - t0));
    Serial.printf("free heap: %lu bytes, recent ring %u/%d\n",
                  (unsigned long)ESP.getFreeHeap(), stRecentCount, LB_RECENT_MAX);

    sleepUntilNextRefresh();
}

void loop()
{
    // Unreachable: setup() always ends in deep sleep, which restarts from the
    // top on wake.
}
