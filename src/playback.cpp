#include "playback.h"
#include <QElapsedTimer>

void PreviewRenderer::request(std::shared_ptr<const Timeline> tl_, double t_, QSize size_, bool exact_, bool playing_) {
    QMutexLocker l(&m);
    tl = std::move(tl_); t = t_; size = size_; exact = exact_; playing = playing_; pending = true;
    cv.wakeOne();
}

void PreviewRenderer::setPathMap(QHash<QString, QString> map_) {
    QMutexLocker l(&m);
    map = std::move(map_);
    mapChanged = true;
}

void PreviewRenderer::stop() {
    { QMutexLocker l(&m); quit = true; cv.wakeOne(); }
    wait();
}

void PreviewRenderer::run() {
    ReaderPool pool(4, true);   // few open decoders: originals may be 8K
    for (;;) {
        std::shared_ptr<const Timeline> snap;
        double at; QSize sz; bool ex, fast;
        {
            QMutexLocker l(&m);
            while (!pending && !quit) cv.wait(&m);
            if (quit) return;
            if (mapChanged) { pool.setPathMap(map); mapChanged = false; }
            snap = tl; at = t; sz = size; ex = exact; fast = playing; pending = false;
        }
        if (!snap || sz.isEmpty()) continue;
        QElapsedTimer clock; clock.start();
        pool.setFast(fast);
        QImage img = renderFrame(*snap, at, sz, pool, ex);
        emit frameReady(img, clock.elapsed(), at);
        if (fast) {
            bool idle;
            { QMutexLocker l(&m); idle = !pending && !quit; }
            if (idle) prepareAhead(*snap, at, 1.0, pool);
        }
    }
}
