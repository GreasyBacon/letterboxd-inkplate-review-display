# Letterboxd Reviews on Inkplate 10

An e-paper wall display that shows film reviews from a list of Letterboxd
profiles, one at a time, rotating on a timer.

It wakes every 30 minutes, picks a random review that hasn't been shown
recently, draws it with the film's poster, and goes back to deep sleep. There is
no server, no database and no app — just the board and Letterboxd's public RSS
feeds.

```
+------------------------------------------------------------+
|                                                            |
|  +-----------+  The Girlfriend Experience                  |
|  |           |  2009                          +--------+   |
|  |  poster   |  ***..                         |   QR   |   |
|  |  300x450  |                                +--------+   |
|  |           |  ----------------------------------------   |
|  |           |  SBS has a little collection of Soderbergh  |
|  +-----------+  films and I'm sick so here we go. Really   |
|                 enjoyed the style. Very similar to         |
|  +------+  Tay  Haywire stylistically...                   |
|  |  av  |  (taybenlor)                                     |
|  +------+                                                  |
|  watched last year                                         |
|                                                            |
|  ooo Powered by Letterboxd                  [==] 84%       |
+------------------------------------------------------------+
                        1200 x 825
```

## What it does

- Pulls each profile's public RSS feed and keeps only entries with **actual
  review prose** — most diary entries are just "Watched on 3 August" with no
  text, and published lists share the same feed.
- **Skips reviews flagged as containing spoilers**, so nothing on the wall gives
  away a film you haven't seen.
- Picks a review at random from those not shown recently, so the rotation
  doesn't repeat itself or favour whoever writes least.
- Sizes the review text to fit: the largest of 24/18/12 pt that the panel can
  hold, so a four-word review fills the space and a long one still fits.
- Renders the film poster, star rating (including half stars), the member's
  name with their username on its own line beneath it, and a relative watched
  date ("watched 3 days ago").
- Shows the member's avatar, lifted from their `/films/` page since it isn't in
  the feed, and cached so it is scraped once per profile rather than per refresh.
- Draws a QR code linking to that exact review on Letterboxd, so you can scan
  it and read the whole thing — useful for any review, not just the long ones
  that get clipped. No caption: a QR next to a film review explains itself.
- Sleeps between refreshes, keeping its place across sleeps in RTC memory.

## Hardware and software

| | |
|---|---|
| Board | Inkplate 10 (ESP32, 1200×825, 3-bit greyscale, PSRAM) |
| IDE | Arduino IDE 2.3.10 |
| Board package | Soldered Inkplate Boards (esp32 3.0.0) — select **Inkplate 10** |
| Library | InkplateLibrary 11.1.3 |

Everything else is in this repo. No other libraries are needed — the JSON
libraries an earlier draft used are gone, since the feed is parsed directly.

## First-time setup

Written for someone starting from nothing. If you already have the Inkplate
toolchain working, only steps 4-6 are new.

### What you need

- An **Inkplate 10**. The layout is built around its 1200×825 panel; other
  Inkplate models will compile but the constants at the top of
  `ReviewRenderer.cpp` (`SCREEN_W`, `SCREEN_H`) and the poster size would need
  changing to suit.
- A **USB-C cable** for flashing.
- A **2.4 GHz** WiFi network. The ESP32 has no 5 GHz radio, so a 5 GHz-only SSID
  is invisible to it — this is the single most common setup failure.
- Optionally a **3.7 V LiPo** with a JST-PH connector, if you want it to run off
  the cord. It works fine on USB power alone.

### 1. Arduino IDE and the board package

