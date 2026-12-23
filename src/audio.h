#pragma once
#include "model.h"
#include <QAudioFormat>
#include <QObject>
#include <atomic>
#include <memory>
#include <utility>

// All audio is 48 kHz, stereo, interleaved float (L R L R ...), range -1..1.
constexpr int kAudioRate = 48000;

struct AVFormatContext; struct AVCodecContext; struct AVFrame; struct AVPacket; struct SwrContext;

// Decodes the audio of one file. Use from one thread only.
class AudioReader {
public:
    explicit AudioReader(const QString& path);
    ~AudioReader();
    AudioReader(const AudioReader&) = delete;
    AudioReader& operator=(const AudioReader&) = delete;
    bool ok() const;                 // false: no audio stream (read() then gives silence)
    double duration() const;
    // Writes `frames` stereo frames from source time t. Sequential reads (t = end of the last read)
    // must not seek. Past the end or on error: silence. Returns frames that came from the file.
    int read(double t, float* out, int frames);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Mixes a timeline: every Video clip's own audio plus Audio clips.
// Applies clip volume, mute, fadeIn/fadeOut, speed (pitch follows speed), track mute.
// Keeps readers open between calls (sequential mixing is cheap). Use from one thread only.
class AudioMixer {
public:
    AudioMixer();
    ~AudioMixer();
    void setTimeline(std::shared_ptr<const Timeline> tl);
    void mix(double t, float* out, int frames);   // fills `frames` stereo frames for [t, t + frames/kAudioRate)
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Live playback on the default output device. Decoding and mixing run on a background thread,
// never on the GUI thread.
class AudioPlayer : public QObject {
    Q_OBJECT
public:
    explicit AudioPlayer(QObject* parent = nullptr);
    ~AudioPlayer() override;
    void setTimeline(std::shared_ptr<const Timeline> tl);   // may be called while playing
    // rate: 1 = normal, 2 = twice as fast (and higher), -1 = backwards. position() moves at that rate.
    void play(double t, double rate = 1);
    void stop();
    bool playing() const;
    std::pair<float, float> takePeaks();   // highest samples (left, right) handed to the device since the last call
    double position() const;   // timeline time of the sample being heard now (the playback clock)
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// `frames` stereo frames of the timeline played from t at `rate`; negative = backwards from t. Fast rates average, so nothing whistles.
void mixAtRate(AudioMixer& mixer, double t, double rate, float* out, int frames);

// Converts 48 kHz stereo float input to a device format (rate, channels, sample type) by linear
// resampling, for devices that refuse 48 kHz float. `frac` carries the fractional input position
// between calls. Returns the input frames consumed. Output past the input is silence.
size_t convertToDevice(const float* in, size_t inFrames, double& frac, const QAudioFormat& f, char* out, size_t outFrames);

// Renders [t0, t1) of the mix to a 16-bit 48 kHz stereo WAV file (for export).
bool renderAudioWav(const Timeline& tl, double t0, double t1, const QString& wavPath,
                    const std::atomic<bool>& cancel, QString* error);
