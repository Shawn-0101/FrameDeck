#include "library.h"
#include "audio.h"
#include "media.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QElapsedTimer>
#include <QFile>
#include <QThread>
#include <algorithm>
#include <climits>
#include <cmath>

static QString cacheKey(const QString& path) {
    QFileInfo fi(path);
    QByteArray id = (fi.absoluteFilePath() + '|' + QString::number(fi.size()) + '|' +
                     QString::number(fi.lastModified().toMSecsSinceEpoch())).toUtf8();
    return QCryptographicHash::hash(id, QCryptographicHash::Sha1).toHex().left(24);
}

std::optional<ClipKind> mediaKindOf(const QString& path) {
    const MediaExts& x = mediaExts();
    const QString e = QFileInfo(path).suffix().toLower();
    if (x.video.contains(e)) return ClipKind::Video;
    if (x.image.contains(e)) return ClipKind::Image;
    if (x.audio.contains(e)) return ClipKind::Audio;
    return std::nullopt;
}

QString mediaFilter() {
    const MediaExts& x = mediaExts();
    QStringList all;
    for (const QStringList* l : {&x.video, &x.image, &x.audio})
        for (const QString& e : *l) all << "*." + e;
    return "Media (" + all.join(' ') + ");;All files (*)";
}

MediaLibrary::MediaLibrary(QString cacheFolder, QObject* parent) : QObject(parent) {
    cacheDir = cacheFolder.isEmpty() ? dataDir() + "/cache" : cacheFolder;
    QDir().mkpath(cacheDir + "/thumbs");
    QDir().mkpath(cacheDir + "/proxies");
    QDir().mkpath(cacheDir + "/waves");
    // A crash or forced close leaves half-written proxies behind; they are never valid.
    for (const QFileInfo& f : QDir(cacheDir + "/proxies").entryInfoList({"*.part.mkv"}, QDir::Files))
        QFile::remove(f.absoluteFilePath());
    wavePool.setMaxThreadCount(1);
    thumbPool.setMaxThreadCount(2);   // an 8K decoder is heavy on RAM
    for (bool gpu : {true, false}) {  // one job per queue; one GPU decoder at a time
        workers.push_back(QThread::create([this, gpu] { worker(gpu); }));
        workers.back()->start();
    }
}

MediaLibrary::~MediaLibrary() {
    {
        std::lock_guard lk(mx);
        cancel = true;
    }
    cv.notify_all();
    thumbPool.clear();
    wavePool.clear();
    thumbPool.waitForDone();
    wavePool.waitForDone();
    for (QThread* t : workers) { t->wait(); delete t; }
}

QString MediaLibrary::playPath(const QString& path) const {
    int i = indexOf(path);
    return i >= 0 && !items[i].proxy.isEmpty() ? items[i].proxy : path;
}

