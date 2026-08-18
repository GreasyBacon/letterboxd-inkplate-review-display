#include "LetterboxdFeed.h"
#include "config.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

// Most items are under 2 KB, but a long review pushes far past that: one
// observed feed has items up to 26 KB. The buffer does not need to hold a whole
// item, because the panel only ever shows around a thousand characters of prose
// and every other field precedes the description -- an over-long description is
// simply clipped (see parseItem) rather than costing us the review.
#define LB_ITEM_MAX 8192

// Upper bound on items examined per fetch. Feeds run to 100 items and streaming
// all of them costs real time on the wire, so stop once it is clear the rest is
// history we have already shown.
#define LB_MAX_ITEMS 50

#define LB_IO_TIMEOUT 15000

// Letterboxd flags a spoiler review two ways: a "(contains spoilers)" suffix on
// the item's <title>, and a generated first paragraph in the description. Every
// flagged review checked carried both (9 of 333 across 15 feeds), so either
// would do -- testing both means a change to one does not let spoilers through.
#define LB_SPOILER_TITLE_MARK "(contains spoilers)"
#define LB_SPOILER_BODY_MARK "<em>This review may contain spoilers.</em>"

// ---------------------------------------------------------------------------
// Bounded capture buffer
// ---------------------------------------------------------------------------

struct Capture
{
    char *buf; // nullptr to discard what is read
    size_t cap;
    size_t len;
    bool overflow;
};

static inline void capAppend(Capture &c, char ch)
{
    if (!c.buf)
        return;
    if (c.len + 1 < c.cap)
        c.buf[c.len++] = ch;
    else
        c.overflow = true;
}

// Read from `s` until `marker` has been consumed, appending everything before
// it to `cap`. Returns false if the stream ran dry or stalled first.
//
// On a partial-match failure this restarts matching at the current character,
// which is only correct when marker[0] does not reappear later in the marker.
// Every marker used here starts with '<' and contains no other '<', so that
// holds. Revisit if you add one that does not.
static bool scanFor(WiFiClient *s, const char *marker, Capture &cap, size_t maxBytes = 0)
{
    const size_t mlen = strlen(marker);
    size_t m = 0;
    size_t read = 0;
    uint32_t lastData = millis();

    for (;;)
    {
        if (maxBytes && read >= maxBytes)
            return false; // searched far enough
        if (!s->available())
        {
            if (!s->connected())
                return false; // closed and drained
            if (millis() - lastData > LB_IO_TIMEOUT)
                return false;
            delay(2);
            continue;
        }

        int ci = s->read();
        if (ci < 0)
            continue;
        lastData = millis();
        read++;
        const char c = (char)ci;

        if (c == marker[m])
        {
            if (++m == mlen)
            {
                if (cap.buf)
                    cap.buf[cap.len] = '\0';
                return true;
            }
            continue;
        }

        if (m > 0)
        {
            // Those bytes were content after all, not the marker.
            for (size_t k = 0; k < m; k++)
                capAppend(cap, marker[k]);
            m = 0;
            if (c == marker[0])
            {
                m = 1;
                continue;
            }
        }
        capAppend(cap, c);
    }
}

// ---------------------------------------------------------------------------
// Text normalisation
// ---------------------------------------------------------------------------

// Latin-1 letters folded to their unaccented ASCII base.
static const char *LATIN1_UPPER = "AAAAAA?CEEEEIIIIDNOOOOOxOUUUUY?s";
static const char *LATIN1_LOWER = "aaaaaa?ceeeeiiiidnooooo/ouuuuy?y";

