#include "media.h"
#include "../src/audio.h"
#include <QElapsedTimer>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <cmath>
#include <cstdio>
#include <cstring>

#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define NEAR(a, b, tol) do { double a_ = (a), b_ = (b); if (std::fabs(a_ - b_) > (tol)) { \
    std::printf("FAIL line %d: %s = %g, expected %g +- %g\n", __LINE__, #a, a_, b_, double(tol)); return 1; } } while (0)

constexpr int N = 48000;

static double rms(const std::vector<float>& v, int f0, int f1) {
    double s = 0;
    for (int i = f0 * 2; i < f1 * 2; ++i) s += double(v[i]) * v[i];
    return std::sqrt(s / ((f1 - f0) * 2));
}
static double peak(const std::vector<float>& v, int f0, int f1) {
    double p = 0;
    for (int i = f0 * 2; i < f1 * 2; ++i) p = std::max(p, double(std::fabs(v[i])));
    return p;
}
static int crossings(const std::vector<float>& v, int f0, int f1) {
    int n = 0;
    for (int i = f0 + 1; i < f1; ++i) n += (v[i * 2] < 0) != (v[(i - 1) * 2] < 0);
    return n;
}

static std::shared_ptr<Timeline> tlWith(std::initializer_list<Clip> clips) {
    auto tl = std::make_shared<Timeline>();
    tl->clips = clips;
    return tl;
}

int main(int argc, char** argv) {
    useDataTemp();
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    CHECK(dir.isValid());
    QString ff = dataDir() + "/deps/ffmpeg-8.1/bin/ffmpeg.exe";
    QString mp4 = dir.filePath("tone.mp4"), wav = dir.filePath("tone.wav"), novid = dir.filePath("video_only.mp4");
    auto run = [&](QStringList a) { return QProcess::execute(ff, QStringList{"-v", "error", "-y"} + a) == 0; };
    // amplitude 0.5 sines
    CHECK(run({"-f", "lavfi", "-i", "aevalsrc=0.5*sin(2*PI*440*t):s=44100:d=3", "-f", "lavfi", "-i", "color=c=black:s=64x64:r=10:d=3",
               "-c:v", "mpeg4", "-c:a", "aac", "-b:a", "192k", "-shortest", mp4}));
    CHECK(run({"-f", "lavfi", "-i", "aevalsrc=0.5*sin(2*PI*1000*t):s=48000:d=2", "-c:a", "pcm_s16le", wav}));
    CHECK(run({"-f", "lavfi", "-i", "color=c=black:s=64x64:r=10:d=1", "-c:v", "mpeg4", novid}));
    const double A = 0.5 * std::sqrt(0.5);   // RMS of the test sines

    // ---- AudioReader
    {
        AudioReader r(mp4);
        CHECK(r.ok());
        NEAR(r.duration(), 3.0, 0.1);
        std::vector<float> big(48000 * 2), seq(48000 * 2);
        CHECK(r.read(0.5, big.data(), 48000) == 48000);
        NEAR(rms(big, 0, 48000), A, 0.02);

        AudioReader r2(mp4);
        for (int i = 0; i < 48; ++i) r2.read(0.5 + i * 1000.0 / kAudioRate, seq.data() + i * 2000, 1000);
        CHECK(big == seq);
        std::vector<float> back(2000);
        r2.read(0.5, back.data(), 1000);                     // seek back works
        double dmax = 0;                                     // codec / resampler warm-up after a seek: close, not bit-exact
        for (int i = 0; i < 2000; ++i) dmax = std::max(dmax, double(std::fabs(back[i] - big[i])));
        NEAR(dmax, 0, 0.02);

        std::vector<float> tail(48000 * 2, 1.f);
        int got = r.read(2.5, tail.data(), 48000);           // 0.5 s of file, rest silence
        CHECK(got > 20000 && got < 28000);
        CHECK(peak(tail, 28000, 48000) == 0);
        CHECK(r.read(10.0, tail.data(), 1000) == 0 && peak(tail, 0, 1000) == 0);

        AudioReader w(wav);
        CHECK(w.ok());
        NEAR(w.duration(), 2.0, 0.05);

        AudioReader n(novid);
        CHECK(!n.ok());
        std::vector<float> sil(2000, 1.f);
        CHECK(n.read(0, sil.data(), 1000) == 0 && peak(sil, 0, 1000) == 0);
    }

    // ---- AudioMixer
    std::vector<float> o(size_t(N) * 2);
    auto mixAt = [&](std::shared_ptr<Timeline> tl, double t, int frames = N) {
        AudioMixer m; m.setTimeline(tl); o.assign(size_t(frames) * 2, 0.f); m.mix(t, o.data(), frames);
    };
    Clip w = Clip::media(ClipKind::Audio, wav, 2, 0, 3);
    Clip v = Clip::media(ClipKind::Video, mp4, 3, 0, 0);

    mixAt(tlWith({w}), 0);
    NEAR(rms(o, 0, N), A, 0.02);
    mixAt(tlWith({v}), 0.5);                                  // video clip's own audio
    NEAR(rms(o, 0, N), A, 0.02);

    Clip half = w; half.volume = 0.5;
    mixAt(tlWith({half}), 0);
    NEAR(rms(o, 0, N), A / 2, 0.01);

    Clip mu = w; mu.muted = true;
    mixAt(tlWith({mu}), 0);
    CHECK(peak(o, 0, N) == 0);
    auto tm = tlWith({w}); tm->tracks[3].muted = true;
    mixAt(tm, 0);
    CHECK(peak(o, 0, N) == 0);

    Clip fi = w; fi.fadeIn = 1;
    mixAt(tlWith({fi}), 0);
    CHECK(peak(o, 0, 10) < 0.01);
    CHECK(rms(o, 0, 4800) < 0.2 * A);
    NEAR(rms(o, 43200, 48000), A, 0.05);

    Clip fo = w; fo.fadeOut = 1;
    mixAt(tlWith({fo}), 1.0);                                  // last second fades to 0
    CHECK(peak(o, N - 10, N) < 0.01);

    {   // volume keys 1 -> 0 over the 2 s clip: the mix gets quieter, and each window ramps smoothly
        Clip kv = w;
        Keyframe a, b;
        a.volume = 1; a.ease1 = kKeyEases[0].ease1; a.ease2 = kKeyEases[0].ease2;
        b.t = 2; b.volume = 0;
        kv.keys = {a, b};
        mixAt(tlWith({kv}), 0, 24000);                         // 0..0.5 s: gain 1 -> 0.75
        const double early = rms(o, 0, 24000);
        CHECK(early > 0.8 * A && early < A);
        mixAt(tlWith({kv}), 1.5, 24000);                       // 1.5..2 s: gain 0.25 -> 0
        const double late = rms(o, 0, 24000);
        CHECK(late < 0.2 * A && late > 0);
        mixAt(tlWith({kv}), 0, N);                             // one window: the ramp inside it is linear
        NEAR(rms(o, 0, 4800), A * 0.975, 0.06 * A);            // first 0.1 s: gain about 0.975 (volume 1 -> 0.5)
        CHECK(rms(o, 0, 4800) > rms(o, 24000, 28800) && rms(o, 24000, 28800) > rms(o, 43200, 48000));
        NEAR(rms(o, 43200, 48000), A * 0.525, 0.05 * A);       // last 0.1 s: gain about 0.525
    }

    Clip w2 = w; w2.track = 4;
    mixAt(tlWith({w, w2}), 0);
    NEAR(rms(o, 0, N), 2 * A, 0.04);                          // sum (peak 1.0, no clipping)
    Clip w3 = w; w3.volume = 2; w3.track = 4;
    mixAt(tlWith({w, w3, w3}), 0);
    CHECK(peak(o, 0, N) <= 1.0);                              // clamp

    Clip fast = v; fast.speed = 2;                             // 1.5 s long, tone 880 Hz
    mixAt(tlWith({fast}), 0.25, 24000);                        // 0.5 s
    NEAR(crossings(o, 0, 24000), 880, 12);
    mixAt(tlWith({v}), 0.25, 24000);
    NEAR(crossings(o, 0, 24000), 440, 8);

    Clip late = w; late.start = 0.5;
    mixAt(tlWith({late}), 0);
    CHECK(peak(o, 0, 24000) == 0);
    NEAR(rms(o, 24500, N), A, 0.02);
    Clip early = w;                                            // ends in the middle of the window (t=2.0)
    mixAt(tlWith({early}), 1.5);
    NEAR(rms(o, 0, 24000), A, 0.02);
    CHECK(peak(o, 24000, N) == 0);

    // sequential mixing of a speed-changed clip does not glitch (compare to the clip's own tone)
    {
        AudioMixer m; m.setTimeline(tlWith({fast}));
        std::vector<float> all(48000 * 2), c(1001 * 2);
        for (int i = 0; i < 48; ++i) { m.mix(i * 1000.0 / kAudioRate, c.data(), 1000); std::memcpy(all.data() + i * 2000, c.data(), 2000 * sizeof(float)); }
        NEAR(crossings(all, 0, 48000), 1760, 30);
    }

    // ---- denoise: 1 kHz sine + white noise; the noise band (second difference: sine nearly gone) must get clearly quieter
    {
        constexpr int click = 100000;   // sample index of the click in the second file
        auto writeWav = [&](const QString& path, bool withClick) {
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly)) return false;
            const int n = 3 * 48000;
            QByteArray h(44, 0);
            auto p32 = [&](int at, uint32_t v) { std::memcpy(h.data() + at, &v, 4); };
            auto p16 = [&](int at, uint16_t v) { std::memcpy(h.data() + at, &v, 2); };
            std::memcpy(h.data(), "RIFF", 4); p32(4, 36 + n * 4); std::memcpy(h.data() + 8, "WAVEfmt ", 8);
            p32(16, 16); p16(20, 1); p16(22, 2); p32(24, 48000); p32(28, 192000); p16(32, 4); p16(34, 16);
            std::memcpy(h.data() + 36, "data", 4); p32(40, n * 4);
            f.write(h);
            std::vector<int16_t> pcm(size_t(n) * 2);
            uint32_t seed = 12345;
            for (int i = 0; i < n; ++i) {
                seed = seed * 1664525u + 1013904223u;
                const double noise = (double(seed >> 8) / double(1 << 24) - 0.5) * 0.04;   // uniform +-0.02, about -39 dBFS
                const double v = withClick ? (i == click ? 0.8 : 0) : 0.3 * std::sin(2 * M_PI * 1000 * i / 48000.0);
                pcm[size_t(i) * 2] = pcm[size_t(i) * 2 + 1] = int16_t((v + noise) * 32767);
            }
            f.write(reinterpret_cast<const char*>(pcm.data()), qint64(pcm.size()) * 2);
            return true;
        };
        const QString nwav = dir.filePath("noisy.wav"), cwav = dir.filePath("click.wav");
        CHECK(writeWav(nwav, false) && writeWav(cwav, true));
        auto render = [&](const QString& file, double dn, int chunk) {
            Clip c = Clip::media(ClipKind::Audio, file, 3, 0, 3);
            c.denoise = dn;
            AudioMixer m; m.setTimeline(tlWith({c}));
            std::vector<float> all(size_t(3 * 48000) * 2);
            for (int i = 0; i + chunk <= 3 * 48000; i += chunk) m.mix(double(i) / kAudioRate, all.data() + size_t(i) * 2, chunk);
            return all;
        };
        auto noiseBand = [](const std::vector<float>& v) {            // RMS of the second difference, 1 s .. 3 s
            double e = 0;
            for (int i = 48000 + 2; i < 3 * 48000; ++i) { const double d = v[i * 2] - 2.0 * v[(i - 1) * 2] + v[(i - 2) * 2]; e += d * d; }
            return std::sqrt(e / (2 * 48000 - 2));
        };
        const std::vector<float> off = render(nwav, 0, 1024), on = render(nwav, 1, 1024), onBig = render(nwav, 1, 12000);
        std::printf("  noise band: off %.5f, on %.5f; sine rms off %.4f, on %.4f\n", noiseBand(off), noiseBand(on),
                    rms(off, 48000, 96000), rms(on, 48000, 96000));
        CHECK(noiseBand(on) < 0.5 * noiseBand(off));
        NEAR(rms(on, 48000, 96000), rms(off, 48000, 96000), 0.3 * rms(off, 48000, 96000));      // the sine stays
        CHECK(noiseBand(onBig) < 0.5 * noiseBand(off));                                           // other chunk sizes work too
        // no time shift: a click comes out where it went in, for any chunk size
        for (int chunk : {1024, 700, 12000}) {
            const std::vector<float> v = render(cwav, 1, chunk);
            int at = 0;
            for (int i = 0; i < 3 * 48000; ++i) if (std::fabs(v[size_t(i) * 2]) > std::fabs(v[size_t(at) * 2])) at = i;
            std::printf("  click at %d (expected %d), peak %.3f, chunk %d\n", at, click, double(std::fabs(v[size_t(at) * 2])), chunk);
            CHECK(std::abs(at - click) <= 1 && std::fabs(v[size_t(at) * 2]) > 0.2);
        }
        // a seek rebuilds the filter and the stream carries on (no silence, no crash)
        Clip c1 = Clip::media(ClipKind::Audio, nwav, 3, 0, 3); c1.denoise = 0.5;
        AudioMixer m; m.setTimeline(tlWith({c1}));
        std::vector<float> a(4096 * 2), b(4096 * 2);
        m.mix(0.5, a.data(), 4096); m.mix(2.0, b.data(), 4096);
        CHECK(rms(b, 2048, 4096) > 0.1);
    }

    // ---- renderAudioWav
    {
        auto tl = tlWith({w});
        std::atomic<bool> cancel{false};
        QString err, out = dir.filePath("out.wav");
        CHECK(renderAudioWav(*tl, 0, 2, out, cancel, &err));
        QFile f(out);
        CHECK(f.open(QIODevice::ReadOnly));
        QByteArray b = f.readAll();
        CHECK(b.size() == 44 + 2 * 48000 * 4);
        auto u32 = [&](int at) { uint32_t x; std::memcpy(&x, b.constData() + at, 4); return x; };
        auto u16 = [&](int at) { uint16_t x; std::memcpy(&x, b.constData() + at, 2); return x; };
        CHECK(b.mid(0, 4) == "RIFF" && b.mid(8, 8) == "WAVEfmt " && b.mid(36, 4) == "data");
        CHECK(u32(4) == uint32_t(b.size() - 8) && u32(16) == 16 && u16(20) == 1 && u16(22) == 2);
        CHECK(u32(24) == 48000 && u32(28) == 192000 && u16(32) == 4 && u16(34) == 16 && u32(40) == 2 * 48000 * 4);
        const int16_t* s = reinterpret_cast<const int16_t*>(b.constData() + 44);
        double e = 0;
        for (int i = 0; i < 96000 * 2; ++i) e += double(s[i]) * s[i];
        NEAR(std::sqrt(e / (96000 * 2)) / 32767, A, 0.02);

        cancel = true;
        CHECK(!renderAudioWav(*tl, 0, 2, out, cancel, &err) && !err.isEmpty());
        cancel = false; err.clear();
        CHECK(!renderAudioWav(*tl, 0, 2, dir.filePath("nodir/x.wav"), cancel, &err) && !err.isEmpty());
    }

    { Clip st = w; st.still = true; st.out = 2; mixAt(tlWith({st}), 0); CHECK(peak(o, 0, N) == 0); }   // still clips are silent

    // ---- compound clips and speed curves
    {
        Timeline plain;
        plain.linkMain = false;
        Clip v0 = v; v0.start = 0.2;
        plain.clips = {v0, w};
        Timeline comp = plain;
        CHECK(comp.makeCompound({0, 1}) == 0 && comp.clips.size() == 1);
        std::vector<float> a(48000 * 2), b(48000 * 2);
        AudioMixer m1, m2;
        m1.setTimeline(std::make_shared<const Timeline>(plain));
        m2.setTimeline(std::make_shared<const Timeline>(comp));
        m1.mix(0.1, a.data(), 48000);
        m2.mix(0.1, b.data(), 48000);
        double worst = 0;
        for (size_t i = 0; i < a.size(); ++i) worst = std::max(worst, double(std::fabs(a[i] - b[i])));
        NEAR(worst, 0, 1e-4);
        comp.clips[0].volume = 0.5;
        m2.setTimeline(std::make_shared<const Timeline>(comp));
        m2.mix(0.1, b.data(), 48000);
        NEAR(rms(b, 9600, 38000), rms(a, 9600, 38000) / 2, 0.005);

        Clip c = w;                                            // 1 kHz tone: speed 1 to 3 over its 2 s
        c.curve = {{0, 1}, {2, 3}};
        AudioMixer m3;
        m3.setTimeline(tlWith({c}));
        const int n = int(c.length() * kAudioRate);
        std::vector<float> s(size_t(n) * 2);
        m3.mix(0, s.data(), n);
        const auto pitch = [&](int from, int len) { int k = 0; for (int i = from + 1; i < from + len; ++i) k += (s[size_t(i) * 2] >= 0) != (s[size_t(i - 1) * 2] >= 0); return k / 2.0 / len * kAudioRate; };
        NEAR(pitch(0, 2400), 1000 * c.speedAt(0.025), 60);
        NEAR(pitch(n / 2, 2400), 1000 * c.speedAt((n / 2 + 1200.0) / kAudioRate), 60);
        NEAR(pitch(n - 2400, 2400), 1000 * c.speedAt(c.length() - 0.025), 80);
        double jump = 0;                                       // no clicks where the blocks meet
        for (int i = 1; i < n - 10; ++i) jump = std::max(jump, double(std::fabs(s[size_t(i) * 2] - s[size_t(i - 1) * 2])));
        CHECK(jump < 0.5 * 2 * 3.1416 * 3000 / kAudioRate * 1.4);
    }

    // ---- other speeds and backwards
    {
        AudioMixer m;
        m.setTimeline(tlWith({w}));                            // 1 kHz, 0..2 s
        const int n = 12000;
        std::vector<float> fwd(n * 2), back(n * 2), fast(n * 2), four(n * 2);
        m.mix(0.5, fwd.data(), n);
        mixAtRate(m, 0.5 + double(n) / kAudioRate, -1, back.data(), n);   // the same 0.25 s, from its end
        double worst = 0;
        for (int i = 0; i < n; ++i) worst = std::max(worst, double(std::fabs(back[size_t(i) * 2] - fwd[size_t(n - 1 - i) * 2])));
        NEAR(worst, 0, 0.02);
        const auto crossings = [&](const std::vector<float>& b) { int k = 0; for (int i = 1; i < n; ++i) k += (b[size_t(i) * 2] >= 0) != (b[size_t(i - 1) * 2] >= 0); return k; };
        mixAtRate(m, 0.2, 2, fast.data(), n);
        NEAR(crossings(fast), 2 * crossings(fwd), 4);          // an octave higher
        NEAR(rms(fast, 0, n), A, 0.03);
        mixAtRate(m, 1.8, -4, four.data(), n);
        NEAR(crossings(four), 4 * crossings(fwd), 8);
        mixAtRate(m, 0.05, -1, back.data(), n);                // runs past the start: silence there
        NEAR(rms(back, 4800, 4800), 0, 0.001);

        AudioPlayer p;
        p.setTimeline(tlWith({w}));
        for (double rate : {-2.0, 2.0}) {                      // a device can take a moment to start
            p.play(1.0, rate);
            QElapsedTimer t;
            t.start();
            while (std::abs(p.position() - 1.0) < 0.1 && t.elapsed() < 3000) { QThread::msleep(20); QCoreApplication::processEvents(); }
            CHECK((p.position() - 1.0) * rate >= 0.2);
        }
        const auto [l, r] = p.takePeaks();
        CHECK(l >= 0 && l <= 1 && r >= 0 && r <= 1);
    }

    // ---- AudioPlayer: works with or without an output device (steady clock fallback)
    {
        AudioPlayer p;
        CHECK(!p.playing() && p.position() == 0);
        p.setTimeline(tlWith({w}));
        p.play(1.0);
        CHECK(p.playing());
        double last = p.position();
        for (int i = 0; i < 6; ++i) {
            QThread::msleep(50); QCoreApplication::processEvents();
            double now = p.position();
            CHECK(now >= last);
            last = now;
        }
        CHECK(last >= 1.0 && last < 1.8);
        p.setTimeline(tlWith({v}));                            // while playing
        p.play(0.5);                                           // restart while playing
        CHECK(p.position() >= 0.5 && p.position() < 0.9);
        p.stop();
        CHECK(!p.playing());
        double stopped = p.position();
        QThread::msleep(100);
        CHECK(p.position() == stopped);
    }                                                          // destructor joins the mixer thread

    // convertToDevice: devices that refuse 48 kHz float
    {
        const int n = 4800;                                    // 0.1 s of a 1 kHz stereo sine
        std::vector<float> in(n * 2);
        for (int i = 0; i < n; ++i) in[i * 2] = in[i * 2 + 1] = 0.5f * float(std::sin(2 * M_PI * 1000 * i / 48000.0));
        QAudioFormat f48; f48.setSampleRate(48000); f48.setChannelCount(2); f48.setSampleFormat(QAudioFormat::Float);
        std::vector<float> out(n * 2);
        double frac = 0;
        CHECK(convertToDevice(in.data(), n, frac, f48, reinterpret_cast<char*>(out.data()), n) == size_t(n));
        CHECK(out == in && frac == 0);                         // same format: exact passthrough

        QAudioFormat f44; f44.setSampleRate(44100); f44.setChannelCount(1); f44.setSampleFormat(QAudioFormat::Int16);
        const int m = 4410;
        std::vector<int16_t> mono(m), split(m);
        frac = 0;
        const size_t used = convertToDevice(in.data(), n, frac, f44, reinterpret_cast<char*>(mono.data()), m);
        CHECK(used >= size_t(n - 1) && used <= size_t(n));     // 0.1 s in, 0.1 s out
        int zc = 0, peak = 0;
        for (int i = 1; i < m; ++i) zc += (mono[i - 1] < 0) != (mono[i] < 0);
        for (int16_t s : mono) peak = std::max(peak, std::abs(int(s)));
        CHECK(zc >= 196 && zc <= 202);                         // still 1 kHz: ~200 sign changes in 0.1 s
        CHECK(peak > 15500 && peak < 16500);                   // 0.5 amplitude in Int16
        double f2 = 0;                                         // two calls give the same samples as one
        const size_t a = convertToDevice(in.data(), n, f2, f44, reinterpret_cast<char*>(split.data()), 1000);
        convertToDevice(in.data() + a * 2, n - a, f2, f44, reinterpret_cast<char*>(split.data() + 1000), m - 1000);
        int diff = 0;
        for (int i = 0; i < m; ++i) diff = std::max(diff, std::abs(split[i] - mono[i]));
        CHECK(diff <= 1);
        std::vector<char> silent(10 * 2 * 4);
        frac = 0;
        convertToDevice(in.data(), 0, frac, f48, silent.data(), 10);   // no input: silence, no crash
        CHECK(std::all_of(silent.begin(), silent.end(), [](char c) { return c == 0; }));
    }
    std::puts("audio_test OK");
    return 0;
}
