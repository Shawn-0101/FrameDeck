#pragma once
#include "model.h"
#include <QHash>
#include <QImage>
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
    ReaderPool(int maxOpen, bool gpu, QHash<QString, QString> pathMap = {});
    ~ReaderPool() override;
    void setPathMap(QHash<QString, QString> pathMap);
    void setFast(bool on);   // fast decode (VideoReader::setFast) for files without a proxy; preview playback only
    QImage frame(const QString& path, double srcT, QSize box, bool exact) override;
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Draws the timeline at time t into an image of `size` (aspect of the canvas, tl.width x tl.height).
// Same code for preview (small size, proxies) and export (canvas size, originals), so they match.
// Bottom track first; per clip: crop, colour adjust, fit (contain) + Transform, opacity;
// Text clips with TextStyle; transitions blend the outgoing and incoming clip; background colour.
QImage renderFrame(const Timeline& tl, double t, QSize size, FrameSource& src, bool exact);