// Write a printable ASCII approximation of `cp` into `out` (up to 3 bytes).
// Returns how many bytes were written.
static size_t asciiForCodepoint(uint32_t cp, char *out)
{
    if (cp >= 0x20 && cp < 0x7F)
    {
        out[0] = (char)cp;
        return 1;
    }

    switch (cp)
    {
    case 0x09:
    case 0x0A:
        out[0] = (char)cp;
        return 1;
    case 0x00A0: // no-break space
        out[0] = ' ';
        return 1;
    case 0x2018: // curly quotes
    case 0x2019:
    case 0x201B:
        out[0] = '\'';
        return 1;
    case 0x201C:
    case 0x201D:
        out[0] = '"';
        return 1;
    case 0x2013: // en dash
        out[0] = '-';
        return 1;
    case 0x2014: // em dash
        out[0] = '-';
        out[1] = '-';
        return 2;
    case 0x2026: // ellipsis
        out[0] = out[1] = out[2] = '.';
        return 3;
    case 0x2605: // black star
    case 0x00BD:
        out[0] = '*';
        return 1;
    case 0x00C6: // AE
        out[0] = 'A';
        out[1] = 'E';
        return 2;
    case 0x00E6:
        out[0] = 'a';
        out[1] = 'e';
        return 2;
    case 0x00DF: // sharp s
        out[0] = out[1] = 's';
        return 2;
    case 0x00DE: // thorn
        out[0] = 'T';
        out[1] = 'h';
        return 2;
    case 0x00FE:
        out[0] = 't';
        out[1] = 'h';
        return 2;
    default:
        break;
    }

    if (cp >= 0x00C0 && cp <= 0x00DF)
    {
        out[0] = LATIN1_UPPER[cp - 0x00C0];
        return 1;
    }
    if (cp >= 0x00E0 && cp <= 0x00FF)
    {
        out[0] = LATIN1_LOWER[cp - 0x00E0];
        return 1;
    }

    out[0] = '?';
    return 1;
}

struct NamedEntity
{
    const char *name;
    uint32_t cp;
};

static const NamedEntity NAMED_ENTITIES[] = {
    {"amp", '&'},      {"lt", '<'},        {"gt", '>'},        {"quot", '"'},
    {"apos", '\''},    {"nbsp", 0x00A0},   {"hellip", 0x2026}, {"mdash", 0x2014},
    {"ndash", 0x2013}, {"rsquo", 0x2019},  {"lsquo", 0x2018},  {"ldquo", 0x201C},
    {"rdquo", 0x201D}, {"middot", '-'},    {"deg", 'o'},       {"eacute", 0x00E9},
};

void lbSanitizeToAscii(char *s)
{
    const char *src = s;
    char *dst = s;
    char tmp[4];

    while (*src)
    {
        if (*src == '&')
        {
            const char *semi = strchr(src, ';');
            if (semi && (semi - src) <= 10)
            {
                char name[12];
                size_t n = semi - src - 1;
                memcpy(name, src + 1, n);
                name[n] = '\0';

                uint32_t cp = 0;
                bool ok = false;

                if (name[0] == '#')
                {
                    // &#039; and &#x2019; forms
                    cp = (name[1] == 'x' || name[1] == 'X')
                             ? (uint32_t)strtoul(name + 2, nullptr, 16)
                             : (uint32_t)strtoul(name + 1, nullptr, 10);
                    ok = cp != 0;
                }
                else
                {
                    for (const NamedEntity &e : NAMED_ENTITIES)
                        if (!strcmp(name, e.name))
                        {
                            cp = e.cp;
                            ok = true;
                            break;
                        }
                }

                if (ok)
                {
                    size_t w = asciiForCodepoint(cp, tmp);
                    for (size_t k = 0; k < w; k++)
                        *dst++ = tmp[k];
                    src = semi + 1;
                    continue;
                }
            }
            *dst++ = *src++;
            continue;
        }

        if ((uint8_t)*src < 0x80)
        {
            *dst++ = *src++;
            continue;
        }

        // Decode one UTF-8 sequence.
        uint8_t b0 = (uint8_t)*src;
        uint32_t cp = 0;
        int extra = 0;
        if ((b0 & 0xE0) == 0xC0)
        {
            cp = b0 & 0x1F;
            extra = 1;
        }
        else if ((b0 & 0xF0) == 0xE0)
        {
            cp = b0 & 0x0F;
            extra = 2;
        }
        else if ((b0 & 0xF8) == 0xF0)
        {
            cp = b0 & 0x07;
            extra = 3;
        }
        else
        {
            src++; // stray continuation byte
            continue;
        }

        src++;
        bool valid = true;
        for (int k = 0; k < extra; k++)
        {
            if (((uint8_t)*src & 0xC0) != 0x80)
            {
                valid = false;
                break;
            }
            cp = (cp << 6) | ((uint8_t)*src & 0x3F);
            src++;
        }
        if (!valid)
            continue;

        size_t w = asciiForCodepoint(cp, tmp);
        for (size_t k = 0; k < w; k++)
            *dst++ = tmp[k];
    }
    *dst = '\0';
}

