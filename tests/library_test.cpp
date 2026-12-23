#include "library.h"
#include "audio.h"
#include "media.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    useDataTemp();
    QTemporaryDir cache(dataDir() + "/tmp/libtest-XXXXXX");
    const QStringList clips{dataDir() + "/testmedia/clips/clip01.mp4", dataDir() + "/testmedia/clips/clip02.mp4",
                            dataDir() + "/testmedia/clips/clip03.mp4"};
    QStringList log;                                    // "state" transitions in global order, e.g. "2:Running"
    std::map<int, std::vector<ProxyState>> states;
    std::map<int, double> lastP;
    double leftSeen = -1;
    bool runningSeen = false;
    {
        MediaLibrary lib(cache.path());
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&lib, &MediaLibrary::proxyProgress, [&](int i) {
            const Media& m = lib.at(i);
            CHECK(m.proxyProgress >= 0 && m.proxyProgress <= 1);
            CHECK(m.proxyProgress >= lastP[i]);
            lastP[i] = m.proxyProgress;
            auto& v = states[i];
            if (v.empty() || v.back() != m.proxyState) { v.push_back(m.proxyState); log << QString("%1:%2").arg(i).arg(int(m.proxyState)); }
            if (m.proxyState == ProxyState::Running) { runningSeen = true; leftSeen = std::max(leftSeen, lib.proxySecondsLeft()); }
            if (lib.proxiesDone() == 3) loop.quit();
        });
        for (const QString& c : clips) lib.add(c);
        lib.setFocus({clips[2]});
        timeout.start(120000);
        loop.exec();
        CHECK(lib.proxiesDone() == 3);
        for (int i = 0; i < 3; ++i) {
            auto& v = states[i];
            CHECK((v == std::vector<ProxyState>{ProxyState::Waiting, ProxyState::Running, ProxyState::Ready}));
            VideoReader r(lib.at(i).proxy);
            CHECK(r.ok() && r.height() == 360);
        }
        // Whichever clip was probed first may start before setFocus has any say; after that the focused clip
        // (2) must run before the remaining one.
        int first = -1;
        for (const QString& e : log) if (e.endsWith(":2")) { first = e.left(1).toInt(); break; }
        if (first != 2) CHECK(log.indexOf("2:2") < log.indexOf(QString("%1:2").arg(first == 0 ? 1 : 0)));
        CHECK(runningSeen && leftSeen >= 0);
        CHECK(lib.proxySecondsLeft() == 0);
    }
    // cancel: many jobs, destroy while one runs
    {
        QTemporaryDir c2(dataDir() + "/tmp/libtest-XXXXXX");
        auto* lib = new MediaLibrary(c2.path());
        QEventLoop loop;
        QObject::connect(lib, &MediaLibrary::proxyProgress, [&](int i) { if (lib->at(i).proxyState == ProxyState::Running) loop.quit(); });
        QTimer::singleShot(60000, &loop, &QEventLoop::quit);
        for (int i = 4; i <= 8; ++i) lib->add(QString(dataDir() + "/testmedia/clips/clip%1.mp4").arg(i, 2, 10, QChar('0')));
        loop.exec();
        QElapsedTimer t;
        t.start();
        delete lib;
        CHECK(t.elapsed() < 2000);
        CHECK(QDir(c2.path() + "/proxies").entryList({"*.part.mkv"}).isEmpty());
    }
    // images and audio: kind, no proxy, waveform peaks, disk cache reused by a second library
    {
        const QString d = dataDir() + "/tmp/";
        auto make = [&](const QStringList& a) {
            QProcess p;
            p.start(ffmpegPath(), QStringList{"-y", "-v", "error"} + a);
            return p.waitForFinished(30000) && p.exitCode() == 0;
        };
        CHECK(make({"-f", "lavfi", "-i", "testsrc=size=64x48:d=1", "-frames:v", "1", d + "lib_t.png"}));
        CHECK(make({"-f", "lavfi", "-i", "sine=frequency=440:duration=2", d + "lib_t.wav"}));
        CHECK(make({"-f", "lavfi", "-i", "sine=frequency=440:duration=2", d + "lib_t.mp3"}));
        const QStringList files{d + "lib_t.png", d + "lib_t.wav", d + "lib_t.mp3"};
        QTemporaryDir c3(dataDir() + "/tmp/libtest-XXXXXX");
        auto run = [&](std::vector<std::vector<float>>& peaks) {
            MediaLibrary lib(c3.path());
            QEventLoop loop;
            int waves = 0;
            QObject::connect(&lib, &MediaLibrary::waveReady, [&] { if (++waves == 2) loop.quit(); });
            QTimer::singleShot(20000, &loop, &QEventLoop::quit);
            for (const QString& f : files) lib.add(f);
            loop.exec();
            CHECK(waves == 2);
            const ClipKind kinds[] = {ClipKind::Image, ClipKind::Audio, ClipKind::Audio};
            for (int i = 0; i < 3; ++i) {
                const Media& m = lib.at(i);
                CHECK(m.ready && m.kind == kinds[i] && m.proxy.isEmpty() && m.proxyState == ProxyState::None);
            }
            CHECK(!lib.at(0).thumb.isNull() && lib.at(0).peaks.empty());
            for (int i = 1; i < 3; ++i) {
                const Media& m = lib.at(i);
                CHECK(m.dur > 1.9 && m.dur < 2.2 && m.hasAudio);
                CHECK(std::abs(int(m.peaks.size()) - int(100 * m.dur)) <= 1);
                float mx = 0;
                for (float v : m.peaks) { CHECK(v >= 0 && v <= 1); mx = std::max(mx, v); }
                CHECK(mx > 0.1f);
                peaks.push_back(m.peaks);
            }
        };
        std::vector<std::vector<float>> first, second;
        run(first);
        const QFileInfoList bins = QDir(c3.path() + "/waves").entryInfoList({"*.bin"}, QDir::Files);
        CHECK(bins.size() == 2);
        QList<QDateTime> stamps;
        for (const QFileInfo& b : bins) stamps << b.lastModified();
        run(second);
        CHECK(first == second);
        const QFileInfoList bins2 = QDir(c3.path() + "/waves").entryInfoList({"*.bin"}, QDir::Files);
        CHECK(bins2.size() == 2);
        for (int i = 0; i < bins2.size() && i < stamps.size(); ++i) CHECK(bins2[i].lastModified() == stamps[i]);
    }
    // reversed clips: the copy plays the source range backwards (frames and audio), also when joined from segments
    {
        const QString d = dataDir() + "/tmp/";
        auto make = [&](const QStringList& a) {
            QProcess p;
            p.start(ffmpegPath(), QStringList{"-y", "-v", "error"} + a);
            return p.waitForFinished(60000) && p.exitCode() == 0;
        };
        // moving picture + audio ramp 0 -> 0.9 over the whole clip, MJPEG + PCM so frames are exact
        auto clipFile = [&](const QString& name, int secs) {
            const QString f = d + name;
            return make({"-f", "lavfi", "-i", QString("testsrc2=size=160x120:rate=30:duration=%1").arg(secs),
                         "-f", "lavfi", "-i", QString("aevalsrc=0.9*t/%1:s=48000:d=%1").arg(secs),
                         "-c:v", "mjpeg", "-q:v", "2", "-c:a", "pcm_s16le", f}) ? f : QString();
        };
        auto diff = [](const QImage& a, const QImage& b) {     // mean absolute difference per channel, 0..255
            if (a.isNull() || a.size() != b.size()) return 255.0;
            const QImage x = a.convertToFormat(QImage::Format_RGB32), y = b.convertToFormat(QImage::Format_RGB32);
            double s = 0;
            for (int r = 0; r < x.height(); ++r)
                for (int c = 0; c < x.width(); ++c) {
                    const QRgb p = x.pixel(c, r), q = y.pixel(c, r);
                    s += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q));
                }
            return s / (3.0 * x.width() * x.height());
        };
        const int sizes[] = {3, 12};                           // 12 s: two segments joined
        for (int secs : sizes) {
            const QString src = clipFile(QString("rev_src%1.mkv").arg(secs), secs);
            CHECK(!src.isEmpty());
            QTemporaryDir c4(dataDir() + "/tmp/libtest-XXXXXX");
            MediaLibrary lib(c4.path());
            Clip c = Clip::media(ClipKind::Video, src, secs, 0, 0);
            c.reversed = true;
            QEventLoop loop;
            int ready = 0;
            double lastP = 0;
            QObject::connect(&lib, &MediaLibrary::reverseProgress, [&] {
                const auto st = lib.reverseStatus();
                CHECK(st.total == 1 && st.progress >= lastP && st.progress <= 1);
                lastP = st.progress;
            });
            QObject::connect(&lib, &MediaLibrary::reverseReady, [&] { ++ready; loop.quit(); });
            QTimer::singleShot(60000, &loop, &QEventLoop::quit);
            CHECK(lib.reverseState(c) == ReverseState::None);
            lib.reverse(c);
            lib.reverse(c);                                     // the same range again starts no second job
            CHECK(lib.reverseState(c) == ReverseState::Pending && lib.reverseStatus().total == 1);
            QElapsedTimer clock;
            clock.start();
            loop.exec();
            std::printf("  reversed %d s clip in %.1f s\n", secs, clock.elapsed() / 1000.0);
            CHECK(ready == 1 && lib.reverseState(c) == ReverseState::Ready && lib.reverseStatus().done == 1);
            const QString rf = lib.reversedFile(c);
            CHECK(QFile::exists(rf) && rf.startsWith(c4.path() + "/reversed/"));
            CHECK(QDir(c4.path() + "/reversed").entryList({"*.part.*"}, QDir::Files).isEmpty());

            VideoReader fwd(src), rev(rf);
            CHECK(rev.ok() && std::abs(rev.duration() - secs) < 0.2);
            const double last = secs - 1.0 / 30;                // time of the last source frame
            const QSize box(160, 120);
            CHECK(diff(rev.frameAt(0, box, true), fwd.frameAt(last, box, true)) < 6);
            for (double t : {1.0, 2.0, 2.5, secs - 1.0}) {      // 2.0 / 2.5 s: right behind the segment join of the 12 s clip
                const QImage want = fwd.frameAt(last - t, box, true), got = rev.frameAt(t, box, true);
                CHECK(diff(got, want) < 6);
                CHECK(diff(got, fwd.frameAt(last - t - 0.4, box, true)) > 6);   // and not some other frame
            }
            AudioReader ra(rf);
            CHECK(ra.ok());
            std::vector<float> a(4800 * 2);
            auto level = [&](double t) { ra.read(t, a.data(), 4800); return double(a[4800]); };   // sample at the middle of 0.1 s
            for (double t : {0.0, 1.0, secs / 2.0, secs - 0.5}) {
                const double expect = 0.9 * (1 - (t + 0.05) / secs);                              // the ramp, backwards
                CHECK(std::abs(level(t) - expect) < 0.04);
            }
            // a second library finds the file: no job, Ready at once
            MediaLibrary again(c4.path());
            again.reverse(c);
            CHECK(again.reverseState(c) == ReverseState::Ready);
            // other range = other file
            Clip trimmed = c;
            trimmed.out = secs - 1;
            CHECK(reversedPath(trimmed, c4.path()) != rf && !QFile::exists(reversedPath(trimmed, c4.path())));
            // the model: playing a reversed clip reads its copy from the start
            CHECK(std::abs(c.srcAt(0.5) - 0.5) < 1e-9 && std::abs(c.origAt(0.5) - (secs - 0.5)) < 1e-9);
        }
        // a file that cannot be read fails cleanly
        {
            MediaLibrary lib(dataDir() + "/tmp/libtest-none");
            Clip c = Clip::media(ClipKind::Video, d + "does_not_exist.mkv", 2, 0, 0);
            c.reversed = true;
            QEventLoop loop;
            QObject::connect(&lib, &MediaLibrary::reverseProgress, [&] { if (lib.reverseState(c) == ReverseState::Failed) loop.quit(); });
            QTimer::singleShot(20000, &loop, &QEventLoop::quit);
            lib.reverse(c);
            loop.exec();
            CHECK(lib.reverseState(c) == ReverseState::Failed);
        }
        QDir(dataDir() + "/tmp/libtest-none").removeRecursively();
    }
    // unused cache files go, those of open files and half-made ones stay; no proxies while they are off
    {
        QTemporaryDir c5(dataDir() + "/tmp/libtest-XXXXXX");
        MediaLibrary lib(c5.path());
        lib.setMakeProxies(false);
        QEventLoop loop;
        QObject::connect(&lib, &MediaLibrary::mediaReady, &loop, &QEventLoop::quit);
        QTimer::singleShot(20000, &loop, &QEventLoop::quit);
        lib.add(clips[0]);
        loop.exec();
        CHECK(lib.at(0).ready && lib.at(0).proxyState == ProxyState::None && lib.proxiesNeeded() == 0);
        const auto put = [&](const QString& f) { QFile o(c5.filePath(f)); if (o.open(QIODevice::WriteOnly)) o.write(QByteArray(1000, 'x')); };
        put("proxies/old.mkv"); put("scrub/old.proxy.png"); put("reversed/mine.mkv"); put("reversed/old.mkv"); put("proxies/now.part.mkv");
        const qsizetype thumbs = QDir(c5.filePath("thumbs")).entryList(QDir::Files).size();
        CHECK(thumbs == 1 && lib.deleteUnused({c5.filePath("reversed/mine.mkv")}) == 3000);
        CHECK(QFile::exists(c5.filePath("reversed/mine.mkv")) && QFile::exists(c5.filePath("proxies/now.part.mkv")) && !QFile::exists(c5.filePath("proxies/old.mkv")));
        CHECK(QDir(c5.filePath("thumbs")).entryList(QDir::Files).size() == thumbs);
        // a reversed copy that was deleted is made again
        Clip rc = Clip::media(ClipKind::Video, clips[0], 1, 0, 0);
        rc.reversed = true;
        const auto made = [&] {
            QEventLoop l;
            QObject::connect(&lib, &MediaLibrary::reverseReady, &l, &QEventLoop::quit);
            QTimer::singleShot(20000, &l, &QEventLoop::quit);
            QTimer::singleShot(0, &l, [&] { lib.reverse(rc); });
            l.exec();
            return lib.reverseState(rc) == ReverseState::Ready && QFile::exists(lib.reversedFile(rc));
        };
        CHECK(made() && lib.deleteUnused({}) > 0 && !QFile::exists(lib.reversedFile(rc)) && made());
        lib.setMakeProxies(true);
        CHECK(lib.at(0).proxyState == ProxyState::Waiting || lib.at(0).proxyState == ProxyState::Running);
    }
    if (failures) return 1;
    std::puts("library_test OK");
    return 0;
}
