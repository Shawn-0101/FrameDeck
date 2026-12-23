#pragma once
#include "model.h"

// SubRip (.srt) subtitles.
struct Subtitle {
    double start = 0, end = 0;   // seconds
    QString text;                // may have several lines; tags such as <i> are removed
};

std::vector<Subtitle> parseSrt(const QString& srt);   // broken entries are skipped; sorted by start
QString toSrt(const Timeline& tl);                    // every text clip that is on, on a visible track, also inside compound clips
// The subtitles as text clips on new tracks above the others (a second track only where they overlap). Returns how many.
int addSubtitles(Timeline& tl, const std::vector<Subtitle>& subs, const TextStyle& style, double y);