// Squeeze runs of spaces, cap blank lines at one, and trim the ends.
static void collapseWhitespace(char *s)
{
    const char *src = s;
    char *dst = s;
    int pendingNl = 0;
    bool pendingSp = false;
    bool started = false;

    while (*src)
    {
        char c = *src++;
        if (c == '\r' || c == '\t')
            c = ' ';

        if (c == '\n')
        {
            if (started && pendingNl < 2)
                pendingNl++;
            pendingSp = false;
            continue;
        }
        if (c == ' ')
        {
            if (started)
                pendingSp = true;
            continue;
        }

        if (started)
        {
            while (pendingNl > 0)
            {
                *dst++ = '\n';
                pendingNl--;
            }
            if (pendingSp)
                *dst++ = ' ';
        }
        pendingNl = 0;
        pendingSp = false;
        started = true;
        *dst++ = c;
    }
    *dst = '\0';
}

static void trimInPlace(char *s)
{
    char *p = s;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        p++;
    if (p != s)
        memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == '\t'))
        s[--n] = '\0';
}

// ---------------------------------------------------------------------------
// Field extraction
// ---------------------------------------------------------------------------

// Pull the text content of <tag>...</tag>. Tolerates attributes on the opening
// tag (<guid isPermaLink="false">) and rejects longer tags that merely share a
// prefix with `tag`.
static bool tagValue(const char *src, const char *tag, char *out, size_t outCap)
{
    char open[40];
    snprintf(open, sizeof(open), "<%s", tag);

    const char *p = src;
    for (;;)
    {
        p = strstr(p, open);
        if (!p)
            return false;
        const char *after = p + strlen(open);
        if (*after == '>' || *after == ' ' || *after == '/')
        {
            p = after;
            break;
        }
        p += strlen(open);
    }

    p = strchr(p, '>');
    if (!p)
        return false;
    p++;

    char close[40];
    snprintf(close, sizeof(close), "</%s>", tag);
    const char *e = strstr(p, close);
    if (!e)
        return false;

    size_t n = (size_t)(e - p);
    if (n >= outCap)
        n = outCap - 1;
    memcpy(out, p, n);
    out[n] = '\0';
    trimInPlace(out);
    return true;
}

// Swap the 600x900 poster render for the smaller one. Letterboxd only serves a
// fixed set of sizes, so this is a literal substitution rather than arithmetic.
static void shrinkPosterUrl(char *url, size_t cap)
{
    const char *from = "0-600-0-900-crop";
    const char *to = "0-300-0-450-crop";
    char *at = strstr(url, from);
    if (!at)
        return;
    (void)cap; // same length, so the copy is always safe
    memcpy(at, to, strlen(to));
}

