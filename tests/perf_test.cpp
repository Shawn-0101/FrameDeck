// perf_test: headless benchmark. Prints one line per metric "name value unit", then "perf_test OK".
// Input: <data>\testmedia\clips\clip01..40.mp4. Proxies and caches go to <data>\tmp\perf_cache (deleted at the end).
// Runs at below-normal priority in about two minutes. It uses the real code paths: VideoReader, ReaderPool, renderFrame,
// MainWindow (included like app_test does), TimelineView, AudioMixer, MediaLibrary, exportTimeline.
#include <QtWidgets>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <cstdio>
#define main fd_main            // the real MainWindow lives in main.cpp
#include "main.cpp"
#undef main
#include <psapi.h>
#include <tlhelp32.h>

struct AppTestAccess {   // MainWindow's friend
    static Timeline& tl(MainWindow& w) { return w.tl; }
    static PreviewRenderer& renderer(MainWindow& w) { return w.renderer; }
    static void seek(MainWindow& w, double t) { w.seekTo(t); }
    static void tick(MainWindow& w) { w.tick(); }
};

static void metric(const char* name, double v, const char* unit) {
    std::printf("%s %.2f %s\n", name, v, unit);
    std::fflush(stdout);
}

static double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

static double p95(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, size_t(v.size() * 0.95))];
}

static double mean(const std::vector<double>& v) {
    double s = 0;
    for (double x : v) s += x;
    return s / double(v.size());
}

template <class Pred>
static bool waitFor(Pred done, int ms) {
    QElapsedTimer t;
    t.start();
    while (!done()) {
        if (t.elapsed() > ms) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return true;
}

static QString clipPath(int i) { return dataDir() + QString("/testmedia/clips/clip%1.mp4").arg(i + 1, 2, 10, QChar('0')); }

static double clipDur(int i) {
    static std::vector<double> d(40, -1);
    if (d[i] < 0) d[i] = VideoReader(clipPath(i)).duration();
    return d[i];
}

// A muted clip (the playback test must be silent), the whole file.
static Clip vclip(int i, double start, int track = 0) {
    Clip c = Clip::media(ClipKind::Video, clipPath(i), clipDur(i), start, track);
    c.muted = true;
    return c;
}

// 20 sequential frames from t0 at 30 fps, three passes, median ms per frame. The first frame of a pass seeks and is not timed.
static double renderMs(const Timeline& tl, double t0, QSize size, int frames = 20) {
    ReaderPool pool(4, true);
    std::vector<double> runs;
    for (int r = 0; r < 3; ++r) {
        renderFrame(tl, t0, size, pool, true);
        QElapsedTimer c;
        c.start();
        for (int i = 1; i <= frames; ++i) renderFrame(tl, t0 + i / 30.0, size, pool, true);
        runs.push_back(c.nsecsElapsed() / 1e6 / frames);
    }
    return median(runs);
}

constexpr int kProxied = 40;   // files whose proxies are built in the background-priority test (the first 5 are used afterwards)

// Priority class and EcoQoS state (1 on, 0 off, -1 unknown on this Windows) of a running ffmpeg.exe that this process started.
static bool ffmpegChild(DWORD* priorityClass, int* ecoQos) {
    bool found = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    for (BOOL more = snap != INVALID_HANDLE_VALUE && Process32FirstW(snap, &e); more && !found; more = Process32NextW(snap, &e)) {
        if (e.th32ParentProcessID != GetCurrentProcessId() || QString::fromWCharArray(e.szExeFile).compare("ffmpeg.exe", Qt::CaseInsensitive)) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, e.th32ProcessID);
        if (!h) continue;
        found = true;
        *priorityClass = GetPriorityClass(h);
        *ecoQos = -1;
        using GetInfo = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
        static const GetInfo getInfo = reinterpret_cast<GetInfo>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetProcessInformation")));
        struct { ULONG version, controlMask, stateMask; } throttle{1, 0, 0};
        if (getInfo && getInfo(h, 4 /* ProcessPowerThrottling */, &throttle, sizeof throttle)) *ecoQos = (throttle.stateMask & 1) != 0;
        CloseHandle(h);
    }
    if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
    return found;
}

struct Scene { const char* name; Timeline tl; double t0; };

