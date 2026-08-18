#include "ReviewRenderer.h"

#include "LetterboxdMark.h" // official mark, rasterised to 1-bit
#include "config.h"        // battery thresholds

#include <math.h>
#include <qrcode.h>
#include <time.h>

#include "Fonts/FreeSans12pt7b.h"
#include "Fonts/FreeSans18pt7b.h"
#include "Fonts/FreeSans24pt7b.h"
#include "Fonts/FreeSansBold12pt7b.h"
#include "Fonts/FreeSansBold24pt7b.h"

// --- palette (3-bit mode: 0 = black, 7 = white) ----------------------------
#define INK_BLACK 0
#define INK_DARK 2
#define INK_MID 4
#define INK_WHITE 7

// --- layout ----------------------------------------------------------------
#define SCREEN_W 1200
#define SCREEN_H 825
#define MARGIN 40

#define POSTER_X MARGIN

// Text column sits to the right of the poster.
#define COL_X (POSTER_X + LB_POSTER_W + 40)
#define COL_W (SCREEN_W - COL_X - MARGIN)

// The member name and watched date sit under the poster and must stop short of
// the review column. Display names are free text, so this is enforced rather
// than assumed.
#define LEFT_COL_W (COL_X - POSTER_X - 8)

#define TITLE_LINE_H 48
#define TITLE_MAX_LINES 3
// Distance from the top of the text block to the title's first baseline.
#define TITLE_BASELINE_DY (TITLE_LINE_H - 12)
#define YEAR_H 40
#define RATING_R 15
#define RATING_H 56
#define RULE_GAP_ABOVE 18
#define RULE_GAP_BELOW 46

#define META_NAME_DY 52 // below poster bottom
#define META_DATE_DY 32 // below the name

// Footer band reserved along the bottom of the panel: attribution on the left,
// power state on the right. Both columns are centred within the space above it
// so nothing can ever land on top of it.
#define FOOTER_H 46
#define FOOTER_BASELINE (SCREEN_H - MARGIN)

// QR code linking to this review on letterboxd.com. Three pixels per module
// keeps the worst case (37x37 at ECC LOW, which only a handful of URLs need)
// inside the vertical slack in the left column. The box is reserved at the
// worst-case size so the poster does not shift when a shorter URL needs fewer
// modules.
// Member avatar, lifted from their /films/ page and cached by the caller. It
// sits beside the name and spans the name and date rows, so it costs no extra
// vertical space.
#define AVATAR_GAP 12
#define AVATAR_RISE 24 // how far above the first name baseline the avatar starts

#define QR_MODULE_PX 3
#define QR_MODULES_MAX 37
#define QR_BOX (QR_MODULES_MAX * QR_MODULE_PX)

// Clearance between the bottom of the QR and the rule under the heading. The
// heading band is stretched as needed so the code always has room, whatever the
// film year and rating occupy.
#define QR_RULE_GAP 8

// Cap height of the year's digits in FreeSans18pt. The year is positioned by its
// baseline, so this is what lets the QR's top edge line up with the visible top
// of the year rather than with the invisible box around it.
#define YEAR_CAP_H 24

// Gap between the avatar/name block and the watched date below it.
#define DATE_GAP 24

// Lines allowed for the name/username block. The username always gets a line of
// its own, and a long display name can take two before it, so three is the
// working maximum. There is room for it now that the QR lives in the right
// column.
#define WHO_MAX_LINES 3

// Dithering the poster trades hard edges for smoother tone. Flip to 0 if the
// posters look noisy on the panel.
#define POSTER_DITHER 1

// Body text uses the largest of these that fits the space left over. Reviews
// range from a few words to a few hundred characters, so a fixed size either
// wastes the panel or overflows it.
struct BodyFont
{
    const GFXfont *font;
    int lineH;
};
static const BodyFont BODY_FONTS[] = {
    {&FreeSans24pt7b, 48},
    {&FreeSans18pt7b, 38},
    {&FreeSans12pt7b, 28},
};
static const int BODY_FONT_COUNT = sizeof(BODY_FONTS) / sizeof(BODY_FONTS[0]);

// ---------------------------------------------------------------------------
// "watched 3 days ago"
// ---------------------------------------------------------------------------

// Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's
// algorithm). Converting both dates to a day number makes the difference a
// plain subtraction, with no month-length or leap-year special cases.
static long daysFromCivil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097L + (long)doe - 719468;
}

