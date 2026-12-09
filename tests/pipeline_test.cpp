// pipeline_test <clips folder> <proxy folder>
// Speed of each stage, to find bottlenecks: random exact seeks (originals vs proxies), sequential
// decode / renderFrame / pipe-to-ffmpeg as the exporter does them; past-the-end seeks must not crash.
#include "compositor.h"
#include "exporter.h"
#include "media.h"
#include <QDir>
#include <QFile>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QProcess>
#include <QRandomGenerator>
#include <cstdio>

static double bench(const QStringList& files, int seeks) {
    std::vector<std::unique_ptr<VideoReader>> rs;
    for (const QString& f : files) rs.push_back(std::make_unique<VideoReader>(f));
    auto* rng = QRandomGenerator::global();
    QElapsedTimer t; t.start();
    for (int i = 0; i < seeks; ++i) {
        VideoReader& r = *rs[rng->bounded(int(rs.size()))];
        if (r.frameAt(rng->generateDouble() * (r.duration() - 0.1), {960, 540}, true).isNull()) return -1;
    }
    return t.elapsed() / double(seeks);
}

int main(int argc, char** argv) {
    useDataTemp();
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    if (argc < 3) { std::puts("usage: pipeline_test <clips> <proxies>"); return 2; }
    QStringList orig, prox;
    for (auto& fi : QDir(argv[1]).entryInfoList({"*.mp4"}, QDir::Files, QDir::Name)) orig << fi.absoluteFilePath();
    for (auto& fi : QDir(argv[2]).entryInfoList({"*.mkv", "*.avi"}, QDir::Files, QDir::Name))
        if (!fi.fileName().contains(".part.")) prox << fi.absoluteFilePath();
    if (orig.isEmpty() || prox.isEmpty()) { std::puts("no files"); return 2; }
    double a = bench(orig, 200), b = bench(prox.mid(0, 40), 200);
    std::printf("random exact seek, originals (%d files): %.1f ms\n", int(orig.size()), a);
    std::printf("random exact seek, proxies   (%d files): %.1f ms\n", int(std::min<qsizetype>(prox.size(), 40)), b);

    // export stages at 1280x720, 90 sequential frames of one 1080p clip
    const QSize out(1280, 720);
    const int n = 90;
    Timeline tl;
    tl.width = out.width(); tl.height = out.height();
    tl.clips.push_back(Clip::media(ClipKind::Video, orig[0], 3, 0, 0));
    QElapsedTimer t;
    { ReaderPool pool(2, true); t.start(); for (int i = 0; i < n; ++i) pool.frame(orig[0], i / 30.0, out, true); }
    const double dec = t.elapsed() / double(n);
    { ReaderPool pool(2, false); t.start(); for (int i = 0; i < n; ++i) pool.frame(orig[0], i / 30.0, out, true); }
    std::printf("per 720p frame: decode GPU %.1f ms, CPU %.1f ms\n", dec, t.elapsed() / double(n));
    QImage img;
    { ReaderPool pool(2, true); t.start(); for (int i = 0; i < n; ++i) img = renderFrame(tl, i / 30.0, out, pool, true); }
    const double ren = t.elapsed() / double(n);
    QProcess ff;
    ff.start(ffmpegPath(), {"-v", "error", "-f", "rawvideo", "-pix_fmt", "bgra", "-s", "1280x720", "-r", "30", "-i", "-", "-f", "null", "-"});
    ff.waitForStarted();
    t.start();
    for (int i = 0; i < n; ++i) {
        ff.write(reinterpret_cast<const char*>(img.constBits()), img.sizeInBytes());
        while (ff.bytesToWrite() > 0) ff.waitForBytesWritten(1000);
    }
    const double pipe = t.elapsed() / double(n);
    ff.closeWriteChannel();
    ff.waitForFinished();
    std::printf("per 720p frame: decode %.1f ms, renderFrame %.1f ms (incl. decode), pipe to ffmpeg %.1f ms\n", dec, ren, pipe);

    // real export: 3 clips x 2 s at 1280x720 through exportTimeline
    Timeline ex;
    ex.width = out.width(); ex.height = out.height();
    for (int i = 0; i < 3; ++i) {
        Clip c = Clip::media(ClipKind::Video, orig[i], VideoReader(orig[i]).duration(), i * 2.0, 0);
        c.out = 2;
        ex.clips.push_back(c);
    }
    ExportSettings es; es.path = dataDir() + "/tmp/pipeline_export.mp4"; es.width = out.width(); es.height = out.height();
    std::atomic<bool> noCancel{false};
    t.start();
    const QString exErr = exportTimeline(ex, es, [](double) {}, noCancel);
    const double wall = t.elapsed() / 1000.0;
    QFile::remove(es.path);
    if (!exErr.isEmpty()) std::printf("export error: %s\n", qPrintable(exErr));
    std::printf("export 1280x720: %.2f s wall per %.1f s output = %.2f s/s\n", wall, ex.duration(), wall / ex.duration());

    VideoReader r(orig[0]);
    bool endOk = !r.frameAt(r.duration() + 5, {320, 180}, true).isNull();   // returns the last frame
    std::printf("seek past end: %s\n", endOk ? "last frame" : "FAIL");
    bool ok = a > 0 && b > 0 && endOk && exErr.isEmpty();
    std::puts(ok ? "pipeline_test OK" : "pipeline_test FAIL");
    return ok ? 0 : 1;
}
