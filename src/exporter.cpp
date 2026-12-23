#include "exporter.h"
#include "audio.h"
#include "compositor.h"
#include "library.h"
#include "media.h"
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <vector>
#include <emmintrin.h>

namespace {

// BT.709 limited range, for the pixels (toNv12) and the tags in the file.
const QStringList kColorTags{"-color_range", "tv", "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709"};

// Weights of B, G, R for BT.709 limited range, times 2^15, and the offset with rounding.
struct YuvRow { short b, g, r; int add; };
constexpr YuvRow kY{2032, 20127, 5983, (16 << 15) + (1 << 14)}, kU{14392, -11094, -3298, (128 << 15) + (1 << 14)},
                 kV{-1320, -13072, 14392, (128 << 15) + (1 << 14)};

uchar toYuv(QRgb p, const YuvRow& k) { return uchar((qBlue(p) * k.b + qGreen(p) * k.g + qRed(p) * k.r + k.add) >> 15); }

// The same for 4 pixels, as 32-bit numbers.
__m128i toYuv4(__m128i px, const YuvRow& k) {
    const __m128i w = _mm_set_epi16(0, k.r, k.g, k.b, 0, k.r, k.g, k.b), zero = _mm_setzero_si128();
    const __m128 lo = _mm_castsi128_ps(_mm_madd_epi16(_mm_unpacklo_epi8(px, zero), w));
    const __m128 hi = _mm_castsi128_ps(_mm_madd_epi16(_mm_unpackhi_epi8(px, zero), w));
    const __m128i bg = _mm_castps_si128(_mm_shuffle_ps(lo, hi, _MM_SHUFFLE(2, 0, 2, 0)));
    const __m128i r = _mm_castps_si128(_mm_shuffle_ps(lo, hi, _MM_SHUFFLE(3, 1, 3, 1)));
    return _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(bg, r), _mm_set1_epi32(k.add)), 15);
}

// Tightly packed NV12, as ffmpeg's rawvideo input reads it (less than half the bytes of BGRA).
QByteArray toNv12(const QImage& img) {
    const int w = img.width(), h = img.height(), cw = (w + 1) / 2;
    QByteArray out(qsizetype(w) * h + qsizetype(cw) * 2 * ((h + 1) / 2), Qt::Uninitialized);
    uchar* y = reinterpret_cast<uchar*>(out.data());
    uchar* uv = y + qsizetype(w) * h;
    const auto load = [](const QRgb* p) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); };
    for (int row = 0; row < h; ++row, y += w) {
        const QRgb* p = reinterpret_cast<const QRgb*>(img.constScanLine(row));
        int x = 0;
        for (; x + 8 <= w; x += 8) {
            const __m128i v = _mm_packs_epi32(toYuv4(load(p + x), kY), toYuv4(load(p + x + 4), kY));
            _mm_storel_epi64(reinterpret_cast<__m128i*>(y + x), _mm_packus_epi16(v, v));
        }
        for (; x < w; ++x) y[x] = toYuv(p[x], kY);
    }
    for (int row = 0; row < h; row += 2, uv += 2 * cw) {   // colour: the average of 2 x 2 pixels
        const QRgb* a = reinterpret_cast<const QRgb*>(img.constScanLine(row));
        const QRgb* b = reinterpret_cast<const QRgb*>(img.constScanLine(std::min(row + 1, h - 1)));
        int x = 0;
        for (; x + 8 <= w; x += 8) {
            const __m128 l = _mm_castsi128_ps(_mm_avg_epu8(load(a + x), load(b + x)));
            const __m128 r = _mm_castsi128_ps(_mm_avg_epu8(load(a + x + 4), load(b + x + 4)));
            const __m128i px = _mm_avg_epu8(_mm_castps_si128(_mm_shuffle_ps(l, r, _MM_SHUFFLE(2, 0, 2, 0))),
                                            _mm_castps_si128(_mm_shuffle_ps(l, r, _MM_SHUFFLE(3, 1, 3, 1))));
            const __m128i u = toYuv4(px, kU), v = toYuv4(px, kV);
            const __m128i mix = _mm_packs_epi32(_mm_unpacklo_epi32(u, v), _mm_unpackhi_epi32(u, v));
            _mm_storel_epi64(reinterpret_cast<__m128i*>(uv + x), _mm_packus_epi16(mix, mix));
        }
        for (; x < w; x += 2) {
            const int x1 = std::min(x + 1, w - 1);
            const auto avg = [&](int shift) { return ((a[x] >> shift & 255) + (a[x1] >> shift & 255) + (b[x] >> shift & 255) + (b[x1] >> shift & 255) + 2) / 4; };
            const QRgb px = qRgb(avg(16), avg(8), avg(0));
            uv[x] = toYuv(px, kU);
            uv[x + 1] = toYuv(px, kV);
        }
    }
    return out;
}