// Write "watched 3 days ago" / "rewatched yesterday" into `out`.
//
// Falls back to the plain ISO date when the clock has not been set, which is
// honest rather than wrong: without a current date, "3 days ago" is a guess.
static void formatWatched(const LbReview &r, char *out, size_t outCap)
{
    const char *verb = r.rewatch ? "rewatched" : "watched";

    int y = 0, m = 0, d = 0;
    bool parsed = r.watchedDate[0] &&
                  sscanf(r.watchedDate, "%4d-%2d-%2d", &y, &m, &d) == 3 && m >= 1 && m <= 12 &&
                  d >= 1 && d <= 31;

    time_t nowSec = time(nullptr);
    struct tm nowTm;
    // Anything before 2021 means the clock was never set this boot.
    bool haveClock = nowSec > 1600000000 && localtime_r(&nowSec, &nowTm) != nullptr;

    if (!parsed || !haveClock)
    {
        snprintf(out, outCap, "%s %s", verb, r.watchedDate);
        return;
    }

    long then = daysFromCivil(y, (unsigned)m, (unsigned)d);
    long today = daysFromCivil(nowTm.tm_year + 1900, (unsigned)nowTm.tm_mon + 1,
                               (unsigned)nowTm.tm_mday);
    long days = today - then;

    // The watched date is in the member's timezone, not ours, so a fresh entry
    // can look like it is in the future. Treat that as today.
    if (days < 0)
        days = 0;

    if (days == 0)
        snprintf(out, outCap, "%s today", verb);
    else if (days == 1)
        snprintf(out, outCap, "%s yesterday", verb);
    else if (days < 7)
        snprintf(out, outCap, "%s %ld days ago", verb, days);
    else if (days < 14)
        snprintf(out, outCap, "%s last week", verb);
    else if (days < 61)
        snprintf(out, outCap, "%s %ld weeks ago", verb, (days + 3) / 7);
    else if (days < 365)
        // round(days / 30.5), in integer arithmetic.
        snprintf(out, outCap, "%s %ld months ago", verb, (2 * days + 31) / 61);
    else if (days < 730)
        snprintf(out, outCap, "%s last year", verb);
    else
        snprintf(out, outCap, "%s %ld years ago", verb, days / 365);
}

// ---------------------------------------------------------------------------
// Word wrapping
// ---------------------------------------------------------------------------

static uint16_t textWidth(Inkplate &d, const char *s)
{
    int16_t bx, by;
    uint16_t bw, bh;
    d.getTextBounds(s, 0, 0, &bx, &by, &bw, &bh);
    return bw;
}