1. Install [Arduino IDE 2.x](https://www.arduino.cc/en/software).
2. **File → Preferences → Additional boards manager URLs**, and add:
   ```
   https://github.com/SolderedElectronics/Inkplate-Board-Definitions-for-Arduino-IDE/raw/refs/heads/main/package_Inkplate_Boards_index.json
   ```
3. **Tools → Board → Boards Manager**, search `Inkplate`, and install
   **Soldered Inkplate Boards** (built against 3.0.0).
4. **Tools → Board → Soldered Inkplate Boards → Inkplate 10**.
5. Leave **Tools → PSRAM → Enabled** (the default). 3-bit greyscale allocates its
   frame buffers in PSRAM with `ps_malloc`; with PSRAM disabled the sketch
   compiles but fails at run time.
6. Pick the port under **Tools → Port**. If no port appears, the USB-serial
   driver for the board's bridge chip is missing — install it and re-plug.

### 2. The Inkplate library

**Tools → Manage Libraries**, search `Inkplate`, install **InkplateLibrary** by
Soldered (built against 11.1.3). Nothing else is needed: the QR encoder ships
with the board package, and the fonts are already in this repo.

### 3. Get the sketch

Clone or download this repository, then open the `.ino`.

> Arduino requires the sketch folder and the `.ino` file to share a name. If you
> rename one, rename the other, or the IDE will refuse to open it.

### 4. WiFi credentials

Copy the template and fill in your network:

```
cp secrets.h.example secrets.h
```

`secrets.h` is gitignored, so your credentials stay out of version control even
if you push your fork.

### 5. Choose whose reviews to show

In `config.h`, list the profiles in `LB_PROFILES`. The username is the last part
of the profile URL — for `letterboxd.com/greasybacon/` it is `greasybacon`:

```c
static const char *LB_PROFILES[] = {
    "greasybacon",
    "taybenlor",
};
```

Any public profile works; it does not have to be yours, and you do not need a
Letterboxd account or an API key. Then set `LB_TZ` to your timezone (examples are
in the file) so relative dates like "watched 3 days ago" are correct.

Worth knowing before you pick: **only entries with written review text are
shown**, and that is roughly a quarter of a typical feed — the rest are diary
entries with a rating but no words. A profile that never writes anything will
simply be skipped.

### 6. Upload and watch the first refresh

Upload, then open **Serial Monitor at 115200 baud**. A healthy first wake looks
like this:

```
=== wake 1 (cold boot) ===
WiFi "your-network"....
  192.168.1.42, RSSI -58 dBm
profile 12/15: guy_mont
  fetch 4210 ms (result 28, 28 unseen)
  Sinners (2025) by Guy Montgomery, rating 4.0
  But...why are they Irish?
  avatar scrape 1166 ms (0): https://a.ltrbxd.com/resized/avatar/upload/...-0-80-0-80-crop.jpg
  battery 4.31 V -> cord power
  render (incl. poster) 2140 ms
  panel refresh 1980 ms
free heap: 228812 bytes, recent ring 1/128
sleeping 1800 s
```

Then it sleeps for 30 minutes and does it again. Serial goes quiet in between —
that is deep sleep, not a hang.

### Things that look wrong but aren't

- **Some members show no avatar.** Accounts still on Letterboxd's default avatar
  have no image in their page markup at all. Their name uses the full column
  width instead.
- **Some profiles get skipped**, logged as `no reviews with prose`. They have
  diary entries but no written reviews.
- **A long review ends in an ellipsis.** Full-length reviews don't fit one panel,
  even at the smallest font.
- **`cord power` instead of a percentage.** Above 4.3 V the rail can only be
  externally powered, so no charge estimate is claimed. With a battery fitted and
  unplugged you'll see a percentage.
- **The same review can reappear** after ~128 other reviews have been shown. With
  a small profile list that comes around sooner.

### If it doesn't work

| Symptom | Cause |
|---|---|
| `FAILED - check WIFI_SSID / WIFI_PASS` | Wrong credentials, or a 5 GHz-only SSID |
| `HTTP 404 (no such profile?)` | Typo in `LB_PROFILES`, or the profile was renamed |
| `HTTP 403 (User-Agent blocked)` | Letterboxd blocked the agent string; the default in `config.h` is fine, so only relevant if you changed it |
| `no reviews found on any profile` | None of your profiles have written reviews |
| `[warn] poster unavailable` | Poster fetch or JPEG decode failed; a placeholder box is drawn and the rest of the screen is unaffected |
| Compile error about `Fonts/...` | The sketch folder was renamed without renaming the `.ino`, or `Fonts/` wasn't copied along with the rest of the repo |
| Blank or garbled panel | PSRAM set to Disabled |

## Files

| File | Purpose |
|---|---|
| `letterboxd-inkplate-review-display.ino` | Wake cycle: rotation, time sync, deep sleep |
| `LetterboxdFeed.h/.cpp` | Streaming RSS fetch and parser |
| `ReviewRenderer.h/.cpp` | All layout and drawing |
| `config.h` | Profiles and tuning (committed) |
| `secrets.h` | WiFi credentials (**gitignored**) |
| `LetterboxdMark.h` | Letterboxd logo as a 1-bit bitmap (generated) |
| `Fonts/` | Adafruit GFX fonts, copied from the Inkplate library |
| `tools/genmark.py` | Regenerates `LetterboxdMark.h` from the official logo |

## How it works

**One profile per wake.** Fetching all profiles would take ~5 seconds each; with
15 profiles that's over a minute of radio time per refresh. Instead each wake
handles a single profile, so the cost of a refresh doesn't grow with the length
of your list.

**Streaming parse.** The feed is parsed off the socket one `<item>` at a time
rather than buffered whole — a feed can be 450 KB, and peak memory stays at one
item buffer regardless.

**Random selection by reservoir sampling.** Within the chosen profile, the
sampler holds one candidate and replaces it with probability 1/n at the nth
not-recently-shown review. That gives a uniform pick in a single pass without
knowing the count up front or holding more than one review in memory.

**Rotation state in RTC memory.** The profile cursor and a ring of 128 recently
shown review IDs (stored as hashes) survive deep sleep. A review can't reappear
until 128 other reviews have been shown — about three days at the default
interval. Profiles whose reviews are all in the ring are skipped rather than
repeated, so someone with two reviews doesn't get the same share of airtime as
someone with fifty.

**Two-pass layout.** The renderer measures the text block, chooses a font size
that fits, then centres both columns. Measurement uses actual pixel height
rather than a line count, because paragraph breaks cost half a line each.

**Top-aligned layout.** Both columns start at the top margin and flow down.
Centring them meant the poster drifted vertically with the length of the
member's name, which reads as the image moving between refreshes. The trade-off
is that a short review leaves visible whitespace at the bottom right.

**Avatars come from `/films/`, not the feed.** The RSS feed has no avatar, and a
film page lists every reviewer's, so working out which one belongs to the author
would mean parsing page structure. A member's own `/films/` page contains
exactly one avatar reference — theirs. There is no earlier marker to stop at
(`og:image` is a generic default share image), so finding it means streaming
~45 KB of a ~200 KB page. The URL barely ever changes, so it is cached in RTC
memory per profile: scraped once per profile per boot, after which each refresh
only pulls the 2.6 KB image.

**QR codes come free with the board package.** Espressif's `qrcode` component
ships with the ESP32 Arduino core and is already in the linker flags, so there is
no library to install or vendor — just `#include <qrcode.h>`. At ECC LOW the
longest of these URLs needs a 37×37 code, drawn at 3 px per module.

It sits at the right-hand edge of the band that holds the film year and star
rating, with its top edge lined up against the top of the year's digits so it
reads as spanning both rows. That alignment is done against the font's measured
cap height, because the year is positioned by its baseline. Where an entry has no
year the code lines up with the stars instead, and the band stretches so the rule
below the heading moves down rather than the code overlapping it.

**State resets on power loss.** RTC memory survives deep sleep but not a power
cycle, so unplugging restarts the history. Rotation itself is random, so a
restart just means a different random review, not the same one every time.

## Configuration

All in `config.h`:

| Setting | Default | Notes |
|---|---|---|
| `LB_PROFILES` | — | Usernames to rotate through |
| `LB_REFRESH_MINUTES` | `30` | Wake count dominates battery use; halving this roughly halves runtime |
| `LB_RECENT_MAX` | `128` | How many recent reviews to remember. Also sets the minimum gap before a repeat |
| `LB_TZ` | Melbourne | POSIX TZ string, carries DST rules |
| `LB_QUIET_HOURS` | `0` | Set to `1` to skip overnight refreshes (uses the onboard RTC, so a skipped wake costs no WiFi) |
| `LB_BATT_*` | — | Voltage thresholds for the battery indicator |
| `POSTER_DITHER` | `1` | In `ReviewRenderer.cpp`. Set to `0` if posters look noisy |

## Notes on Letterboxd's feeds

Things that cost time to discover, recorded so they don't have to be discovered
again:

- **The RSS feed is open to ordinary clients.** `curl`, `python-requests` and
  the ESP32's default user agent all get HTTP 200. What *is* blocked is user
  agents identifying as AI crawlers, which return 403. The browser UA in
  `config.h` is cheap insurance, not a requirement.
- **Only the profile *root* page is behind a Cloudflare JS challenge.**
  `letterboxd.com/<user>/` returns 403 with `cf-mitigated: challenge`, but
  `/<user>/film/<slug>/`, `/<user>/films/` and `/film/<slug>/` all return 200.
  So scraping isn't ruled out in general — just that one page. (Avatar URLs, for
  instance, do appear on review pages at 48 px and 80 px.)