int MediaLibrary::add(const QString& path) {
    if (int i = indexOf(path); i >= 0) return i;
    const int idx = count();
    const ClipKind kind = mediaKindOf(path).value_or(ClipKind::Video);
    items.push_back({path, kind});
    byPath.insert(path, idx);

    const QString thumbFile = cacheDir + "/thumbs/" + cacheKey(path) + ".png";
    thumbPool.start([=] {
        if (cancel) return;
        QImage img;
        double dur = 0;
        int height = 0;
        bool audio = false;
        QString codec;
        if (kind == ClipKind::Video && img.load(thumbFile) && !img.text("codec").isEmpty()) {   // facts are stored in the PNG text
            dur = img.text("dur").toDouble();
            audio = img.text("audio") == "1";
            codec = img.text("codec");
            height = img.text("height").toInt();
        } else if (kind == ClipKind::Image) {
            img = QImage(path).scaled(320, 180, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            dur = img.isNull() ? 0 : 5;               // the default still length
        } else if (kind == ClipKind::Audio) {
            AudioReader r(path);
            dur = r.ok() ? r.duration() : 0;
            audio = dur > 0;
        } else {
            VideoReader r(path);
            if (r.ok()) {
                dur = r.duration();
                audio = r.hasAudio();
                codec = r.codec();
                height = r.height();
                img = r.frameAt(std::min(1.0, dur / 2), {320, 180}, false);   // nearest keyframe: fast on 8K
                if (!img.isNull()) {
                    img.setText("dur", QString::number(dur, 'f', 6));
                    img.setText("audio", audio ? "1" : "0");
                    img.setText("codec", codec);
                    img.setText("height", QString::number(height));
                    img.save(thumbFile);
                }
            }
        }
        QMetaObject::invokeMethod(this, [=] {
            Media& m = items[idx];
            m.dur = dur; m.hasAudio = audio; m.thumb = img; m.codec = codec; m.height = height;
            m.ready = dur > 0;
            m.probed = true;
            emit mediaReady(idx);
            if (m.ready && m.height > 540) startProxy(idx);
            if (m.ready && m.hasAudio) startWave(idx);
        });
    });
    return idx;
}

void MediaLibrary::startWave(int idx) {
    const QString path = items[idx].path;
    const double dur = items[idx].dur;
    const QString file = cacheDir + "/waves/" + cacheKey(path) + ".bin";
    wavePool.start([=] {
        const int n = int(std::ceil(dur * 100));
        std::vector<float> peaks(n);
        QFile f(file);
        if (f.open(QIODevice::ReadOnly) && f.size() == qint64(n) * qint64(sizeof(float))) {
            f.read(reinterpret_cast<char*>(peaks.data()), f.size());
        } else {
            f.close();
            AudioReader r(path);
            constexpr int per = kAudioRate / 100;
            std::vector<float> buf(per * 2 * 10);     // 10 peaks per read
            for (int i = 0; i < n && !cancel; i += 10) {
                const int got = std::min(10, n - i);
                r.read(double(i) / 100, buf.data(), got * per);
                for (int k = 0; k < got; ++k) {
                    float mx = 0;
                    for (int j = 0; j < per; ++j) mx = std::max(mx, std::abs(buf[(k * per + j) * 2] + buf[(k * per + j) * 2 + 1]) / 2);
                    peaks[i + k] = std::min(mx, 1.0f);
                }
            }
            if (cancel) return;
            if (QFile out(file + ".part"); out.open(QIODevice::WriteOnly)) {   // renamed only when complete
                out.write(reinterpret_cast<const char*>(peaks.data()), qint64(n) * qint64(sizeof(float)));
                out.close();
                QFile::rename(file + ".part", file);
            }
        }
        QMetaObject::invokeMethod(this, [=, p = std::move(peaks)]() mutable {
            items[idx].peaks = std::move(p);
            emit waveReady(idx);
        });
    });
}

void MediaLibrary::startProxy(int idx) {
    ++proxiesWanted;
    const QString path = items[idx].path;
    const QString proxyFile = cacheDir + "/proxies/" + cacheKey(path) + ".mkv";
    if (QFile::exists(proxyFile)) { update(idx, ProxyState::Ready, 1, proxyFile); return; }
    if (active++ == 0) { batchClock.restart(); batchDoneSec = 0; }
    items[idx].proxyState = ProxyState::Waiting;
    emit proxyProgress(idx);
    {
        std::lock_guard lk(mx);
        pending.push_back({idx, path, proxyFile, items[idx].dur, items[idx].codec == "hevc"});
    }
    cv.notify_all();
}

void MediaLibrary::setFocus(const QStringList& paths) {
    std::lock_guard lk(mx);
    rank.clear();
    for (int i = 0; i < paths.size(); ++i) rank.insert(paths[i], i);   // a path listed twice keeps its last rank
}

double MediaLibrary::proxySecondsLeft() const {
    double left = 0, done = batchDoneSec;
    for (const Media& m : items)
        if (m.proxyState == ProxyState::Waiting || m.proxyState == ProxyState::Running) {
            left += m.dur * (1 - m.proxyProgress);
            done += m.dur * m.proxyProgress;
        }
    const double wall = batchClock.isValid() ? batchClock.elapsed() / 1000.0 : 0;
    return done > 0 && wall > 0 ? left * wall / done : -1;
}

void MediaLibrary::update(int idx, ProxyState s, double p, const QString& file) {
    Media& m = items[idx];
    if (s == ProxyState::Running && m.proxyState != ProxyState::Running && m.proxyState != ProxyState::Waiting) return;
    const bool wasActive = m.proxyState == ProxyState::Waiting || m.proxyState == ProxyState::Running;
    m.proxyState = s;
    m.proxyProgress = p;
    if (wasActive && s != ProxyState::Running) --active;
    if (s == ProxyState::Ready) {
        m.proxy = file;
        ++proxiesMade;
        if (wasActive) batchDoneSec += m.dur;
    }
    emit proxyProgress(idx);
    if (s == ProxyState::Ready) emit proxyReady(idx);
}

void MediaLibrary::worker(bool gpu) {
    for (;;) {
        Job j;
        {
            std::unique_lock lk(mx);
            auto it = pending.end();
            cv.wait(lk, [&] {
                if (cancel) return true;
                int best = INT_MAX;
                it = pending.end();
                for (auto q = pending.begin(); q != pending.end(); ++q) {
                    const int r = rank.value(q->path, INT_MAX - 1);
                    if (q->gpu == gpu && r < best) { best = r; it = q; }   // strict <: import order breaks ties
                }
                return it != pending.end();
            });
            if (cancel) return;
            j = *it;
            pending.erase(it);
        }
        runJob(j);
    }
}

void MediaLibrary::runJob(const Job& j) {
    auto post = [this, idx = j.idx, file = j.proxyFile](ProxyState s, double p) {
        QMetaObject::invokeMethod(this, [=] { update(idx, s, p, file); });
    };
    post(ProxyState::Running, 0);
    const QString part = j.proxyFile + ".part.mkv";    // renamed only when complete
    QStringList args{"-y", "-v", "error", "-progress", "pipe:1", "-nostats"};
    if (j.gpu) args << "-hwaccel" << "d3d11va";        // falls back to CPU if the GPU says no
    args << "-i" << j.path << "-map" << "0:v:0"
         << "-vf" << "scale=-2:360:flags=fast_bilinear" << "-c:v" << "mjpeg" << "-q:v" << "5"
         << "-an" << part;
    QProcess p;
    p.start(ffmpegPath(), args);
    bool ok = p.waitForStarted();
    QElapsedTimer sent;
    sent.start();
    while (ok && p.state() != QProcess::NotRunning) {
        if (cancel) { p.kill(); p.waitForFinished(); QFile::remove(part); return; }
        p.waitForReadyRead(100);
        while (p.canReadLine()) {
            const QByteArray line = p.readLine();
            bool num = false;
            const qint64 us = line.startsWith("out_time_us=") ? line.mid(12).trimmed().toLongLong(&num) : 0;
            if (num && sent.elapsed() >= 250) {        // at most ~4 reports per second
                sent.restart();
                post(ProxyState::Running, std::clamp(us / 1e6 / j.dur, 0.0, 1.0));
            }
        }
    }
    ok = ok && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0 && QFile::rename(part, j.proxyFile);
    if (!ok) QFile::remove(part);
    post(ok ? ProxyState::Ready : ProxyState::Failed, ok ? 1 : 0);
}