// True when most of the film is one plain clip at a time whose keyframes are further apart than `cycle` seconds of film:
// then every render thread would have to decode all of it, and one alone is faster.
bool decodeBound(const Timeline& tl, double cycle) {
    double all = 0, bound = 0;
    QHash<QString, double> interval;
    for (const Clip& c : tl.clips) {
        if (!c.enabled || !c.visual() || tl.tracks[c.track].hidden) continue;
        all += c.length();
        if (c.kind != ClipKind::Video || c.still || c.reversed || !c.fx.isIdentity() || c.fill == Fill::Blur) continue;
        if (!interval.contains(c.path)) interval[c.path] = VideoReader(c.path).keyInterval();
        const double gap = std::min(interval[c.path], c.out - c.in);   // what a thread decodes in vain at most
        if (gap >= 4 && gap > cycle * (c.out - c.in) / std::max(1e-6, c.length())) bound += c.length();
    }
    return bound > 0.6 * all && all < 1.3 * tl.duration();   // hardly any layers
}

// One try with one encoder. `written` counts the frames that ffmpeg took. Returns "" or the error text; then no file is left.
QString encodeVideo(const Timeline& tl, const ExportSettings& s, const QString& wav, int frames, const QString& encoder, int& written,
                    const std::function<void(double)>& progress, const std::atomic<bool>& cancel, QStringList* damaged) {
    const bool gpu = encoder != "libopenh264";
    const QStringList a = QStringList{"-loglevel", "error", "-nostats", "-f", "rawvideo", "-pix_fmt", "nv12"} + kColorTags
        + QStringList{"-s", QString("%1x%2").arg(s.width).arg(s.height), "-r", QString::number(s.fps), "-i", "-",
                      "-i", wav, "-c:v", encoder, "-b:v", QString("%1k").arg(s.videoKbps),
                      "-pix_fmt", gpu ? "nv12" : "yuv420p"} + kColorTags
        + (gpu ? QStringList{"-vf", "copy"} : QStringList{})   // without a copy, h264_qsv fails after some 300 frames of 720p, 1440p or 4K
        + QStringList{"-c:a", "aac", "-b:a", "192k", "-movflags", "+faststart", "-y", s.path};

    QProcess ff;
    ff.setStandardOutputFile(QProcess::nullDevice());
    ff.start(ffmpegPath(), a);
    if (!ff.waitForStarted(10000)) return "Cannot start ffmpeg: " + ffmpegPath();

    auto stop = [&](const QString& msg) {
        ff.kill();
        ff.waitForFinished(5000);
        const QString tail = QString::fromLocal8Bit(ff.readAllStandardError()).right(800).trimmed();
        QFile::remove(s.path);
        return tail.isEmpty() ? msg : msg + ": " + tail;
    };
    auto cancelled = [&]() { stop(""); return QString("Cancelled"); };

    // Several threads render while this one feeds ffmpeg in order. Each takes a run of frames, because a
    // decoder is fast only when it goes forward. At most `window` finished frames (about 128 MB) wait here.
    const int window = int(std::clamp<qint64>((128 << 20) / (qint64(s.width) * s.height * 3 / 2), 4, 48));
    // Above 1080p the encoder is the limit and each thread needs far more memory.
    int threads = std::clamp(QThread::idealThreadCount() / 2, 1, qint64(s.width) * s.height > 2100000 ? 2 : 3);
    if (threads > 1 && decodeBound(tl, threads * std::max(1, window / (threads + 1)) / s.fps)) threads = 1;
    const int run = std::max(1, window / (threads + 1));
    std::mutex mutex;
    std::condition_variable changed;
    std::map<int, QByteArray> ready;   // by frame number
    int nextRun = 0;
    bool quit = false;
    const auto render = [&] {
        ReaderPool pool(6, true, reversedMap(tl), threads > 1 ? 2 : QThread::idealThreadCount());   // originals only, never proxies (the reversed copies are full size)
        std::unique_lock lock(mutex);
        while (!quit && nextRun < frames) {
            const int first = nextRun, last = std::min(frames, first + run);
            nextRun = last;
            for (int i = first; i < last; ++i) {
                changed.wait(lock, [&] { return quit || i < written + window; });
                if (quit) break;
                lock.unlock();
                QByteArray frame = toNv12(renderFrame(tl, i / s.fps, {s.width, s.height}, pool, true));
                lock.lock();
                ready.emplace(i, std::move(frame));
                changed.notify_all();
            }
        }
        if (damaged) for (const QString& key : pool.unreadable())
            if (const QString f = key.section('|', 0, 0); !damaged->contains(f)) damaged->append(f);   // a reversed copy counts for its source;   // under the lock
    };
    std::vector<std::unique_ptr<QThread>> renderers;
    const auto join = qScopeGuard([&] {
        { std::lock_guard lock(mutex); quit = true; }
        changed.notify_all();
        for (auto& t : renderers) t->wait();
    });
    for (int k = 0; k < threads; ++k) {
        renderers.emplace_back(QThread::create(render));
        renderers.back()->start();   // same priority as this thread
    }

    for (int i = 0; i < frames; ++i) {
        QByteArray frame;
        {
            std::unique_lock lock(mutex);
            while (!cancel && !changed.wait_for(lock, std::chrono::milliseconds(100), [&] { return ready.count(i) > 0; })) {}
            if (auto item = ready.extract(i)) frame = std::move(item.mapped());
            written = i + 1;
        }
        if (cancel) return cancelled();
        changed.notify_all();
        if (ff.write(frame) < 0) return stop("Cannot write to ffmpeg");
        while (ff.bytesToWrite() > 0) {
            ff.waitForBytesWritten(1000);
            if (ff.state() != QProcess::Running) return stop("ffmpeg stopped");
            if (cancel) return cancelled();
        }
        if (ff.state() != QProcess::Running) return stop("ffmpeg stopped");
        progress((i + 1.0) / frames);
    }

    ff.closeWriteChannel();
    while (!ff.waitForFinished(200))
        if (cancel) return cancelled();
    if (ff.exitStatus() != QProcess::NormalExit || ff.exitCode() != 0) return stop("ffmpeg failed");
    return {};
}