// Lay out `text` word-wrapped inside `maxW`, with the first baseline at `y`.
// Honours '\n' and treats a blank line as a paragraph gap. Stops after
// `maxLines`, marking the cut with an ellipsis.
//
// With draw == false nothing is emitted, which is how the caller sizes a block
// before committing to a position. `linesOut` receives the line count.
//
// Returns the baseline the next line would have used.
static int wrapText(Inkplate &d, const char *text, int x, int y, int maxW, int lineH,
                    int maxLines, uint8_t color, bool draw, int *linesOut)
{
    if (draw)
        d.setTextColor(color, INK_WHITE);

    char line[192];
    size_t lineLen = 0;
    int lines = 0;
    const char *p = text;

    auto flush = [&](bool truncated) {
        if (lineLen == 0 && !truncated)
            return;
        if (truncated)
        {
            while (lineLen > 0 && lineLen + 3 >= sizeof(line))
                lineLen--;
            while (lineLen > 0 && line[lineLen - 1] == ' ')
                lineLen--;
            line[lineLen] = '\0';
            // Shave characters until the ellipsis fits on the line.
            while (lineLen > 0 && textWidth(d, line) > (uint16_t)(maxW - 24))
                line[--lineLen] = '\0';
            if (lineLen + 3 < sizeof(line))
            {
                line[lineLen++] = '.';
                line[lineLen++] = '.';
                line[lineLen++] = '.';
            }
        }
        line[lineLen] = '\0';
        if (draw)
        {
            d.setCursor(x, y);
            d.print(line);
        }
        y += lineH;
        lines++;
        lineLen = 0;
    };

    while (*p)
    {
        if (*p == '\n')
        {
            flush(false);
            p++;
            // A second newline is a paragraph break; give it half a line.
            if (*p == '\n')
            {
                y += lineH / 2;
                while (*p == '\n')
                    p++;
            }
            if (lines >= maxLines)
                break;
            continue;
        }

        const char *wordStart = p;
        while (*p && *p != ' ' && *p != '\n')
            p++;
        size_t wordLen = (size_t)(p - wordStart);
        while (*p == ' ')
            p++;

        if (wordLen == 0)
            continue;
        if (wordLen >= sizeof(line) - 1)
            wordLen = sizeof(line) - 2; // pathological single word

        char candidate[192];
        size_t candLen = 0;
        if (lineLen > 0)
        {
            memcpy(candidate, line, lineLen);
            candLen = lineLen;
            candidate[candLen++] = ' ';
        }
        if (candLen + wordLen >= sizeof(candidate))
            wordLen = sizeof(candidate) - candLen - 1;
        memcpy(candidate + candLen, wordStart, wordLen);
        candLen += wordLen;
        candidate[candLen] = '\0';

        if (textWidth(d, candidate) <= (uint16_t)maxW)
        {
            memcpy(line, candidate, candLen + 1);
            lineLen = candLen;
            continue;
        }

        // Does not fit: close the current line first.
        if (lineLen > 0)
        {
            if (lines + 1 >= maxLines && *p)
            {
                flush(true);
                break;
            }
            flush(false);
            if (lines >= maxLines)
                break;
        }

        // Start a fresh line, hard-breaking the word if it is wider than the
        // column on its own.
        memcpy(line, wordStart, wordLen);
        line[wordLen] = '\0';
        lineLen = wordLen;
        while (lineLen > 1 && textWidth(d, line) > (uint16_t)maxW)
            line[--lineLen] = '\0';
    }

    if (lineLen > 0 && lines < maxLines)
        flush(false);

    if (linesOut)
        *linesOut = lines;
    return y;
}

// ---------------------------------------------------------------------------
// Star rating
// ---------------------------------------------------------------------------

// fillLevel: 0 = empty outline, 1 = left half filled, 2 = filled.
static void drawStar(Inkplate &d, int cx, int cy, int rOuter, int fillLevel, uint8_t ink)
{
    const float inner = rOuter * 0.382f; // classic 5-point star ratio
    int px[10], py[10];
    for (int i = 0; i < 10; i++)
    {
        float a = (float)(-M_PI / 2.0) + (float)i * (float)(M_PI / 5.0);
        float r = (i % 2 == 0) ? (float)rOuter : inner;
        px[i] = cx + (int)lroundf(cosf(a) * r);
        py[i] = cy + (int)lroundf(sinf(a) * r);
    }

    if (fillLevel > 0)
    {
        for (int i = 0; i < 10; i++)
        {
            int j = (i + 1) % 10;
            d.fillTriangle(cx, cy, px[i], py[i], px[j], py[j], ink);
        }
        if (fillLevel == 1)
            // Mask the right half back out to leave a half star.
            d.fillRect(cx + 1, cy - rOuter - 2, rOuter + 3, 2 * rOuter + 4, INK_WHITE);
    }

    // Outline last so a half star still reads as a whole star's silhouette.
    for (int i = 0; i < 10; i++)
    {
        int j = (i + 1) % 10;
        d.drawLine(px[i], py[i], px[j], py[j], ink);
    }
}

static void drawRating(Inkplate &d, int x, int y, float rating)
{
    if (rating < 0.0f)
    {
        d.setFont(&FreeSans12pt7b);
        d.setTextColor(INK_MID, INK_WHITE);
        d.setCursor(x, y + RATING_R / 2);
        d.print("not rated");
        return;
    }

    const int step = 2 * RATING_R + 8;
    int halves = (int)lroundf(rating * 2.0f); // always whole or half stars
    for (int i = 0; i < 5; i++)
    {
        int remaining = halves - i * 2;
        int level = remaining >= 2 ? 2 : (remaining == 1 ? 1 : 0);
        drawStar(d, x + RATING_R + i * step, y, RATING_R, level, INK_BLACK);
    }
}

// ---------------------------------------------------------------------------
// Poster
// ---------------------------------------------------------------------------

