#pragma once
#include "model.h"
#include <QHash>
#include <QImage>
#include <QSet>
#include <memory>

class VideoReader;

// Gives decoded frames. `box` is the largest size needed; the frame keeps its aspect inside it.
class FrameSource {
public:
    virtual ~FrameSource() = default;
    virtual QImage frame(const QString& path, double srcT, QSize box, bool exact) = 0;
};

// Keeps up to `maxOpen` VideoReaders open (least recently used is closed).
// pathMap: original path -> file to read instead (proxies). Use from one thread only.
class ReaderPool : public FrameSource {
public:
    // threads: per decoder, see VideoReader.
    ReaderPool(int maxOpen, bool gpu, QHash<QString, QString> pathMap = {}, int threads = 0);
    ~ReaderPool() override;
    void setPathMap(QHash<QString, QString> pathMap);
    void setFast(bool on);   // fast decode (VideoReader::setFast) for files without a proxy; preview playback only
    QImage frame(const QString& path, double srcT, QSize box, bool exact) override;
    // Opens the file and decodes the frame at srcT, so frame() has it at once. Does nothing for a file that is open: its
    // decoder may be in use somewhere else in it. Returns whether it did something.
    bool prepare(const QString& path, double srcT);
    int capacity() const;                            // files that can be open at once
    int takeUsed();                                  // how many files frame() read since the last call
    // Files that gave no picture, or stopped more than a second before the time asked for (cut off or damaged).
    const QSet<QString>& unreadable() const;
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// While playing: gets the next clip that starts within `ahead` seconds after t ready, so the cut does not wait for its
// file. Call it after each frame. At most one per call; false = nothing to do, or no reader is free.
bool prepareAhead(const Timeline& tl, double t, double ahead, ReaderPool& pool);

// Draws the timeline at time t into an image of `size` (aspect of the canvas, tl.width x tl.height).
// Same code for preview (small size, proxies) and export (canvas size, originals), so they match.
// Bottom track first; per clip: crop, colour adjust, fit (contain) + Transform, opacity;
// Text clips with TextStyle; transitions blend the outgoing and incoming clip; background colour.
QImage renderFrame(const Timeline& tl, double t, QSize size, FrameSource& src, bool exact);
