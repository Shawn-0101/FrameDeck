#pragma once
#include <QCoreApplication>
#include <QDir>
#include <QImage>

struct AVFormatContext; struct AVCodecContext; struct AVFrame; struct AVPacket; struct SwsContext;

inline QString ffmpegPath() { return QCoreApplication::applicationDirPath() + "/ffmpeg.exe"; }

// Data folder (FD_DATA_DIR from CMake, default: the folder above the sources): cache/, tmp/, deps/, testmedia/.
// An empty FD_DATA_DIR (portable package) puts it in "data" next to the exe.
inline QString dataDir() {
    return sizeof(FD_DATA_DIR) > 1 ? QStringLiteral(FD_DATA_DIR) : QCoreApplication::applicationDirPath() + "/data";
}

// Temp files of this process and its ffmpeg children go to dataDir()/tmp, not the system drive.
inline void useDataTemp() {
    const QByteArray t = QDir::toNativeSeparators(dataDir() + "/tmp").toUtf8();
    QDir().mkpath(dataDir() + "/tmp");
    qputenv("TMP", t);
    qputenv("TEMP", t);
}

class QProcess;

// Puts the calling thread in Windows background mode (lower CPU, disk and memory priority) until it goes out of scope.
// For the library's worker threads: proxies, thumbnails, waveforms, reversed copies.
struct BackgroundScope {
    BackgroundScope();
    ~BackgroundScope();
    BackgroundScope(const BackgroundScope&) = delete;
    BackgroundScope& operator=(const BackgroundScope&) = delete;
private:
    bool on = false;
};

// Starts `program` below normal priority and, where Windows has it (10 1709 and later), as EcoQoS (power throttled,
// efficient cores on Windows 11). Same as p.start(), then waits for the start: false when the process did not start.
bool startBackgroundProcess(QProcess& p, const QString& program, const QStringList& args);

// Decodes video frames from one file with FFmpeg. Use from one thread only.
class VideoReader {
public:
    // gpu=true: decode on the GPU (D3D11VA) for heavy streams (not H.264, taller than 1080 px), else software.
    // threads: decoder threads, 0 = as many as useful. Each one holds frames, so many readers at once should use few.
    explicit VideoReader(const QString& path, bool gpu = false, int threads = 0);
    ~VideoReader();
    VideoReader(const VideoReader&) = delete;
    VideoReader& operator=(const VideoReader&) = delete;

    bool ok() const { return vs >= 0; }
    bool hasAudio() const { return audio; }
    double duration() const { return dur; }
    QString codec() const { return codecName; }
    int height() const { return h; }
    double position() const { return lastPts; }      // time of the last decoded frame, -1 = none
    double frameLength() const { return lastLen; }   // how long that frame is shown
    double keyInterval() const;                      // average seconds between keyframes, 0 = unknown
    // exact=false: show the nearest keyframe (fast scrub). exact=true: decode up to t.
    QImage frameAt(double t, QSize box, bool exact);
    // Playback of heavy originals: skip the deblocking filter and non-reference frames
    // (softer picture, about half the frames, roughly 2x faster). Never used for export.
    void setFast(bool on);

private:
    bool decodeOne();
    QImage toImage(QSize box);

    AVFormatContext* fmt = nullptr;
    AVCodecContext* dec = nullptr;
    AVFrame* frm = nullptr;
    AVFrame* cpuFrm = nullptr;   // GPU frames are copied here before scaling
    AVPacket* pkt = nullptr;
    SwsContext* sws = nullptr;
    int vs = -1, h = 0;
    bool audio = false;
    QString codecName;
    double dur = 0, tb = 0, t0 = 0, frameDur = 1.0 / 30, lastPts = -1, lastLen = 0;
};
