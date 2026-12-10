#pragma once
#include "compositor.h"
#include <QMutex>
#include <QThread>
#include <QWaitCondition>
#include <climits>
#include <cmath>
#include <memory>

// What the GUI hands to the preview thread while playing: one immutable snapshot of the document, replaced only
// when the document may have changed, and a new request only when the output frame number changes.
class PlaybackFeed {
public:
    void invalidate() { stale = true; }   // an edit, undo, load, new proxy or reversed copy: the snapshot is out of date
    // Copies the document into a new snapshot when it is out of date; true when it did (the owner then
    // refreshes what depends on the document: path map, audio).
    bool refresh(const Timeline& tl) {
        if (!stale && snap) return false;
        snap = std::make_shared<const Timeline>(tl);
        stale = false;
        return true;
    }
    std::shared_ptr<const Timeline> snapshot() const { return snap; }
    // True once per output frame: when floor(t * fps) differs from the frame of the last call that returned true.
    bool newFrame(double t, double fps) {
        const long long f = static_cast<long long>(std::floor(t * fps + 1e-6));
        if (f == frame) return false;
        frame = f;
        return true;
    }
    void restart() { frame = LLONG_MIN; } // playback starts or stops: the next call counts as a new frame
private:
    std::shared_ptr<const Timeline> snap;
    bool stale = true;
    long long frame = LLONG_MIN;
};

// Renders preview frames on a background thread with renderFrame() (the same code the export uses).
// Only the newest request is served: old seeks are dropped, so scrubbing never builds a queue.
class PreviewRenderer : public QThread {
    Q_OBJECT
public:
    ~PreviewRenderer() override { stop(); }
    // playing=true: originals without a proxy decode in fast mode (VideoReader::setFast).
    void request(std::shared_ptr<const Timeline> tl, double t, QSize size, bool exact, bool playing);
    void setPathMap(QHash<QString, QString> map);   // original path -> proxy file
    void stop();
signals:
    void frameReady(const QImage& img, qint64 renderMs, double t);   // t: the timeline time that was rendered
protected:
    void run() override;
private:
    QMutex m;
    QWaitCondition cv;
    bool pending = false, quit = false, exact = false, playing = false, mapChanged = false;
    std::shared_ptr<const Timeline> tl;
    double t = 0;
    QSize size;
    QHash<QString, QString> map;
};
