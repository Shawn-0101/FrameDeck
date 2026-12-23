#pragma once
#include "model.h"
#include <atomic>
#include <functional>

struct ExportSettings {
    QString path;              // .mp4 video, .gif picture, .mp3 / .wav sound only
    int width = 1920, height = 1080;
    double fps = 30;
    int videoKbps = 12000;
};

// Renders every frame with renderFrame() from the ORIGINAL media at full size (never proxies),
// pipes raw frames into ffmpeg.exe (H.264 on the graphics card, else libopenh264), muxes the renderAudioWav() mix (AAC).
// Blocks the calling thread. progress gets 0..1. Stops early when cancel becomes true and removes
// the partial file. Refuses to overwrite a file the timeline uses. Returns "" or the error text.
// `damaged` gets the source files that could not be read to the end; the film is made all the same.
QString exportTimeline(const Timeline& tl, const ExportSettings& s,
                       const std::function<void(double)>& progress, const std::atomic<bool>& cancel, QStringList* damaged = nullptr);
