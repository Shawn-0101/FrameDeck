#include "library.h"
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
    if (failures) return 1;
    std::puts("library_test OK");
    return 0;
}