static void drawPoster(Inkplate &d, const LbReview &r, int y)
{
    bool ok = false;
    if (r.posterUrl[0])
        // Library 11.x exposes image drawing through the `image` member rather
        // than on Inkplate itself. Calling drawJpegFromWeb directly also skips
        // Image::draw()'s extension sniffing, which is easy to trip up on URLs.
        ok = d.image.drawJpegFromWeb(r.posterUrl, POSTER_X, y, POSTER_DITHER);

    if (!ok)
    {
        // Placeholder keeps the composition intact when the fetch or decode
        // fails, rather than leaving a hole.
        Serial.println("  [warn] poster unavailable, drawing placeholder");
        d.fillRect(POSTER_X, y, LB_POSTER_W, LB_POSTER_H, INK_WHITE);
        d.setFont(&FreeSans12pt7b);
        d.setTextColor(INK_MID, INK_WHITE);
        d.setCursor(POSTER_X + 20, y + LB_POSTER_H / 2);
        d.print("no poster");
    }

    // A thin frame gives the dithered art a defined edge on e-paper.
    d.drawRect(POSTER_X - 1, y - 1, LB_POSTER_W + 2, LB_POSTER_H + 2, INK_DARK);
}

// Avatars are small enough that a failed fetch is not worth a placeholder
// photo; an empty frame keeps the composition without pretending.
static void drawAvatar(Inkplate &d, const char *url, int x, int y)
{
    if (!d.image.drawJpegFromWeb(url, x, y, POSTER_DITHER))
    {
        Serial.println("  [warn] avatar unavailable");
        d.drawRect(x, y, LB_AVATAR_PX, LB_AVATAR_PX, INK_MID);
        return;
    }
    d.drawRect(x - 1, y - 1, LB_AVATAR_PX + 2, LB_AVATAR_PX + 2, INK_DARK);
}

// ---------------------------------------------------------------------------
// QR code
// ---------------------------------------------------------------------------

// esp_qrcode_generate() hands its result to a plain C callback with no user
// pointer, so the target and position have to reach it through file statics.
// Generation is synchronous and single-threaded here, so that is safe.
static Inkplate *qrTarget = nullptr;
static int qrBoxX = 0;
static int qrBoxY = 0;

static void qrDraw(esp_qrcode_handle_t qr)
{
    if (!qrTarget)
        return;

    const int n = esp_qrcode_get_size(qr);
    if (n <= 0)
        return;

    // Shrink if a longer-than-expected URL pushed the version past our reserve.
    int scale = QR_MODULE_PX;
    while (scale > 1 && n * scale > QR_BOX)
        scale--;

    // Centre whatever size we ended up with inside the reserved box.
    const int x0 = qrBoxX + (QR_BOX - n * scale) / 2;
    const int y0 = qrBoxY + (QR_BOX - n * scale) / 2;

    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if (esp_qrcode_get_module(qr, x, y))
                qrTarget->fillRect(x0 + x * scale, y0 + y * scale, scale, scale, INK_BLACK);
}

