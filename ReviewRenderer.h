#ifndef REVIEW_RENDERER_H
#define REVIEW_RENDERER_H

#include "Inkplate.h"
#include "LetterboxdFeed.h"

// Draw one review across the whole 1200x825 panel. Composes into the frame
// buffer only -- the caller decides when to spend a refresh, so several of
// these could be staged before a single display() if that ever becomes useful.
//
// WiFi must still be connected: the poster is fetched during this call.
void renderReview(Inkplate &display, const LbReview &review,
                  const char *avatarUrl = nullptr);

// Full-screen message for the cases where there is nothing to show (no WiFi,
// no reviews found). Same buffer-only contract as renderReview().
void renderMessage(Inkplate &display, const char *headline, const char *detail);

#endif // REVIEW_RENDERER_H
