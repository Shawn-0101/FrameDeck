#include "library.h"
#include "audio.h"
#include "media.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QProcess>
#include <QElapsedTimer>
#include <QFile>
#include <QPainter>
#include <QThread>
#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <set>
#include <thread>
#define NOMINMAX
#include <windows.h>

BackgroundScope::BackgroundScope() { on = SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN); }
BackgroundScope::~BackgroundScope() { if (on) SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END); }

bool startBackgroundProcess(QProcess& p, const QString& program, const QStringList& args) {
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= BELOW_NORMAL_PRIORITY_CLASS; });
    p.start(program, args);
    if (!p.waitForStarted()) return false;
    // SetProcessInformation does not exist before Windows 10 1709, so it is looked up at run time.
    using SetInfo = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
    static const SetInfo setInfo = reinterpret_cast<SetInfo>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation")));
    if (setInfo)
        if (HANDLE h = OpenProcess(PROCESS_SET_INFORMATION, FALSE, DWORD(p.processId()))) {
            struct { ULONG version, controlMask, stateMask; } throttle{1, 1, 1};   // version 1, EXECUTION_SPEED on
            setInfo(h, 4 /* ProcessPowerThrottling */, &throttle, sizeof throttle);
            CloseHandle(h);
        }
    return true;
}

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

QHash<QString, QString> findMoved(const QStringList& missing, const QString& folder) {
    QHash<QString, QStringList> named;                // file name -> the missing paths with that name
    for (const QString& m : missing) named[QFileInfo(m).fileName().toLower()] << m;
    // how many folder names above the file are the same
    const auto alike = [](const QString& a, const QString& b) {
        const QStringList x = QDir::cleanPath(a).toLower().split('/'), y = QDir::cleanPath(b).toLower().split('/');
        int n = 0;
        while (n < std::min(x.size(), y.size()) && x[x.size() - 1 - n] == y[y.size() - 1 - n]) ++n;
        return n;
    };
    QHash<QString, QString> found;
    QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString f = it.next();
        for (const QString& m : named.value(it.fileName().toLower()))
            if (!found.contains(m) || alike(m, f) > alike(m, found[m])) found[m] = f;
    }
    return found;
}

MediaLibrary::MediaLibrary(QString cacheFolder, QObject* parent) : QObject(parent) {
    cacheDir = cacheFolder.isEmpty() ? dataDir() + "/cache" : cacheFolder;
    QDir().mkpath(cacheDir + "/thumbs");
    QDir().mkpath(cacheDir + "/proxies");
    QDir().mkpath(cacheDir + "/waves");
    QDir().mkpath(cacheDir + "/reversed");
    QDir().mkpath(cacheDir + "/scrub");
    // A crash or forced close leaves half-written proxies, reversed copies and strips behind; they are never valid.
    for (const QString& sub : {"/proxies", "/reversed", "/scrub"})
        for (const QFileInfo& f : QDir(cacheDir + sub).entryInfoList({"*.part.*"}, QDir::Files))
            QFile::remove(f.absoluteFilePath());
    wavePool.setMaxThreadCount(1);
    revPool.setMaxThreadCount(1);
    scrubPool.setMaxThreadCount(1);
    scrubPool.setThreadPriority(QThread::LowPriority);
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
    revPool.clear();
    scrubPool.clear();
    thumbPool.waitForDone();
    wavePool.waitForDone();
    revPool.waitForDone();
    scrubPool.waitForDone();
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
        BackgroundScope background;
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
            if (makeProxies && m.ready && m.height > 540) startProxy(idx);
            if (m.ready && m.hasAudio) startWave(idx);
        });
    });
    return idx;
}

QImage MediaLibrary::buildScrub(const QString& source, double dur, const QString& file, const std::atomic<bool>& cancel) {
    VideoReader r(source);
    if (!r.ok()) return {};
    QImage strip(kScrubW * kScrubFrames, kScrubH, QImage::Format_RGB32);
    strip.fill(QColor(44, 44, 51));
    QPainter p(&strip);
    bool any = false;
    for (int i = 0; i < kScrubFrames; ++i) {
        if (cancel) return {};
        // keyframes only for big originals (fast); proxies and small files are decoded exactly
        const QImage f = r.frameAt(dur * (i + 0.5) / kScrubFrames, {kScrubW, kScrubH}, r.height() <= 1080);
        if (f.isNull()) continue;
        p.drawImage(i * kScrubW + (kScrubW - f.width()) / 2, (kScrubH - f.height()) / 2, f);
        any = true;
    }
    p.end();
    if (!any) return {};
    const QString part = file + ".part.png";
    if (strip.save(part)) { QFile::remove(file); QFile::rename(part, file); }
    return strip;
}

