#ifndef LETTERBOXD_FEED_H
#define LETTERBOXD_FEED_H

#include <Arduino.h>

// A single reviewed film pulled from a member's RSS feed.
//
// Only entries that carry actual review prose are reported. A Letterboxd feed
// is mostly bare diary entries (poster + "Watched on <date>." and nothing
// else) plus the occasional published list, and neither is worth showing.
struct LbReview
{
    char member[40];     // display name, e.g. "Rhys" (from dc:creator)
    char handle[40];     // profile username, e.g. "greasybacon". Not in the
                         // feed body; filled in from the requested profile.
    char filmTitle[96];  // e.g. "Mortal Kombat II"
    char filmYear[8];    // e.g. "2026"
    float rating;        // 0.5 - 5.0 in half steps, or -1.0 if unrated
    bool rewatch;
    char watchedDate[12]; // ISO, e.g. "2026-08-13"
    char guid[48];        // stable id, e.g. "letterboxd-watch-1448219986"
    char link[160];       // permalink to this review on letterboxd.com, used
                          // for the QR code. Review-specific, not just the
                          // film: a second review of the same film gets /2/.
    char posterUrl[224];  // JPEG, rewritten to 300x450 (see LB_POSTER_W/H)
    char body[1024];      // review text, tags stripped, entities decoded
};

// The poster size we request. Letterboxd only serves a fixed set of rendered
// sizes (400x600 for example returns 403), and Inkplate's JPEG decoder can
// only downscale, so we ask for the largest size that still fits the layout.
#define LB_POSTER_W 300
#define LB_POSTER_H 450

// Avatars are not in the RSS feed, but a member's /films/ page carries exactly
// one avatar reference -- their own -- so it can be lifted from there without
// having to work out which of many reviewers an image belongs to.
//
// The size served in the page markup is 48px; this rewrites it to 80px, which
// the CDN also offers (it only serves a fixed set: 48, 80, 120, 220, 300, 1000).
#define LB_AVATAR_PX 80

// Avatars come in two flavours: locally uploaded ones give a short path, while
// ones carried over from Twitter embed the whole original URL and run to ~147
// characters. Sized for the long form with headroom -- the first attempt at 112
// silently truncated the Twitter ones and lost the size suffix.
#define LB_AVATAR_URL_MAX 176

// Fetch the avatar URL for `username` into `out`. Returns 0 on success or an
// LB_ERR_* code. The URL is stable for long stretches, so callers are expected
// to cache it rather than call this every refresh: the avatar reference sits
// ~45 KB into a ~200 KB page, and there is no earlier marker to stop at.
int lbFetchAvatarUrl(const char *username, char *out, size_t outCap);

// Called once per review found. Return false to stop parsing early, which is
// what the rotation does once it has the entry it wants.
typedef bool (*LbReviewHandler)(const LbReview &review, void *ctx);

// Error codes (all negative). Positive return values are a review count.
enum
{
    LB_ERR_WIFI = -1,     // not associated with an access point
    LB_ERR_CONNECT = -2,  // TLS / TCP failure reaching letterboxd.com
    LB_ERR_HTTP = -3,     // non-200 response (404 = no such profile; 403 =
                          // the User-Agent landed on a blocklist)
    LB_ERR_EMPTY = -4,    // 200 but no <item> elements at all
};

// Fetch https://letterboxd.com/<username>/rss/ and invoke `cb` for each review.
// The feed is parsed as it streams in, one <item> at a time, so peak memory is
// a single item buffer rather than the whole ~46 KB document.
//
// Returns the number of reviews passed to `cb`, or an LB_ERR_* code.
int lbFetchReviews(const char *username, LbReviewHandler cb, void *ctx);

// Exposed for the renderer: collapse UTF-8 and HTML entities down to plain
// ASCII, in place. The bundled Adafruit GFX fonts have no glyphs above 0x7E,
// so accented characters and smart quotes would otherwise render as noise.
void lbSanitizeToAscii(char *s);

#endif // LETTERBOXD_FEED_H
