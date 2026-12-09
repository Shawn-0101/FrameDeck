#pragma once
#include "model.h"
#include <QHash>
#include <QImage>
#include <QObject>
#include <QElapsedTimer>
#include <QStringList>
#include <QThreadPool>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <vector>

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
    double proxySecondsLeft() const;              // -1 while the speed is unknown
    void setFocus(const QStringList& paths);      // these proxies run first, in this order (GUI thread)

signals:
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
    void update(int idx, ProxyState s, double p, const QString& file = {});   // GUI thread

    std::vector<Media> items;                     // GUI thread only
    QHash<QString, int> byPath;
    QThreadPool thumbPool, wavePool;
    std::vector<QThread*> workers;                // [0] GPU queue, [1] CPU queue
    std::atomic<bool> cancel{false};
    QString cacheDir;
    int proxiesMade = 0, proxiesWanted = 0, active = 0;
    QElapsedTimer batchClock;                     // restarts when a batch of proxies starts from idle
    double batchDoneSec = 0;                      // source seconds of finished jobs in this batch
    std::mutex mx;                                // guards pending and rank
    std::condition_variable cv;
    std::vector<Job> pending;                     // import order
    QHash<QString, int> rank;                     // focus order
};