// Runs ffmpeg to its end. Returns "" or the error text; a failed or cancelled run leaves no file at `out`.
QString runFfmpeg(const QStringList& args, const QString& out, const std::atomic<bool>& cancel) {
    QProcess ff;
    ff.setStandardOutputFile(QProcess::nullDevice());
    ff.start(ffmpegPath(), QStringList{"-loglevel", "error", "-nostats", "-nostdin", "-y"} + args + QStringList{out});
    if (!ff.waitForStarted(10000)) return "Cannot start ffmpeg: " + ffmpegPath();
    while (!ff.waitForFinished(200) && ff.state() == QProcess::Running && !cancel) {}
    if (cancel) ff.kill();
    ff.waitForFinished(5000);
    if (!cancel && ff.exitStatus() == QProcess::NormalExit && ff.exitCode() == 0) return {};
    QFile::remove(out);
    return cancel ? "Cancelled" : "ffmpeg failed: " + QString::fromLocal8Bit(ff.readAllStandardError()).right(800).trimmed();
}

QString encodeWithBest(const Timeline& tl, const ExportSettings& s, const QString& wav, int frames,
                       const std::function<void(double)>& progress, const std::atomic<bool>& cancel, QStringList* damaged) {
    // Graphics card first. A driver can also fail in the middle of a film: then software starts again from the beginning.
    static std::atomic<int> works{0};   // the encoder that made the last export
    const QStringList encoders{"h264_nvenc", "h264_qsv", "h264_amf", "libopenh264"};
    const int software = int(encoders.size()) - 1;
    for (int i = works;;) {
        int written = 0;
        const QString err = encodeVideo(tl, s, wav, frames, encoders[i], written, progress, cancel, damaged);
        if (err.isEmpty() && i < software) works = i;
        if (err.isEmpty() || cancel || i == software) return err;
        i = written > 60 ? software : i + 1;
    }
}

}  // namespace