- **A member's `/films/` page carries exactly one avatar URL** — their own —
  which makes it a much better scrape target than a film page. It sits ~45 KB
  in, and `og:image` is a generic default rather than the avatar, so there is no
  shortcut. The CDN serves avatars at 48, 80, 120, 220, 300 and 1000 px only
  (110 and 100 return 403), and the markup references the 48 px one.
- **Avatar URLs come in two very different lengths.** Locally uploaded ones give
  a short `/resized/avatar/upload/...` path around 86 characters. Ones carried
  over from Twitter embed the whole original URL as
  `/resized/avatar/twitter/.../http___pbs.twimg.com_profile_images_...` and reach
  ~147. Both accept the 48→80 size rewrite. Size a buffer for the short form and
  the long ones are silently clipped past their size suffix, which yields a URL
  that looks fine and 404s forever.
- **Not every member has an avatar.** Accounts still on the default have no
  avatar image in the markup at all — 3 of 15 in one real config. A failed lookup
  is cached as a sentinel so it isn't retried on every appearance.
- **Spoiler reviews are flagged twice over.** The item `<title>` gains a
  `(contains spoilers)` suffix after the star rating, and the description opens
  with a generated `<p><em>This review may contain spoilers.</em></p>`. Both
  appeared on all 9 flagged reviews across 15 feeds, so either marker is
  sufficient; the parser checks both. The title check is scoped to the part of the
  item before the description, so a review that merely mentions the phrase in its
  own prose isn't mistaken for a flagged one.