static std::vector<Scene> scenes() {
    std::vector<Scene> s;
    auto add = [&](const char* name, double t0, auto setup) {
        Timeline tl;
        tl.clips = {vclip(0, 0), vclip(1, clipDur(0))};
        setup(tl);
        s.push_back({name, std::move(tl), t0});
    };
    add("cut", 0.5, [](Timeline&) {});
    add("crossfade", clipDur(0) - 0.5, [](Timeline& tl) { tl.clips[1].transition = Transition::Crossfade; tl.clips[1].transitionDur = 1; });
    add("text", 0.5, [](Timeline& tl) {
        Clip t;
        t.kind = ClipKind::Text; t.text = "FrameDeck performance"; t.still = true; t.out = 3; t.track = 1;
        tl.clips.push_back(t);
    });
    add("fillblur", 0.5, [](Timeline& tl) { tl.clips[0].tf.scale = 0.5; tl.clips[0].fill = Fill::Blur; tl.clips[0].fillBlur = 0.5; });
    add("mask", 0.5, [](Timeline& tl) {
        tl.clips[0].mask.shape = MaskShape::Ellipse; tl.clips[0].mask.w = 0.7; tl.clips[0].mask.h = 0.7; tl.clips[0].mask.feather = 0.3;
    });
    add("blurvignette", 0.5, [](Timeline& tl) { tl.clips[0].fx.blur = 0.5; tl.clips[0].fx.vignette = 0.5; });
    return s;
}

static double peakMb() {
    PROCESS_MEMORY_COUNTERS m{};
    GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m);
    return m.PeakWorkingSetSize / 1048576.0;
}

// Timeline of `n` one-second clips on all tracks, cycling over the library's media (so thumbnails and waveforms are drawn).
static Timeline paintTimeline(int n, const std::vector<QString>& paths) {
    Timeline tl;
    tl.magnetMain = false;
    for (int i = 0; i < n; ++i) {
        const int track = i % 5;
        const ClipKind kind = track >= 3 ? ClipKind::Audio : ClipKind::Video;
        Clip c = Clip::media(kind, paths[i % paths.size()], 3, (i / 5) * 3.0, track);
        c.out = 2.5;
        tl.clips.push_back(c);
    }
    return tl;
}