// Turn the description HTML into plain text, and lift the poster URL out of it.
static void htmlToText(const char *html, char *out, size_t outCap, char *poster, size_t posterCap)
{
    poster[0] = '\0';
    const char *img = strstr(html, "<img");
    if (img)
    {
        const char *src = strstr(img, "src=\"");
        if (src)
        {
            src += 5;
            const char *e = strchr(src, '"');
            if (e)
            {
                size_t n = (size_t)(e - src);
                if (n >= posterCap)
                    n = posterCap - 1;
                memcpy(poster, src, n);
                poster[n] = '\0';
                lbSanitizeToAscii(poster); // URLs carry &amp; in query strings

                // Drop the ?v= cache-buster. The CDN serves the same bytes
                // without it, and leaving it on defeats any consumer that
                // sniffs the file extension (the library's own Image::draw
                // rejects more than four characters after the last dot).
                char *query = strchr(poster, '?');
                if (query)
                    *query = '\0';

                shrinkPosterUrl(poster, posterCap);
            }
        }
    }

    // The diary line ("Watched on Thursday August 13, 2026.") is always the
    // final paragraph. Cut from the last occurrence so a review that happens
    // to contain the same words is not truncated early.
    static const char *const DIARY_LINES[] = {"<p>Watched on ", "<p>Rewatched on "};
    const char *end = html + strlen(html);
    for (size_t i = 0; i < sizeof(DIARY_LINES) / sizeof(DIARY_LINES[0]); i++)
    {
        const char *last = nullptr;
        for (const char *p = html; (p = strstr(p, DIARY_LINES[i])) != nullptr; p += 2)
            last = p;
        if (last && last < end)
            end = last;
    }

    size_t n = 0;
    for (const char *p = html; p < end; p++)
    {
        if (*p == '<')
        {
            const char *t = p + 1;
            if (*t == '/')
                t++;
            // Block-level tags become line breaks; everything else (<i>, <a>,
            // <em>...) just disappears.
            if (t[0] == 'p' || t[0] == 'u' || (t[0] == 'b' && t[1] == 'r') ||
                (t[0] == 'l' && t[1] == 'i'))
            {
                if (n + 1 < outCap)
                    out[n++] = '\n';
            }
            while (p < end && *p != '>')
                p++;
            continue;
        }
        if (n + 1 < outCap)
            out[n++] = *p;
    }
    out[n] = '\0';

    lbSanitizeToAscii(out);
    collapseWhitespace(out);
}

// Fill `r` from one <item> body. Returns false for anything that is not a film
// review: published lists, and bare diary entries with no prose.
//
// `fallbackName` is used when the item's own <dc:creator> is unavailable, which
// happens when a long description pushes it past the end of the buffer.
static bool parseItem(const char *item, LbReview &r, const char *fallbackName)
{
    memset(&r, 0, sizeof(r));
    r.rating = -1.0f;

    if (!tagValue(item, "guid", r.guid, sizeof(r.guid)))
        return false;
    // Lists share the feed with diary entries but have no film attached.
    if (strstr(r.guid, "letterboxd-list-"))
        return false;

    if (!tagValue(item, "letterboxd:filmTitle", r.filmTitle, sizeof(r.filmTitle)))
        return false;

    tagValue(item, "link", r.link, sizeof(r.link));
    tagValue(item, "letterboxd:filmYear", r.filmYear, sizeof(r.filmYear));
    tagValue(item, "letterboxd:watchedDate", r.watchedDate, sizeof(r.watchedDate));
    tagValue(item, "dc:creator", r.member, sizeof(r.member));

    char scratch[16];
    if (tagValue(item, "letterboxd:memberRating", scratch, sizeof(scratch)))
        r.rating = atof(scratch);
    if (tagValue(item, "letterboxd:rewatch", scratch, sizeof(scratch)))
        r.rewatch = !strcasecmp(scratch, "Yes");

    // The description is wrapped in CDATA, so its HTML entities arrive intact
    // rather than being unescaped by an XML parser.
    const char *cd = strstr(item, "<![CDATA[");
    if (!cd)
        return false;

    // Spoiler check, title side. Scoped to the part of the item before the
    // description so a review that merely says "(contains spoilers)" in its own
    // prose is not mistaken for a flagged one.
    const char *mark = strstr(item, LB_SPOILER_TITLE_MARK);
    if (mark && mark < cd)
        return false;
    cd += 9;
    const char *cdEnd = strstr(cd, "]]>");
    if (!cdEnd)
        // The description outran the buffer, so the closing marker never
        // arrived. Use what we have: only the tail of a very long review is
        // lost, and the panel shows far less than this anyway. Dropping the
        // review instead would lose whole profiles' worth of entries.
        cdEnd = cd + strlen(cd);

    size_t len = (size_t)(cdEnd - cd);
    char *desc = (char *)malloc(len + 1);
    if (!desc)
        return false;
    memcpy(desc, cd, len);
    desc[len] = '\0';

    // Spoiler check, description side.
    if (strstr(desc, LB_SPOILER_BODY_MARK))
    {
        free(desc);
        return false;
    }

    htmlToText(desc, r.body, sizeof(r.body), r.posterUrl, sizeof(r.posterUrl));
    free(desc);

    lbSanitizeToAscii(r.filmTitle);
    lbSanitizeToAscii(r.member);
    if (!r.member[0] && fallbackName && fallbackName[0])
        snprintf(r.member, sizeof(r.member), "%s", fallbackName);

    return r.body[0] != '\0';
}