- **Only ~25% of feed items have review text.** The rest are bare diary entries
  and the occasional published list (identifiable by a `letterboxd-list-` GUID,
  and no `filmTitle`).
- **Item sizes vary hugely.** Typical items are under 2 KB; one profile of full
  published reviews has items up to **26 KB**. An undersized buffer silently
  drops those entries, because truncation cuts the closing `]]>`.
- **The member's display name is in the channel header** (`Letterboxd - Rhys`)
  as well as each item's `dc:creator`. The channel is the more reliable source —
  it arrives before any item, so it can't be lost to a truncated one.
- **The image CDN (`a.ltrbxd.com`) has no challenge and ignores user agents.**
  It only serves specific pre-rendered sizes though: posters exist at 600×900
  and 300×450, but 400×600 returns 403.
- **Every item carries a `<link>` to that specific entry**, including a `/2/`
  suffix when someone reviews the same film twice — so it identifies the review,
  not just the film. That is what the QR code encodes. Across one 15-profile
  config these ran 41-91 characters.
- **Description HTML is single-escaped inside CDATA**, so `&#039;` and `&quot;`
  arrive literally and need decoding.

### Inkplate library gotchas (11.x)

- Image drawing lives on a member object: `display.image.drawJpegFromWeb(...)`,
  not `display.drawJpegFromWeb(...)`. Nothing inherits `Image` any more.
- `Image::draw()` sniffs the file extension and rejects anything with more than
  four characters after the last dot — so a URL ending `.jpg?v=abc123` fails
  before it downloads. Poster URLs have that query string stripped.
- The library's `Fonts/` directory is **not** on the include path. Fonts must be
  copied into the sketch folder, which is what the library's own example
  projects do.
- Framebuffers are allocated with `ps_malloc`, so 3-bit mode lives in PSRAM and
  doesn't eat the ~230 KB of free internal heap.
- The JPEG decoder only downscales, never upscales, so the poster is requested
  at the size it's drawn at.

## Known limitations

- **Long reviews get an ellipsis.** In one real 15-profile setup, 41 of 333
  reviews are longer than a single screen even at 12 pt. Full published reviews
  simply don't fit on one panel.
- **Members on the default avatar show no picture**, and their name simply uses
  the full column width instead.
- **Avatars are re-scraped after a power cycle**, because the cache lives in RTC
  memory. That is one extra ~45 KB fetch per profile, spread across the first
  wakes, not a burst.
- **Spoiler-flagged reviews shrink the pool.** They are skipped entirely rather
  than shown with the warning stripped, so a profile that flags most of its
  reviews contributes fewer entries to the rotation.
- **A very long display name falls back to the username alone.** "Name
  (username)" gets two lines beside the avatar; if it needs more, the username is
  shown on its own rather than truncated, since truncation would cut the
  username — the half that identifies whose review it is.
- **Cord-power detection is a heuristic.** Inkplate 10 has no charger-status
  line wired to the ESP32 and no fuel-gauge IC, so power source is inferred from
  voltage. A cell can't exceed ~4.2 V, so ≥4.30 V reliably means an external
  supply — but a *charging* cell and a *full* one are indistinguishable. The
  charge percentage itself is fine, though voltage-derived state-of-charge is
  realistically ±10–15% in the mid-range because the discharge curve is flat.
- **Rotation history resets on power loss** (see above). Moving it to flash
  (NVS) would fix this if it matters.

## Regenerating the Letterboxd mark

`LetterboxdMark.h` is generated, not hand-written. The library's PNG decoder
can't rescale and Letterboxd only serves the logo at 500 px, so the mark is
reduced to a 36×36 1-bit bitmap offline (180 bytes, versus a 27 KB fetch on
every wake).

```
python tools/genmark.py 36 LetterboxdMark.h
```

Arduino ignores non-`src` subfolders, so `tools/` doesn't affect the build.

## Attribution and licensing

This is an unofficial personal project. It is **not affiliated with or endorsed
by Letterboxd**. The Letterboxd name and logo are their trademarks, reproduced
here only to credit the source of the data, and the reviews shown belong to the
people who wrote them.

The `Fonts/` directory contains Adafruit GFX fonts copied from InkplateLibrary;
see that library's `licenses/AdafruitGFX_License.txt` for their terms. Add a
license of your own choosing for the code in this repo.
