#pragma once
#include "model.h"
#include <QCache>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QElapsedTimer>
#include <QStringList>
#include <QThreadPool>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

// Hover-scrub / filmstrip frames: kScrubFrames small frames per video, evenly spread over its length (frame i is
// the one at dur * (i + 0.5) / kScrubFrames), kept as one strip image of kScrubFrames * kScrubW by kScrubH pixels.
constexpr int kScrubFrames = 12;
constexpr int kScrubW = 160, kScrubH = 90;

enum class ProxyState { None, Waiting, Running, Ready, Failed };

// The one list of supported file extensions (lower case, no dot).
struct MediaExts { QStringList video, image, audio; };
inline const MediaExts& mediaExts() {
    static const MediaExts e{{"mp4", "mov", "mkv", "avi", "webm", "m4v", "mts"},
                             {"png", "jpg", "jpeg", "bmp", "webp"},
                             {"mp3", "wav", "m4a", "aac", "flac", "ogg"}};
    return e;
}

// Video, Image or Audio by file extension; nullopt for anything else.
std::optional<ClipKind> mediaKindOf(const QString& path);

// File dialog filter for the import dialog, built from mediaExts().
QString mediaFilter();
// Looks for moved files by name in a folder and its subfolders: old path -> new path. When several files have that name,
// the one whose folders match the old path best is taken.
QHash<QString, QString> findMoved(const QStringList& missing, const QString& folder);

// Reversed copy of the clip's source range [in, out]: cache/reversed/<key>.mkv (MJPEG all-intra + PCM, source size).
// cacheDir empty = dataDir()/cache.
QString reversedPath(const Clip& c, const QString& cacheDir = {});
// Makes that file with ffmpeg.exe at low priority, in segments of at most 10 s so memory stays bounded.
// Blocks; progress gets 0..1. Returns true at once when the file exists, and waits when another thread is making it.
bool makeReversed(const Clip& c, const QString& cacheDir, const std::atomic<bool>& cancel,
                  const std::function<void(double)>& progress, QString* error);
// reverseKey() -> file, for the reversed clips of tl whose file exists (the ReaderPool path map).
QHash<QString, QString> reversedMap(const Timeline& tl);

enum class ReverseState { None, Pending, Ready, Failed };

struct Media {
    QString path;
    ClipKind kind = ClipKind::Video;
    QString proxy;          // 360p all-intra MJPEG copy, empty until made (or not needed)
    QString codec;
    double dur = 0;
    int height = 0;
    bool hasAudio = false;
    bool probed = false;    // thumbnail job finished (ready or failed)
    bool ready = false;     // readable file (video and audio: with a length)
    QImage thumb;           // null for audio
    std::vector<float> peaks;   // 100 per second of source, mono max-abs 0..1; empty until waveReady
    
    ProxyState proxyState = ProxyState::None;
    double proxyProgress = 0;   // 0..1 while Running
};

// Imported files. Thumbnails, length and proxies are made in background threads
// and kept in a disk cache, so a second import of the same file is instant.
// Proxies only for sources taller than 540p, made at 360p: HEVC in a GPU-decode queue, the rest in a CPU queue,
// so the two run in parallel.
class MediaLibrary : public QObject {
    Q_OBJECT
public:
    explicit MediaLibrary(QString cacheFolder = {}, QObject* parent = nullptr);   // default: dataDir()/cache
    ~MediaLibrary() override;

    int add(const QString& path);                 // returns index (existing one if already added)
    int count() const { return int(items.size()); }
    const Media& at(int i) const { return items[i]; }
    int indexOf(const QString& path) const { return byPath.value(path, -1); }
    QString playPath(const QString& path) const;  // proxy when ready, else original
    int proxiesDone() const { return proxiesMade; }
    int proxiesNeeded() const { return proxiesWanted; }
    void setMakeProxies(bool on);                 // off: no new ones start; on: also for the files that are open
    // Deletes the cache files that belong to no open file; `keep` = reversed copies in use. Returns the bytes freed.
    qint64 deleteUnused(const QStringList& keep);
    double proxySecondsLeft() const;              // -1 while the speed is unknown
    void setFocus(const QStringList& paths);      // these proxies run first, in this order (GUI thread)

    // Reversed clips: reverse() starts the background job once per range (GUI thread; no-op for other clips).
    // Until it is Ready the preview plays the clip forward.
    void reverse(const Clip& c);
    ReverseState reverseState(const Clip& c) const { return revState.value(c.reverseKey(), ReverseState::None); }
    QString reversedFile(const Clip& c) const { return reversedPath(c, cacheDir); }
    struct ReverseStatus { int total = 0, done = 0; double progress = 0; };   // progress: finished jobs count 1 each
    ReverseStatus reverseStatus() const;

    // Scrub frames of a ready video: requestScrub() makes the strip once per file in one low-priority background
    // thread (from the proxy, else the original) and keeps it as a PNG under cache/scrub; scrubReady follows.
    void requestScrub(const QString& path);       // GUI thread
    QImage scrubStrip(const QString& path) const { const QImage* s = strips.object(path); return s ? *s : QImage(); }   // null until made

signals:
    void scrubReady(const QString& path);
    void reverseProgress();                       // state or progress changed (also Failed)
    void reverseReady();
    void mediaReady(int index);
    void waveReady(int index);
    void proxyReady(int index);
    void proxyProgress(int index);                // state or progress changed (also Failed)

private:
    struct Job { int idx; QString path, proxyFile; double dur; bool gpu; };
    void startProxy(int idx);
    void startWave(int idx);
    void worker(bool gpu);
    void runJob(const Job& j);
    static QImage buildScrub(const QString& source, double dur, const QString& file, const std::atomic<bool>& cancel);
    void update(int idx, ProxyState s, double p, const QString& file = {});   // GUI thread

    std::vector<Media> items;                     // GUI thread only
    QHash<QString, int> byPath;
    QThreadPool thumbPool, wavePool, revPool, scrubPool;
    std::vector<QThread*> workers;                // [0] GPU queue, [1] CPU queue
    std::atomic<bool> cancel{false};
    QString cacheDir;
    bool makeProxies = true;
    int proxiesMade = 0, proxiesWanted = 0, active = 0;
    QElapsedTimer batchClock;                     // restarts when a batch of proxies starts from idle
    double batchDoneSec = 0;                      // source seconds of finished jobs in this batch
    std::mutex mx;                                // guards pending and rank
    std::condition_variable cv;
    std::vector<Job> pending;                     // import order
    QHash<QString, int> rank;                     // focus order
    QHash<QString, ReverseState> revState;        // by Clip::reverseKey(), GUI thread
    QCache<QString, QImage> strips{48 * 1024};    // GUI thread only; cost in KB (about 70 strips); evicted ones reload from disk
    QSet<QString> scrubFailed;     // files whose strip could not be built
    QSet<QString> scrubBusy;
    QHash<QString, double> revProg;               // progress 0..1 of each job started this session
};