// ---------------------------------------------------------------------------
// Fetch
// ---------------------------------------------------------------------------

int lbFetchReviews(const char *username, LbReviewHandler cb, void *ctx)
{
    if (WiFi.status() != WL_CONNECTED)
        return LB_ERR_WIFI;

    char url[160];
    snprintf(url, sizeof(url), "https://letterboxd.com/%s/rss/", username);

    WiFiClientSecure secure;
    // Not validating the chain: the payload is public and read-only, and
    // pinning a CA would mean reflashing whenever Letterboxd rotates it.
    secure.setInsecure();

    HTTPClient http;
    if (!http.begin(secure, url))
        return LB_ERR_CONNECT;

    http.setUserAgent(LB_USER_AGENT);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(LB_IO_TIMEOUT);
    http.setReuse(false);
    http.addHeader("Accept", "application/rss+xml, application/xml;q=0.9, */*;q=0.8");
    http.addHeader("Accept-Language", "en-GB,en;q=0.9");

    int code = http.GET();
    if (code <= 0)
    {
        Serial.printf("  [err] GET failed: %s\n", http.errorToString(code).c_str());
        http.end();
        return LB_ERR_CONNECT;
    }
    if (code != HTTP_CODE_OK)
    {
        Serial.printf("  [err] HTTP %d%s\n", code,
                      code == 403   ? " (User-Agent blocked)"
                      : code == 404 ? " (no such profile?)"
                                    : "");
        http.end();
        return LB_ERR_HTTP;
    }

    WiFiClient *stream = http.getStreamPtr();
    char *item = (char *)malloc(LB_ITEM_MAX);
    if (!item)
    {
        http.end();
        return LB_ERR_CONNECT;
    }

    // The channel header carries the member's display name ("Letterboxd - Rhys")
    // and arrives before any item, so reading it here gives a name that does not
    // depend on an item surviving the buffer intact.
    char channelName[40] = {0};
    {
        Capture discard = {nullptr, 0, 0, false};
        char title[96];
        Capture cap = {title, sizeof(title), 0, false};
        if (scanFor(stream, "<title>", discard) && scanFor(stream, "</title>", cap))
        {
            lbSanitizeToAscii(title);
            trimInPlace(title);
            const char *name = title;
            const char *prefix = "Letterboxd - ";
            if (!strncmp(name, prefix, strlen(prefix)))
                name += strlen(prefix);
            snprintf(channelName, sizeof(channelName), "%s", name);
        }
    }

    int items = 0, found = 0;
    LbReview r;

    while (items < LB_MAX_ITEMS)
    {
        Capture discard = {nullptr, 0, 0, false};
        if (!scanFor(stream, "<item>", discard))
            break;

        Capture cap = {item, LB_ITEM_MAX, 0, false};
        if (!scanFor(stream, "</item>", cap))
            break;

        items++;
        if (cap.overflow)
            Serial.printf("  [warn] item %d over %d bytes, review text clipped\n", items,
                          LB_ITEM_MAX);

        if (parseItem(item, r, channelName))
        {
            // The feed carries the display name but never the username, so it
            // comes from the profile we asked for.
            snprintf(r.handle, sizeof(r.handle), "%s", username);
            found++;
            if (!cb(r, ctx))
                break;
        }
    }

    free(item);
    http.end();

    Serial.printf("  scanned %d items, %d with reviews\n", items, found);
    if (items == 0)
        return LB_ERR_EMPTY;
    return found;
}