void MediaLibrary::requestScrub(const QString& path) {
    const int idx = indexOf(path);
    if (idx < 0 || items[idx].kind != ClipKind::Video || !items[idx].ready || strips.contains(path) || scrubBusy.contains(path) || scrubFailed.contains(path)) return;
    scrubBusy.insert(path);
    const QString source = playPath(path);
    const double dur = items[idx].dur;
    const QString file = cacheDir + "/scrub/" + cacheKey(path) + (source != path ? ".proxy" : "") + ".png";   // a proxy strip has exact frames
    scrubPool.start([=] {
        BackgroundScope background;
        QImage strip;
        if (!cancel && (!strip.load(file) || strip.size() != QSize(kScrubW * kScrubFrames, kScrubH))) strip = buildScrub(source, dur, file, cancel);
        QMetaObject::invokeMethod(this, [=] {
            scrubBusy.remove(path);
            if (cancel) return;
            if (playPath(path) != source) { requestScrub(path); return; }   // its proxy arrived meanwhile
            if (strip.isNull()) scrubFailed.insert(path);   // not asked again until the file's proxy changes
            else strips.insert(path, new QImage(strip), int(strip.sizeInBytes() / 1024));
            emit scrubReady(path);
        });
    });
}

void MediaLibrary::startWave(int idx) {
    const QString path = items[idx].path;
    const double dur = items[idx].dur;
    const QString file = cacheDir + "/waves/" + cacheKey(path) + ".bin";
    wavePool.start([=] {
        BackgroundScope background;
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

void MediaLibrary::setMakeProxies(bool on) {
    if (makeProxies == on) return;
    makeProxies = on;
    if (on) for (int i = 0; i < count(); ++i)
        if (items[i].ready && items[i].height > 540 && items[i].proxyState == ProxyState::None) startProxy(i);
}

qint64 MediaLibrary::deleteUnused(const QStringList& keep) {
    QSet<QString> used;
    for (const Media& m : items) used.insert(cacheKey(m.path));
    for (const QString& k : keep) used.insert(QFileInfo(k).baseName());
    qint64 freed = 0;
    for (const char* sub : {"/proxies", "/reversed", "/scrub", "/waves", "/thumbs"})
        for (const QFileInfo& f : QDir(cacheDir + sub).entryInfoList(QDir::Files))
            if (!used.contains(f.baseName()) && !f.fileName().contains(".part") && QFile::remove(f.absoluteFilePath())) freed += f.size();
    revState.removeIf([](const auto& s) { return s.value() == ReverseState::Ready; });   // reverse() looks again whether the file is there
    return freed;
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
    if (s == ProxyState::Ready) {
        const QString path = items[idx].path;
        scrubFailed.remove(path);
        if (strips.remove(path)) requestScrub(path);   // rebuild from the proxy: exact frames instead of keyframes
        emit proxyReady(idx);
    }
}

void MediaLibrary::worker(bool gpu) {
    BackgroundScope background;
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

// Runs ffmpeg.exe in the background (below normal priority, EcoQoS; args include "-progress pipe:1") and calls onTime(seconds of output so far) about 4 times a second.
// False when it fails or `cancel` is set; then *error gets the tail of its messages.
static bool runFfmpeg(const QStringList& args, const std::atomic<bool>& cancel, const std::function<void(double)>& onTime,
                      QString* error) {
    QProcess p;
    bool ok = startBackgroundProcess(p, ffmpegPath(), args);
    QElapsedTimer sent;
    sent.start();
    while (ok && p.state() != QProcess::NotRunning) {
        if (cancel) { p.kill(); p.waitForFinished(); return false; }
        p.waitForReadyRead(100);
        while (p.canReadLine()) {
            const QByteArray line = p.readLine();
            bool num = false;
            const qint64 us = line.startsWith("out_time_us=") ? line.mid(12).trimmed().toLongLong(&num) : 0;
            if (num && sent.elapsed() >= 250) {        // at most ~4 reports per second
                sent.restart();
                onTime(us / 1e6);
            }
        }
    }
    ok = ok && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    if (!ok && error) *error = p.error() == QProcess::FailedToStart ? "cannot start " + ffmpegPath()
                                                                      : QString::fromLocal8Bit(p.readAllStandardError()).right(400).trimmed();
    return ok;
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
    bool ok = runFfmpeg(args, cancel, [&](double s) { post(ProxyState::Running, std::clamp(s / j.dur, 0.0, 1.0)); }, nullptr);
    if (cancel) { QFile::remove(part); return; }
    ok = ok && QFile::rename(part, j.proxyFile);
    if (!ok) QFile::remove(part);
    post(ok ? ProxyState::Ready : ProxyState::Failed, ok ? 1 : 0);
}

// ---------------------------------------------------------------- reversed clips

QString reversedPath(const Clip& c, const QString& cacheDir) {
    const QByteArray id = (cacheKey(c.path) + '|' + c.reverseKey()).toUtf8();
    return (cacheDir.isEmpty() ? dataDir() + "/cache" : cacheDir) + "/reversed/" +
           QCryptographicHash::hash(id, QCryptographicHash::Sha1).toHex().left(24) + ".mkv";
}

bool makeReversed(const Clip& c, const QString& cacheDir, const std::atomic<bool>& cancel,
                  const std::function<void(double)>& progress, QString* error) {
    auto fail = [&](const QString& e) { if (error) *error = e; return false; };
    const QString out = reversedPath(c, cacheDir);
    if (QFile::exists(out)) return true;
    const double len = c.out - c.in;
    if (!(len > 0) || !QFileInfo::exists(c.path)) return fail("the source range is empty or the file is missing");

    // One maker per file: the export waits while the library is already making the same copy.
    static std::mutex mx;
    static std::set<QString> busy;
    for (;;) {
        { std::lock_guard lk(mx); if (busy.insert(out).second) break; }
        if (cancel) return fail("cancelled");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    struct Release { const QString& k; ~Release() { std::lock_guard lk(mx); busy.erase(k); } } release{out};
    if (QFile::exists(out)) return true;

    QDir().mkpath(QFileInfo(out).absolutePath());
    const bool video = c.kind == ClipKind::Video;
    // `-vf reverse` holds a whole segment of decoded frames: 10 s of 1080p is about 1 GB, so taller sources get shorter segments.
    double seg = 60;                                   // audio only: cheap
    if (video) {
        const double h = std::max(1, VideoReader(c.path).height());
        seg = std::clamp(10 * (1080 / h) * (1080 / h), 1.0, 10.0);
    }
    const int n = int(std::ceil(len / seg - 1e-9));
    QStringList parts;                                 // last segment first: that is how the reversed clip starts
    QString list;
    auto cleanup = [&] { for (const QString& f : parts) QFile::remove(f); QFile::remove(out + ".part.txt"); QFile::remove(out + ".part.mkv"); };
    for (int k = n - 1; k >= 0; --k) {
        const double a = c.in + k * seg, l = std::min(seg, c.out - a);
        const QString part = QString("%1.%2.part.mkv").arg(out).arg(k);
        QStringList args{"-y", "-v", "error", "-progress", "pipe:1", "-nostats", "-ss", QString::number(a, 'f', 4),
                         "-t", QString::number(l, 'f', 4), "-i", c.path};
        if (video) args << "-map" << "0:v:0" << "-vf" << "reverse" << "-c:v" << "mjpeg" << "-q:v" << "3";
        args << "-map" << "0:a:0?" << "-af" << "areverse" << "-c:a" << "pcm_s16le" << part;
        parts << part;
        list += "file '" + QDir::fromNativeSeparators(part).replace('\'', "'\\''") + "'\n";
        const int done = n - 1 - k;
        QString err;
        if (!runFfmpeg(args, cancel, [&](double s) { if (progress) progress((done + std::clamp(s / l, 0.0, 1.0)) / n); }, &err)) {
            cleanup();
            return fail(cancel ? "cancelled" : "ffmpeg failed: " + err);
        }
    }
    bool ok;
    QString err;
    if (n == 1) ok = QFile::rename(parts[0], out);
    else {
        QFile lf(out + ".part.txt");
        ok = lf.open(QIODevice::WriteOnly) && lf.write(list.toUtf8()) > 0;
        lf.close();
        ok = ok && runFfmpeg({"-y", "-v", "error", "-progress", "pipe:1", "-nostats", "-f", "concat", "-safe", "0", "-i", lf.fileName(),
                             "-c", "copy", out + ".part.mkv"}, cancel, [](double) {}, &err)
                && QFile::rename(out + ".part.mkv", out);
    }
    cleanup();
    return ok ? true : fail(cancel ? "cancelled" : "could not join the segments: " + err);
}

QHash<QString, QString> reversedMap(const Timeline& tl) {
    QHash<QString, QString> m;
    visitClips(tl, [&](const Clip& c) {
        if (c.reversed && !c.still && !c.path.isEmpty())
            if (const QString f = reversedPath(c); QFile::exists(f)) m.insert(c.reverseKey(), f);
    });
    return m;
}

void MediaLibrary::reverse(const Clip& c) {
    if (!c.reversed || c.still || c.path.isEmpty()) return;
    const QString key = c.reverseKey();
    if (revState.contains(key)) return;
    if (QFile::exists(reversedFile(c))) { revState.insert(key, ReverseState::Ready); emit reverseReady(); return; }
    revState.insert(key, ReverseState::Pending);
    revProg.insert(key, 0);
    emit reverseProgress();
    revPool.start([this, c, key] {
        BackgroundScope background;
        if (cancel) return;
        QString err;
        const bool ok = makeReversed(c, cacheDir, cancel, [this, key](double p) {
            QMetaObject::invokeMethod(this, [=] { revProg[key] = p; emit reverseProgress(); });
        }, &err);
        if (cancel) return;
        QMetaObject::invokeMethod(this, [=] {
            revState[key] = ok ? ReverseState::Ready : ReverseState::Failed;
            revProg[key] = 1;
            emit reverseProgress();
            if (ok) emit reverseReady();
        });
    });
}

MediaLibrary::ReverseStatus MediaLibrary::reverseStatus() const {
    ReverseStatus s;
    s.total = int(revProg.size());
    for (auto it = revProg.cbegin(); it != revProg.cend(); ++it) { s.done += it.value() >= 1; s.progress += it.value(); }
    return s;
}