QString exportTimeline(const Timeline& tl, const ExportSettings& s,
                       const std::function<void(double)>& progress, const std::atomic<bool>& cancel, QStringList* damaged) {
    QStringList missing;
    bool overwrites = false;
    visitClips(tl, [&](const Clip& c) {
        // QFileInfo == says two missing files are equal, so compare only real files
        if (!c.path.isEmpty() && QFileInfo::exists(s.path) && QFileInfo(c.path) == QFileInfo(s.path))
            overwrites = true;
    });
    visitClips(tl, [&](const Clip& c) {
        for (const QString& p : {c.path, c.fx.lut})
            if (!p.isEmpty() && !QFileInfo(p).isFile() && !missing.contains(p)) missing << p;
    }, true);
    if (overwrites) return "Refusing to overwrite a source clip: " + s.path;
    if (!missing.isEmpty()) return "These source files were not found:\n" + missing.join('\n');
    const double dur = tl.duration();
    const int frames = int(std::ceil(dur * s.fps - 1e-6));
    if (frames <= 0) return "The timeline is empty";

    const QString type = QFileInfo(s.path).suffix().toLower();
    const bool soundOnly = type == "mp3" || type == "wav";

    // Reversed clips need their reversed copy (the library may have made it already): make what is missing.
    QString failed;
    visitClips(tl, [&](const Clip& c) {
        QString err;
        if (failed.isEmpty() && c.reversed && !c.still && !c.path.isEmpty() && !makeReversed(c, {}, cancel, [](double) {}, &err))
            failed = cancel ? "Cancelled" : "Cannot reverse " + QFileInfo(c.path).fileName() + ": " + err;
    }, true);
    if (!failed.isEmpty()) return failed;

    QTemporaryDir tmp;
    if (!tmp.isValid()) return "Cannot create a temporary folder";
    const QString wav = tmp.filePath("mix.wav");
    QString audioErr;
    const bool ok = renderAudioWav(tl, 0, dur, wav, cancel, &audioErr);   // silence when nothing plays
    if (cancel) return "Cancelled";
    if (!ok) return "Audio export failed: " + audioErr;

    if (soundOnly) {
        progress(0.5);
        return runFfmpeg(QStringList{"-i", wav} + (type == "mp3" ? QStringList{"-c:a", "libmp3lame", "-b:a", "256k"} : QStringList{"-c:a", "copy"}),
                         s.path, cancel);
    }
    if (type != "gif") return encodeWithBest(tl, s, wav, frames, progress, cancel, damaged);

    // GIF: a good video first, then the best 256 colours of the whole film, then the picture with those colours.
    ExportSettings v = s;
    v.path = tmp.filePath("video.mp4");
    v.videoKbps = std::max(v.videoKbps, 20000);
    const QString colors = tmp.filePath("colors.png");
    QString err = encodeWithBest(tl, v, wav, frames, [&](double p) { progress(p * 0.7); }, cancel, damaged);
    if (err.isEmpty()) err = runFfmpeg({"-i", v.path, "-vf", "palettegen=stats_mode=diff"}, colors, cancel);
    if (err.isEmpty()) {
        progress(0.85);
        err = runFfmpeg({"-i", v.path, "-i", colors, "-lavfi", "paletteuse=dither=bayer:bayer_scale=4:diff_mode=rectangle"}, s.path, cancel);
    }
    return err;
}