// ---------------------------------------------------------------------------
// Avatar
// ---------------------------------------------------------------------------

#define LB_AVATAR_PREFIX "https://a.ltrbxd.com/resized/avatar/"

// Stop looking after this much of the page. The reference sat ~45 KB in across
// every profile checked; this leaves generous headroom without risking a scan
// through all 200 KB when the markup changes and the pattern is simply gone.
#define LB_AVATAR_SCAN_MAX 120000

int lbFetchAvatarUrl(const char *username, char *out, size_t outCap)
{
    if (!out || outCap == 0)
        return LB_ERR_CONNECT;
    out[0] = '\0';

    if (WiFi.status() != WL_CONNECTED)
        return LB_ERR_WIFI;

    char url[160];
    snprintf(url, sizeof(url), "https://letterboxd.com/%s/films/", username);

    WiFiClientSecure secure;
    secure.setInsecure();

    HTTPClient http;
    if (!http.begin(secure, url))
        return LB_ERR_CONNECT;

    http.setUserAgent(LB_USER_AGENT);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(LB_IO_TIMEOUT);
    http.setReuse(false);
    http.addHeader("Accept", "text/html,application/xhtml+xml");
    http.addHeader("Accept-Language", "en-GB,en;q=0.9");

    int code = http.GET();
    if (code <= 0)
    {
        http.end();
        return LB_ERR_CONNECT;
    }
    if (code != HTTP_CODE_OK)
    {
        // The profile *root* page is Cloudflare-challenged; /films/ is not, so
        // a 403 here means something changed upstream.
        Serial.printf("  [warn] avatar page HTTP %d for %s\n", code, username);
        http.end();
        return LB_ERR_HTTP;
    }

    WiFiClient *stream = http.getStreamPtr();

    Capture discard = {nullptr, 0, 0, false};
    bool found = scanFor(stream, LB_AVATAR_PREFIX, discard, LB_AVATAR_SCAN_MAX);

    char tail[192];
    Capture cap = {tail, sizeof(tail), 0, false};
    if (found)
        found = scanFor(stream, "\"", cap, sizeof(tail));

    http.end();

    if (!found)
    {
        Serial.printf("  [warn] no avatar found for %s\n", username);
        return LB_ERR_EMPTY;
    }

    // A clipped URL is worse than none: it looks valid, gets cached, and fails
    // every fetch thereafter. Refuse it instead.
    if (cap.overflow)
    {
        Serial.printf("  [warn] avatar URL too long for %s\n", username);
        return LB_ERR_EMPTY;
    }

    lbSanitizeToAscii(tail);
    char *query = strchr(tail, '?');
    if (query)
        *query = '\0';

    if (strlen(LB_AVATAR_PREFIX) + strlen(tail) >= outCap)
    {
        Serial.printf("  [warn] avatar URL exceeds %u bytes for %s\n", (unsigned)outCap,
                      username);
        return LB_ERR_EMPTY;
    }
    snprintf(out, outCap, "%s%s", LB_AVATAR_PREFIX, tail);

    // Ask for a size worth drawing. Same length, so the copy is in place.
    char *at = strstr(out, "-0-48-0-48-crop");
    if (at)
        memcpy(at, "-0-80-0-80-crop", 15);

    return 0;
}