// The white page supplies the quiet zone, so nothing is drawn for it -- callers
// just have to keep other content clear of the box.
static bool drawReviewQr(Inkplate &d, const char *url, int boxX, int boxY)
{
    if (!url || !url[0])
        return false;

    qrTarget = &d;
    qrBoxX = boxX;
    qrBoxY = boxY;

    // Built field by field rather than via ESP_QRCODE_CONFIG_DEFAULT(), whose
    // compound literal is C syntax.
    esp_qrcode_config_t cfg = {};
    cfg.display_func = qrDraw;
    cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW; // clean e-paper, not a print run
    cfg.max_qrcode_version = 6;                // 41x41; these URLs need 5 at most

    esp_err_t err = esp_qrcode_generate(&cfg, url);
    qrTarget = nullptr;

    if (err != ESP_OK)
    {
        Serial.printf("  [warn] QR generate failed (%d) for %s\n", (int)err, url);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Footer: attribution and power state
// ---------------------------------------------------------------------------

enum PowerState
{
    PWR_CORD,    // external supply is holding the rail above LiPo maximum
    PWR_OK,      // running on the cell, enough charge left
    PWR_LOW,     // running on the cell, needs charging
    PWR_UNKNOWN, // reading is not plausible for a battery
};

static PowerState classifyPower(float volts, int *percentOut)
{
    *percentOut = -1;

    if (volts < LB_BATT_SANE_V)
        return PWR_UNKNOWN;
    if (volts >= LB_BATT_USB_V)
        return PWR_CORD;

    float span = LB_BATT_FULL_V - LB_BATT_EMPTY_V;
    int pct = (int)lroundf((volts - LB_BATT_EMPTY_V) / span * 100.0f);
    if (pct < 0)
        pct = 0;
    if (pct > 100)
        pct = 100;
    *percentOut = pct;

    return volts <= LB_BATT_LOW_V ? PWR_LOW : PWR_OK;
}

// A battery outline with `fillPct` of its interior filled. Returns its width.
static int drawBatteryIcon(Inkplate &d, int x, int cy, int fillPct, bool bolt)
{
    const int w = 42, h = 22, nub = 4;

    d.drawRect(x, cy - h / 2, w, h, INK_BLACK);
    d.drawRect(x + 1, cy - h / 2 + 1, w - 2, h - 2, INK_BLACK); // 2px border
    d.fillRect(x + w, cy - 4, nub, 8, INK_BLACK);

    if (fillPct > 0)
    {
        int inner = w - 8;
        int filled = inner * fillPct / 100;
        if (filled < 2)
            filled = 2;
        d.fillRect(x + 4, cy - h / 2 + 4, filled, h - 8, INK_BLACK);
    }

    if (bolt)
    {
        // Two-triangle lightning bolt, centred in the body. Drawn in the
        // opposite tone to whatever is behind it so it stays visible.
        const uint8_t ink = fillPct > 50 ? INK_WHITE : INK_BLACK;
        int bx = x + w / 2, by = cy;
        d.fillTriangle(bx + 3, by - 8, bx - 5, by + 1, bx + 1, by + 1, ink);
        d.fillTriangle(bx - 3, by + 8, bx + 5, by - 1, bx - 1, by - 1, ink);
    }

    return w + nub;
}

static void drawFooter(Inkplate &display)
{
    const int cy = FOOTER_BASELINE - 6;

    // --- left: attribution -------------------------------------------------
    // Clear bits are left untouched by drawBitmap(), so the page white shows
    // through and forms the three dots inside the badge.
    display.drawBitmap(POSTER_X, cy - LB_MARK_H / 2, LB_MARK_BITS, LB_MARK_W, LB_MARK_H,
                       INK_BLACK);
    display.setFont(&FreeSans12pt7b);
    display.setTextColor(INK_MID, INK_WHITE);
    display.setCursor(POSTER_X + LB_MARK_W + 12, FOOTER_BASELINE);
    display.print("Powered (but not endorsed) by Letterboxd");

    // --- right: power state ------------------------------------------------
    float volts = (float)display.readBattery();
    int pct = -1;
    PowerState state = classifyPower(volts, &pct);

    char label[24];
    switch (state)
    {
    case PWR_CORD:
        snprintf(label, sizeof(label), "cord power");
        break;
    case PWR_LOW:
        snprintf(label, sizeof(label), "battery low - charge");
        break;
    case PWR_OK:
        snprintf(label, sizeof(label), "%d%%", pct);
        break;
    default:
        snprintf(label, sizeof(label), "battery ?");
        break;
    }

    Serial.printf("  battery %.2f V -> %s\n", volts, label);

    // Right-align the whole group against the margin.
    display.setFont(&FreeSans12pt7b);
    int labelW = textWidth(display, label);
    int iconW = 42 + 4;
    int groupX = SCREEN_W - MARGIN - (iconW + 10 + labelW);

    // On cord power the icon is left empty with a bolt through it: there may be
    // no cell fitted at all, so showing a full battery would be a claim we
    // cannot make from a voltage reading alone.
    drawBatteryIcon(display, groupX, cy, state == PWR_CORD ? 0 : (pct < 0 ? 0 : pct),
                    state == PWR_CORD);

    display.setTextColor(state == PWR_LOW ? INK_BLACK : INK_MID, INK_WHITE);
    display.setCursor(groupX + iconW + 10, FOOTER_BASELINE);
    display.print(label);
}

// ---------------------------------------------------------------------------
// Public
// ---------------------------------------------------------------------------

void renderReview(Inkplate &display, const LbReview &r, const char *avatarUrl)
{
    display.setTextWrap(false); // wrapping is handled by wrapText()

    // Both columns are top-aligned and flow downward. Centring made the poster
    // drift vertically with the length of the member's name, which is visible
    // as movement between refreshes on a wall display.
    const int usableH = SCREEN_H - 2 * MARGIN - FOOTER_H;

    const bool haveAvatar = avatarUrl && avatarUrl[0];
    const int metaX = POSTER_X + (haveAvatar ? LB_AVATAR_PX + AVATAR_GAP : 0);
    const int metaW = LEFT_COL_W - (metaX - POSTER_X);

    // --- left column: poster plus who watched it, centred as one group -----
    // "Rhys (greasybacon)" - the display name alone is not enough to tell whose
    // review you are reading once several profiles are in the rotation. Where
    // the two are the same, showing it twice would just be noise.
    char who[96];
    const bool haveName = r.member[0] != '\0';
    const bool haveHandle = r.handle[0] != '\0';
    if (haveName && haveHandle && strcasecmp(r.member, r.handle) != 0)
        // Newline, not a space: wrapText treats a single \\n as a forced break,
        // so the username always starts its own line instead of flowing on from
        // whatever the name happened to leave room for.
        snprintf(who, sizeof(who), "%s\n(%s)", r.member, r.handle);
    else if (haveName)
        snprintf(who, sizeof(who), "%s", r.member);
    else if (haveHandle)
        snprintf(who, sizeof(who), "%s", r.handle);
    else
        snprintf(who, sizeof(who), "Letterboxd");

    // Name and handle together can outrun the column. WHO_MAX_LINES are allowed;
    // past that, fall back to the username on its own rather than truncating,
    // because truncation eats the username -- the half that actually says whose
    // review this is.
    display.setFont(&FreeSansBold12pt7b);
    int probeLines = 0;
    wrapText(display, who, metaX, 0, metaW, META_DATE_DY, INT16_MAX, INK_BLACK, false,
             &probeLines);
    if (probeLines > WHO_MAX_LINES && haveHandle)
        snprintf(who, sizeof(who), "%s", r.handle);

    int whoLines = 0;
    wrapText(display, who, metaX, 0, metaW, META_DATE_DY, WHO_MAX_LINES, INK_BLACK, false,
             &whoLines);
    if (whoLines < 1)
        whoLines = 1;

    const bool haveQr = r.link[0] != 0;

    const int posterY = MARGIN;
    drawPoster(display, r, posterY);

    const int metaY = posterY + LB_POSTER_H + META_NAME_DY;

    if (haveAvatar)
        drawAvatar(display, avatarUrl, POSTER_X, metaY - AVATAR_RISE);

    display.setFont(&FreeSansBold12pt7b);
    int dateY = wrapText(display, who, metaX, metaY, metaW, META_DATE_DY, WHO_MAX_LINES,
                         INK_BLACK, true, nullptr);

    // The watched date sits below the avatar and name as its own line, at the
    // column's left edge, rather than tucked in beside the name.
    if (r.watchedDate[0])
    {
        int metaBottom = dateY - META_DATE_DY; // last baseline the name used
        if (haveAvatar)
        {
            const int avatarBottom = metaY - AVATAR_RISE + LB_AVATAR_PX;
            if (avatarBottom > metaBottom)
                metaBottom = avatarBottom;
        }

        char watched[64];
        formatWatched(r, watched, sizeof(watched));
        display.setFont(&FreeSans12pt7b);
        wrapText(display, watched, POSTER_X, metaBottom + DATE_GAP, LEFT_COL_W, META_DATE_DY, 1,
                 INK_MID, true, nullptr);
    }

    // --- right column: measure everything before committing to a position --
    display.setFont(&FreeSansBold24pt7b);
    int titleLines = 0;
    wrapText(display, r.filmTitle, COL_X, 0, COL_W, TITLE_LINE_H, TITLE_MAX_LINES, INK_BLACK,
             false, &titleLines);
    if (titleLines < 1)
        titleLines = 1;

    // Must match exactly what the draw pass below consumes between the top of
    // the block and the body's first baseline, or the two disagree on how many
    // body lines fit and the body gets clipped.
    //
    // The band between the title and the rule holds the year and rating on the
    // left and the QR on the right, so it has to be tall enough for whichever
    // is taller.
    // Where the QR's top edge goes, relative to the top of the band: level with
    // the top of the year's digits, or with the top of the stars when there is
    // no year. Negative with a year present, because the year's glyphs start
    // above the baseline the band is measured from.
    const int qrOffset =
        r.filmYear[0] ? (6 - YEAR_CAP_H) : (RULE_GAP_ABOVE - RATING_R);

    int midH = (r.filmYear[0] ? YEAR_H : 0) + RULE_GAP_ABOVE + RATING_H;
    if (haveQr)
    {
        const int needed = qrOffset + QR_BOX + QR_RULE_GAP;
        if (midH < needed)
            midH = needed;
    }

    int headH = TITLE_BASELINE_DY + titleLines * TITLE_LINE_H + midH + RULE_GAP_BELOW;

    // Pick the largest body font whose wrapped height fits what is left.
    //
    // Height comes from wrapText's return value rather than lines * lineH,
    // because a paragraph break costs half a line on top of the lines
    // themselves. Counting lines alone under-measures every multi-paragraph
    // review and walks it off the bottom of the panel.
    int bodyAvail = usableH - headH;
    int chosen = BODY_FONT_COUNT - 1;
    int bodyCap = 1;
    int bodyH = 0;

    for (int i = 0; i < BODY_FONT_COUNT; i++)
    {
        display.setFont(BODY_FONTS[i].font);
        int lines = 0;
        // Measure with the cap lifted: passing a cap here would let wrapText
        // truncate to fit and so hide the very overflow this loop looks for.
        int h = wrapText(display, r.body, COL_X, 0, COL_W, BODY_FONTS[i].lineH, INT16_MAX,
                         INK_BLACK, false, &lines);
        if (h <= bodyAvail)
        {
            chosen = i;
            bodyH = h;
            bodyCap = lines < 1 ? 1 : lines;
            break;
        }

        if (i == BODY_FONT_COUNT - 1)
        {
            // Even the smallest font overflows, so the review has to be
            // clipped. Walk the line cap down until the measured height --
            // paragraph gaps included -- actually fits.
            bodyCap = bodyAvail / BODY_FONTS[i].lineH;
            if (bodyCap < 1)
                bodyCap = 1;
            while (bodyCap > 1)
            {
                int l = 0;
                bodyH = wrapText(display, r.body, COL_X, 0, COL_W, BODY_FONTS[i].lineH, bodyCap,
                                 INK_BLACK, false, &l);
                if (bodyH <= bodyAvail)
                    break;
                bodyCap--;
            }
        }
    }
    const BodyFont &body = BODY_FONTS[chosen];

    // Top-aligned: the title always starts at the same height, whatever the
    // review turns out to be.
    int y = MARGIN + TITLE_BASELINE_DY;

    // --- right column: draw ------------------------------------------------
    display.setFont(&FreeSansBold24pt7b);
    y = wrapText(display, r.filmTitle, COL_X, y, COL_W, TITLE_LINE_H, TITLE_MAX_LINES, INK_BLACK,
                 true, nullptr);

    const int midTop = y;

    if (r.filmYear[0])
    {
        display.setFont(&FreeSans18pt7b);
        display.setTextColor(INK_MID, INK_WHITE);
        display.setCursor(COL_X, y + 6);
        display.print(r.filmYear);
        y += YEAR_H;
    }

    y += RULE_GAP_ABOVE;
    drawRating(display, COL_X, y, r.rating);

    // QR sits at the right edge of the band, top-aligned with the year (or the
    // rating when there is no year) so it reads as spanning both rows.
    if (haveQr)
        drawReviewQr(display, r.link, SCREEN_W - MARGIN - QR_BOX, midTop + qrOffset);

    y = midTop + midH;
    display.drawLine(COL_X, y, COL_X + COL_W, y, INK_MID);
    y += RULE_GAP_BELOW;

    // Reuse the cap the measuring pass settled on. It already guarantees the
    // block fits above the footer, so no second guess is needed here.
    display.setFont(body.font);
    wrapText(display, r.body, COL_X, y, COL_W, body.lineH, bodyCap, INK_BLACK, true, nullptr);

    drawFooter(display);
}

void renderMessage(Inkplate &display, const char *headline, const char *detail)
{
    display.setTextWrap(false);

    display.setFont(&FreeSansBold24pt7b);
    int y = wrapText(display, headline, MARGIN, SCREEN_H / 2 - 40, SCREEN_W - 2 * MARGIN,
                     TITLE_LINE_H, 2, INK_BLACK, true, nullptr);

    if (detail && detail[0])
    {
        display.setFont(&FreeSans18pt7b);
        wrapText(display, detail, MARGIN, y + 20, SCREEN_W - 2 * MARGIN, 38, 4, INK_MID, true,
                 nullptr);
    }
}
