#include "exporter.h"
#include "audio.h"
#include "compositor.h"
#include "library.h"
#include "media.h"
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <cmath>

QString exportTimeline(const Timeline& tl, const ExportSettings& s,
                       const std::function<void(double)>& progress, const std::atomic<bool>& cancel) {
    QStringList missing;
    for (const Clip& c : tl.clips) {
        // QFileInfo == says two missing files are equal, so compare only real files
        if (!c.path.isEmpty() && QFileInfo::exists(s.path) && QFileInfo(c.path) == QFileInfo(s.path))
            return "Refusing to overwrite a source clip: " + c.path;
        for (const QString& p : {c.path, c.fx.lut})
            if (!p.isEmpty() && !QFileInfo(p).isFile() && !missing.contains(p)) missing << p;
    }
    if (!missing.isEmpty()) return "These source files were not found:\n" + missing.join('\n');
    const double dur = tl.duration();
    const int frames = int(std::ceil(dur * s.fps));
    if (frames <= 0) return "The timeline is empty";

    // Reversed clips need their reversed copy (the library may have made it already): make what is missing.
    for (const Clip& c : tl.clips) {
        QString err;
        if (c.reversed && !c.still && !c.path.isEmpty() && !makeReversed(c, {}, cancel, [](double) {}, &err))
            return cancel ? "Cancelled" : "Cannot reverse " + QFileInfo(c.path).fileName() + ": " + err;
    }

    QTemporaryDir tmp;
    if (!tmp.isValid()) return "Cannot create a temporary folder";
    const QString wav = tmp.filePath("mix.wav");
    QString audioErr;
    const bool ok = renderAudioWav(tl, 0, dur, wav, cancel, &audioErr);   // silence when nothing plays
    if (cancel) return "Cancelled";
    if (!ok) return "Audio export failed: " + audioErr;

    const QStringList a{"-loglevel", "error", "-nostats", "-f", "rawvideo", "-pix_fmt", "bgra",
                        "-s", QString("%1x%2").arg(s.width).arg(s.height), "-r", QString::number(s.fps), "-i", "-",
                        "-i", wav, "-c:v", "libopenh264", "-b:v", QString("%1k").arg(s.videoKbps), "-pix_fmt", "yuv420p",
                        "-c:a", "aac", "-b:a", "192k", "-movflags", "+faststart", "-y", s.path};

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

    ReaderPool pool(6, true, reversedMap(tl));   // originals only, never proxies (the reversed copies are full size)
    for (int i = 0; i < frames; ++i) {
        if (cancel) return cancelled();
        const QImage img = renderFrame(tl, i / s.fps, {s.width, s.height}, pool, true);
        // Format_RGB32 is B,G,R,A in memory = ffmpeg "bgra".
        if (ff.write(reinterpret_cast<const char*>(img.constBits()), img.sizeInBytes()) < 0)
            return stop("Cannot write to ffmpeg");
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
