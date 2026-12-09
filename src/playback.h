#pragma once
#include "compositor.h"
#include <QMutex>
#include <QThread>
#include <QWaitCondition>
#include <memory>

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
    void frameReady(const QImage& img, qint64 renderMs);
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