int main(int argc, char** argv) {
    useDataTemp();
    qputenv("QT_QPA_PLATFORM", "offscreen");
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    QApplication app(argc, argv);
    // The app renders on a LowPriority thread of a normal process (base priority 7); this process is below normal (6).
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    bool ok = true;
    for (int i = 0; i < 40; ++i)
        if (!QFile::exists(clipPath(i))) { std::printf("missing %s\n", qPrintable(clipPath(i))); return 2; }
    const QString perfCache = dataDir() + "/tmp/perf_cache";
    QDir(perfCache).removeRecursively();
    QElapsedTimer total;
    total.start();

    // ---- decode, sequential, originals (CPU) at the panel size
    const QSize panel(960, 540);
    {
        VideoReader r(clipPath(0));
        r.frameAt(0, panel, true);
        QElapsedTimer t;
        t.start();
        for (int i = 1; i <= 90; ++i) ok &= !r.frameAt(i / 30.0, panel, true).isNull();
        metric("decode_orig_ms_per_frame", t.nsecsElapsed() / 1e6 / 90, "ms");
    }

    // ---- random exact seeks, originals
    {
        std::vector<std::unique_ptr<VideoReader>> rs;
        for (int i = 0; i < 20; ++i) rs.push_back(std::make_unique<VideoReader>(clipPath(i)));
        QRandomGenerator rng(12345);
        QElapsedTimer t;
        t.start();
        for (int i = 0; i < 100; ++i) {
            VideoReader& r = *rs[rng.bounded(20)];
            ok &= !r.frameAt(rng.generateDouble() * (r.duration() - 0.1), panel, true).isNull();
        }
        metric("seek_orig_ms", t.nsecsElapsed() / 1e6 / 100, "ms");
    }

    // ---- renderFrame at the preview sizes of a 960x540 panel (Full, Half, Quarter)
    for (const Scene& s : scenes())
        for (auto [label, div] : {std::pair<const char*, int>{"full", 1}, {"half", 2}, {"quarter", 4}})
            metric((QString("render_") + s.name + "_" + label + "_ms").toUtf8().constData(), renderMs(s.tl, s.t0, panel / div), "ms");

    // ---- preview render while proxies build (this block runs at normal priority, like the app: its decoder
    // threads then outrank the below-normal ffmpeg child; at below normal they would only share with it)
    MediaLibrary lib(perfCache);
    {
        SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);   // the render thread of the app
        Timeline other;                                           // files that are not being proxied
        other.clips = {vclip(10, 0), vclip(11, clipDur(10))};
        std::vector<double> idleRuns, busyRuns;
        for (int i = 0; i < 3; ++i) idleRuns.push_back(renderMs(other, 0.5, panel, 40));
        const double idle = median(idleRuns);
        QElapsedTimer build;
        build.start();
        for (int i = 0; i < kProxied; ++i) lib.add(clipPath(i));
        bool running = waitFor([&] {
            for (int i = 0; i < kProxied; ++i) if (lib.at(i).proxyState == ProxyState::Running) return true;
            return false;
        }, 60000);
        DWORD prio = 0;
        int eco = -1;
        const bool child = ffmpegChild(&prio, &eco);
        metric("proxy_child_priority_class", prio, "class_0x4000_is_below_normal");
        metric("proxy_child_ecoqos", eco, "1_on_0_off_-1_unknown");
        ok &= child && prio == BELOW_NORMAL_PRIORITY_CLASS;
        for (int i = 0; i < 5; ++i) busyRuns.push_back(renderMs(other, 0.5, panel, 40));
        const double busy = median(busyRuns);
        running &= lib.at(kProxied - 1).proxyState != ProxyState::Ready;   // the last job was still waiting: the build covered the whole measurement
        metric("render_idle_ms", idle, "ms");
        metric("render_while_proxies_build_ms", busy, "ms");
        metric("render_while_proxies_build_ratio", busy / idle, "x");
        SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        ok &= running && waitFor([&] {
            for (int i = 0; i < kProxied; ++i) if (lib.at(i).proxyState != ProxyState::Ready) return false;
            return true;
        }, 120000);
        double src = 0;
        for (int i = 0; i < kProxied; ++i) src += clipDur(i);
        metric("proxy_build_s_per_source_s", build.elapsed() / 1000.0 / src, "s/s");
    }

    // ---- proxies: sequential decode and random seeks
    if (ok) {
        VideoReader r(lib.at(0).proxy);
        r.frameAt(0, panel, true);
        QElapsedTimer t;
        t.start();
        for (int i = 1; i <= 90; ++i) ok &= !r.frameAt(std::min(i / 30.0, r.duration() - 0.05), panel, true).isNull();
        metric("decode_proxy_ms_per_frame", t.nsecsElapsed() / 1e6 / 90, "ms");
        std::vector<std::unique_ptr<VideoReader>> rs;
        for (int i = 0; i < 5; ++i) rs.push_back(std::make_unique<VideoReader>(lib.at(i).proxy));
        QRandomGenerator rng(12345);
        t.start();
        for (int i = 0; i < 100; ++i) {
            VideoReader& v = *rs[rng.bounded(5)];
            ok &= !v.frameAt(rng.generateDouble() * (v.duration() - 0.1), panel, true).isNull();
        }
        metric("seek_proxy_ms", t.nsecsElapsed() / 1e6 / 100, "ms");
    }

    // ---- audio mix: 40 one-second cuts, chunks of 1024 frames
    {
        Timeline tl;
        for (int i = 0; i < 40; ++i) {
            Clip c = Clip::media(ClipKind::Video, clipPath(i), clipDur(i), i, 0);
            c.out = 1;
            tl.clips.push_back(c);
        }
        AudioMixer m;
        m.setTimeline(std::make_shared<Timeline>(tl));
        std::vector<float> buf(1024 * 2);
        std::vector<double> ms;
        for (int n = 0; n < 40 * kAudioRate / 1024; ++n) {
            QElapsedTimer t;
            t.start();
            m.mix(n * 1024.0 / kAudioRate, buf.data(), 1024);
            ms.push_back(t.nsecsElapsed() / 1e6);
        }
        metric("audio_mix_mean_ms", mean(ms), "ms");
        metric("audio_mix_p95_ms", p95(ms), "ms");
        metric("audio_mix_max_ms", *std::max_element(ms.begin(), ms.end()), "ms");
    }

    // ---- export, 10 s timeline at 1280x720
    {
        Timeline tl;
        tl.width = 1280; tl.height = 720;
        for (int i = 0; i < 4; ++i) {
            Clip c = Clip::media(ClipKind::Video, clipPath(i), clipDur(i), i * 2.5, 0);
            c.out = 2.5;
            tl.clips.push_back(c);
        }
        ExportSettings es;
        es.path = dataDir() + "/tmp/perf_export.mp4"; es.width = 1280; es.height = 720;
        std::atomic<bool> noCancel{false};
        QElapsedTimer t;
        t.start();
        const QString err = exportTimeline(tl, es, [](double) {}, noCancel);
        const double wall = t.elapsed() / 1000.0;
        QFile::remove(es.path);
        if (!err.isEmpty()) std::printf("export error: %s\n", qPrintable(err));
        ok &= err.isEmpty();
        metric("export_720p_s_per_output_s", wall / tl.duration(), "s/s");
    }

    // ---- timeline paint (offscreen widget)
    if (ok) {
        std::vector<QString> paths;
        for (int i = 0; i < 5; ++i) paths.push_back(clipPath(i));
        ok &= waitFor([&] {
            for (int i = 0; i < 5; ++i) {
                lib.requestScrub(paths[i]);
                if (lib.at(i).peaks.empty() || lib.at(i).thumb.isNull() || lib.scrubStrip(paths[i]).isNull()) return false;
            }
            return true;
        }, 60000);
        for (int n : {40, 2000}) {
            Timeline tl = paintTimeline(n, paths);
            TimelineView v(&tl, &lib);
            v.resize(1600, 300);
            v.setZoom(80);
            v.show();
            ok &= QTest::qWaitForWindowExposed(&v);
            v.grab();
            std::vector<double> full, head;
            for (int i = 0; i < 20; ++i) {
                v.update();
                QElapsedTimer t;
                t.start();
                v.grab();
                full.push_back(t.nsecsElapsed() / 1e6);
            }
            for (int i = 0; i < 100; ++i) {                      // the playhead moves like in playback: 30 steps a second
                QElapsedTimer t;
                t.start();
                v.setPlayhead(1.0 + i / 30.0, true);
                QCoreApplication::processEvents(QEventLoop::AllEvents);
                head.push_back(t.nsecsElapsed() / 1e6);
            }
            const QByteArray id = QByteArray::number(n);
            metric(("timeline_full_paint_" + id + "_clips_ms").constData(), mean(full), "ms");
            metric(("timeline_playhead_repaint_" + id + "_clips_ms").constData(), mean(head), "ms");
            metric(("timeline_playhead_repaint_" + id + "_clips_p95_ms").constData(), p95(head), "ms");
            ok &= mean(head) <= 3.0;
        }
    }

    // ---- GUI tick with 2000 clips (the document copy and path map the old tick made 60 times a second)
    // ---- and 10 s of playback of a 30 fps timeline, driven by the real MainWindow
    {
        MainWindow w(dataDir() + "/tmp/keys_perf");
        w.resize(1600, 900);
        w.show();
        std::vector<QString> paths;
        for (int i = 0; i < 40; ++i) paths.push_back(clipPath(i));
        AppTestAccess::tl(w) = paintTimeline(2000, paths);
        AppTestAccess::seek(w, 0);
        QCoreApplication::processEvents();
        std::vector<double> ticks;
        for (int i = 0; i < 200; ++i) {
            QElapsedTimer t;
            t.start();
            AppTestAccess::tick(w);
            ticks.push_back(t.nsecsElapsed() / 1e6);
        }
        metric("gui_tick_2000_clips_ms", mean(ticks), "ms");

        Timeline tl;
        tl.fps = 30;
        double at = 0;
        for (int i = 0; i < 8; ++i) { tl.clips.push_back(vclip(i, at)); at += clipDur(i); }
        AppTestAccess::tl(w) = tl;
        AppTestAccess::seek(w, 0);
        waitFor([] { return false; }, 500);
        int renders = 0, dups = 0;
        long long last = -1;
        QObject::connect(&AppTestAccess::renderer(w), &PreviewRenderer::frameReady, &w, [&](const QImage&, qint64, double t) {
            const long long f = static_cast<long long>(std::floor(t * 30 + 1e-6));
            ++renders;
            if (f == last) ++dups;
            last = f;
        });
        w.startPlayback();
        QEventLoop loop;
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
        AppTestAccess::seek(w, 0);                                // stops playback
        metric("play_renders_per_s", renders / 10.0, "1/s");
        metric("play_duplicate_renders_per_s", dups / 10.0, "1/s");
        metric("play_distinct_frames_per_s", (renders - dups) / 10.0, "1/s");
        ok &= renders > 0;
    }

    {   // the first frame after a cut to another file, as the preview thread meets it while playing
        Timeline tl;
        for (int i = 0; i < 12; ++i) tl.clips.push_back(Clip::media(ClipKind::Video, dataDir() + QString("/testmedia/clips/clip%1.mp4").arg(i + 1, 2, 10, QChar('0')), 1, i, 0));
        for (const bool ahead : {false, true}) {
            ReaderPool pool(4, true);
            std::vector<double> ms;
            for (int f = 0; f < 12 * 30; ++f) {
                QElapsedTimer t;
                t.start();
                renderFrame(tl, f / 30.0, {960, 540}, pool, true);
                if (f && f % 30 == 0) ms.push_back(t.nsecsElapsed() / 1e6);
                if (ahead) prepareAhead(tl, f / 30.0, 1, pool);
            }
            metric(ahead ? "cut_first_frame_prepared_ms" : "cut_first_frame_ms", mean(ms), "ms");
        }
    }
    metric("peak_rss_mb", peakMb(), "MB");
    metric("total_runtime_s", total.elapsed() / 1000.0, "s");
    QDir(perfCache).removeRecursively();
    std::puts(ok ? "perf_test OK" : "perf_test FAIL");
    return ok ? 0 : 1;
}
