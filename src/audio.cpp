#include "audio.h"
#include "library.h"
#include <QAudioFormat>
#include <QAudioSink>
#include <QElapsedTimer>
#include <QFile>
#include <QIODevice>
#include <QMediaDevices>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

// ---------------------------------------------------------------- AudioReader

struct AudioReader::Impl {
    AVFormatContext* fmt = nullptr;
    AVCodecContext* dec = nullptr;
    SwrContext* swr = nullptr;
    AVFrame* frm = nullptr;
    AVPacket* pkt = nullptr;
    int si = -1;
    double tb = 0, t0 = 0, dur = 0;

    std::vector<float> buf;      // decoded, resampled, not yet consumed (stereo interleaved)
    size_t off = 0;              // first unconsumed float in buf
    int64_t bufStart = 0;        // sample index (48 kHz, stream time) of buf[off]
    bool positioned = false;     // bufStart is valid
    bool needStart = true;       // next decoded frame sets bufStart
    bool drained = false, eof = false;
    int64_t seekTarget = 0;

    int64_t avail() const { return int64_t(buf.size() - off) / 2; }

    bool makeSwr() {
        swr_free(&swr);
        AVChannelLayout out = AV_CHANNEL_LAYOUT_STEREO, in = dec->ch_layout;
        if (in.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&in, in.nb_channels);
        if (swr_alloc_set_opts2(&swr, &out, AV_SAMPLE_FMT_FLT, kAudioRate, &in, dec->sample_fmt, dec->sample_rate, 0, nullptr) < 0)
            return false;
        const double dup[2] = {1, 1};                      // mono -> both channels at full level, not -3 dB
        if (in.nb_channels == 1 && swr_set_matrix(swr, dup, 1) < 0) return false;
        return swr_init(swr) >= 0;
    }

    // Decode one more frame into buf. False at end of file / error.
    bool decodeMore() {
        if (off > 0 && off >= buf.size() / 2) { buf.erase(buf.begin(), buf.begin() + off); off = 0; }
        for (;;) {
            int r = avcodec_receive_frame(dec, frm);
            if (r == 0) {
                int cap = swr_get_out_samples(swr, frm->nb_samples);
                size_t old = buf.size();
                buf.resize(old + size_t(cap) * 2);
                uint8_t* o = reinterpret_cast<uint8_t*>(buf.data() + old);
                int n = swr_convert(swr, &o, cap, const_cast<const uint8_t**>(frm->extended_data), frm->nb_samples);
                buf.resize(old + size_t(std::max(n, 0)) * 2);
                if (needStart) {
                    needStart = false;
                    bufStart = frm->best_effort_timestamp != AV_NOPTS_VALUE
                        ? std::llround((frm->best_effort_timestamp * tb - t0) * kAudioRate) : seekTarget;
                }
                av_frame_unref(frm);
                if (n > 0) return true;
                continue;
            }
            if (r != AVERROR(EAGAIN)) { eof = true; return false; }
            if (av_read_frame(fmt, pkt) < 0) {
                if (drained) { eof = true; return false; }
                drained = true;
                avcodec_send_packet(dec, nullptr);
                continue;
            }
            if (pkt->stream_index == si) avcodec_send_packet(dec, pkt);
            av_packet_unref(pkt);
        }
    }

    void seek(int64_t s) {
        // Start 50 ms early and discard: the codec (AAC overlap) and resampler need warm-up after a flush.
        int64_t p = std::max<int64_t>(0, s - kAudioRate / 20);
        av_seek_frame(fmt, si, int64_t((double(p) / kAudioRate + t0) / tb), AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(dec);
        makeSwr();
        buf.clear(); off = 0;
        needStart = true; drained = eof = false; positioned = true;
        seekTarget = bufStart = p;
    }
};

AudioReader::AudioReader(const QString& path) : d(new Impl) {
    QByteArray p = path.toUtf8();
    if (avformat_open_input(&d->fmt, p.constData(), nullptr, nullptr) < 0) return;
    if (avformat_find_stream_info(d->fmt, nullptr) < 0) return;
    const AVCodec* codec = nullptr;
    int s = av_find_best_stream(d->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (s < 0 || !codec) return;
    d->dec = avcodec_alloc_context3(codec);
    if (!d->dec || avcodec_parameters_to_context(d->dec, d->fmt->streams[s]->codecpar) < 0) return;
    if (avcodec_open2(d->dec, codec, nullptr) < 0) return;
    d->frm = av_frame_alloc();
    d->pkt = av_packet_alloc();
    if (!d->frm || !d->pkt || !d->makeSwr()) return;
    AVStream* st = d->fmt->streams[s];
    d->tb = av_q2d(st->time_base);
    d->t0 = st->start_time == AV_NOPTS_VALUE ? 0 : st->start_time * d->tb;
    d->dur = d->fmt->duration > 0 ? d->fmt->duration / double(AV_TIME_BASE) : std::max(0.0, st->duration * d->tb);
    d->si = s;
}

AudioReader::~AudioReader() {
    swr_free(&d->swr);
    av_packet_free(&d->pkt);
    av_frame_free(&d->frm);
    avcodec_free_context(&d->dec);
    avformat_close_input(&d->fmt);
}

bool AudioReader::ok() const { return d->si >= 0; }
double AudioReader::duration() const { return d->dur; }

int AudioReader::read(double t, float* out, int frames) {
    std::fill(out, out + size_t(frames) * 2, 0.f);
    if (!ok() || frames <= 0) return 0;
    int64_t s = std::llround(t * kAudioRate);
    // A few samples of slack: speed-changed clips round their read length, so chunks may be off by one.
    if (d->positioned && std::llabs(s - d->bufStart) <= 16) s = d->bufStart;
    bool forward = d->positioned && s >= d->bufStart && (d->eof || s - d->bufStart < kAudioRate);
    if (!forward) d->seek(s);

    int64_t pos = s;
    int got = 0, fromFile = 0;
    while (got < frames) {
        if (d->avail() == 0 && !d->decodeMore()) break;
        if (d->avail() == 0) continue;
        if (d->bufStart < pos) {                       // discard samples before the target
            int64_t k = std::min(pos - d->bufStart, d->avail());
            d->off += size_t(k) * 2; d->bufStart += k;
        } else if (d->bufStart > pos) {                // hole (start_time, gap): silence
            int64_t k = std::min<int64_t>(d->bufStart - pos, frames - got);
            got += int(k); pos += k;
        } else {
            int n = int(std::min<int64_t>(d->avail(), frames - got));
            std::memcpy(out + size_t(got) * 2, d->buf.data() + d->off, size_t(n) * 2 * sizeof(float));
            d->off += size_t(n) * 2; d->bufStart += n;
            got += n; pos += n; fromFile += n;
        }
    }
    return fromFile;
}

// ---------------------------------------------------------------- Denoiser

namespace {
// libavfilter afftdn on a stereo float stream, one per clip. A graph keeps state between chunks, so it is
// rebuilt only when the strength changes or the source position jumps (seek).
struct Denoiser {
    // afftdn hands out its output in blocks of about 600 frames and delays it by about 1200 frames (measured; audio_test
    // checks that a click keeps its place). The stream starts with kPrime frames of silence so the output never runs
    // short, and the mixer reads the source kLead frames ahead to make up for the whole delay.
    static constexpr int kPrime = 1024, kDelay = 1200, kLead = kPrime + kDelay;
    std::unique_ptr<AVFilterGraph, void (*)(AVFilterGraph*)> g{nullptr, [](AVFilterGraph* p) { avfilter_graph_free(&p); }};
    AVFilterContext *src = nullptr, *sink = nullptr;
    double amount = -1, next = 0;     // strength the graph was built for; source time of the next chunk
    int64_t pts = 0;
    std::vector<float> fifo;          // filtered samples not yet handed out

    bool build(double a) {
        amount = a; pts = 0; fifo.clear();
        g.reset(avfilter_graph_alloc());
        if (!g) return false;
        AVFilterInOut* out = avfilter_inout_alloc();
        AVFilterInOut* in = avfilter_inout_alloc();
        const QByteArray args = QString("sample_rate=%1:sample_fmt=flt:channel_layout=stereo:time_base=1/%1").arg(kAudioRate).toLatin1();
        const QByteArray desc = QString("afftdn=nr=%1:nf=-40,aformat=sample_fmts=flt:channel_layouts=stereo").arg(6 + 24 * a).toLatin1();
        bool ok = out && in
            && avfilter_graph_create_filter(&src, avfilter_get_by_name("abuffer"), "in", args.constData(), nullptr, g.get()) >= 0
            && avfilter_graph_create_filter(&sink, avfilter_get_by_name("abuffersink"), "out", nullptr, nullptr, g.get()) >= 0;
        if (ok) {
            out->name = av_strdup("in");  out->filter_ctx = src;  out->pad_idx = 0; out->next = nullptr;
            in->name = av_strdup("out");  in->filter_ctx = sink;  in->pad_idx = 0; in->next = nullptr;
            ok = avfilter_graph_parse_ptr(g.get(), desc.constData(), &in, &out, nullptr) >= 0 && avfilter_graph_config(g.get(), nullptr) >= 0;
        }
        avfilter_inout_free(&in);
        avfilter_inout_free(&out);
        if (!ok) g.reset();
        return ok;
    }

    void push(const float* data, int n) {
        AVFrame* f = av_frame_alloc();
        AVFrame* o = av_frame_alloc();
        f->format = AV_SAMPLE_FMT_FLT; f->nb_samples = n; f->sample_rate = kAudioRate; f->pts = pts; pts += n;
        av_channel_layout_default(&f->ch_layout, 2);
        if (av_frame_get_buffer(f, 0) >= 0) {
            std::memcpy(f->data[0], data, size_t(n) * 2 * sizeof(float));
            if (av_buffersrc_add_frame(src, f) >= 0)
                while (av_buffersink_get_frame(sink, o) >= 0) {
                    const float* p = reinterpret_cast<const float*>(o->data[0]);
                    fifo.insert(fifo.end(), p, p + size_t(o->nb_samples) * 2);
                    av_frame_unref(o);
                }
        }
        av_frame_free(&f);
        av_frame_free(&o);
    }

    // Filters `n` stereo frames in place; `data` must be the source from ts + kLead / kAudioRate on (see kLead).
    // If the graph is missing or fails, the audio stays unfiltered.
    void run(double ts, double a, float* data, int n) {
        if (!g || a != amount || std::abs(ts - next) * kAudioRate > 16) {
            if (build(a)) push(std::vector<float>(size_t(kPrime) * 2).data(), kPrime);
        }
        next = ts + double(n) / kAudioRate;
        if (!g) return;
        push(data, n);
        const size_t take = std::min(fifo.size(), size_t(n) * 2);
        std::memcpy(data, fifo.data(), take * sizeof(float));
        fifo.erase(fifo.begin(), fifo.begin() + take);
    }
};
}  // namespace

// ---------------------------------------------------------------- AudioMixer

struct AudioMixer::Impl {
    using Clock = std::chrono::steady_clock;
    struct Entry { std::unique_ptr<AudioReader> r; Clock::time_point used; };
    struct Clean { Denoiser dn; Clock::time_point used; };
    struct Inner { AudioMixer mixer; Clock::time_point used; };   // of one compound clip
    struct Rev { QString file; bool ready = false; Clock::time_point checked; };   // the reversed copy of one clip range
    std::shared_ptr<const Timeline> tl;
    std::map<QString, Entry> readers;
    std::map<QString, Clean> clean;
    std::map<QString, Rev> rev;
    std::map<std::pair<const Timeline*, double>, Inner> inner;   // by nested timeline and start: a copy of a clip has its own readers
    std::vector<float> src;
};

AudioMixer::AudioMixer() : d(new Impl) {}
AudioMixer::~AudioMixer() = default;
void AudioMixer::setTimeline(std::shared_ptr<const Timeline> tl) { d->tl = std::move(tl); }

void AudioMixer::mix(double t, float* out, int frames) {
    std::fill(out, out + size_t(frames) * 2, 0.f);
    const auto now = Impl::Clock::now();
    if (d->tl) for (const Clip& c : d->tl->clips) {
        if (c.kind != ClipKind::Video && c.kind != ClipKind::Audio && !c.nested) continue;
        if (!c.enabled || c.muted || c.still || (c.path.isEmpty() && !c.nested)) continue;
        if (c.track >= 0 && c.track < d->tl->trackCount() && d->tl->tracks[c.track].muted) continue;
        // exact per-sample range of the clip inside this window
        int i0 = int(std::clamp<int64_t>(std::llround((c.start - t) * kAudioRate), 0, frames));
        int i1 = int(std::clamp<int64_t>(std::llround((c.end() - t) * kAudioRate), 0, frames));
        if (i1 <= i0) continue;

        // A reversed clip plays its reversed copy once that file exists (the library makes it); until then it plays forward.
        bool rv = false;
        const QString* file = &c.path;
        if (c.reversed) {
            Impl::Rev& r = d->rev[c.reverseKey()];
            if (!r.ready && now - r.checked > std::chrono::milliseconds(500)) {
                r.checked = now;
                if (r.file.isEmpty()) r.file = reversedPath(c);
                r.ready = QFile::exists(r.file);
            }
            if ((rv = r.ready)) file = &r.file;
        }
        AudioReader* reader = nullptr;
        AudioMixer* nested = nullptr;
        if (c.nested) {
            auto& in = d->inner[{c.nested.get(), c.start}];
            in.used = now;
            in.mixer.setTimeline(c.nested);            // also keeps the timeline, and with it the key, alive
            nested = &in.mixer;
        } else {
            auto& e = d->readers[*file];
            if (!e.r) e.r = std::make_unique<AudioReader>(*file);
            e.used = now;
            if (!e.r->ok()) continue;
            reader = e.r.get();
        }

        // Along a speed curve the speed is taken as constant for 512 frames at a time.
        const int last = i1, block = c.curve.empty() ? frames : 512;
        for (; i0 < last; i0 = i1) {
        i1 = std::min(last, i0 + block);
        const int n = i1 - i0;
        const double tt0 = t + double(i0) / kAudioRate;
        const double ts = c.reversed && !rv ? c.sourceAfter(c.in, tt0 - c.start) : c.srcAt(tt0);
        const double speed = c.curve.empty() ? c.speed : c.speedAt(tt0 + n / 2.0 / kAudioRate);
        const int m = speed == 1 ? n : std::max(1, int(std::llround(n * speed)));
        d->src.resize(size_t(m) * 2);
        const double from = c.denoise > 0 ? ts + double(Denoiser::kLead) / kAudioRate : ts;
        if (nested) nested->mix(from, d->src.data(), m); else reader->read(from, d->src.data(), m);
        if (c.denoise > 0) {
            auto& cl = d->clean[(nested ? QString::number(quintptr(c.nested.get())) : c.path) + '|' + QString::number(c.start, 'f', 4) + '|' + QString::number(c.track)];
            cl.used = now;
            cl.dn.run(ts, c.denoise, d->src.data(), m);
        }

        // keyframed volume: values at both ends of this clip's part of the window, linear in between
        const double v0 = c.volumeAt(t + double(i0) / kAudioRate), v1 = c.volumeAt(t + double(i1) / kAudioRate);
        for (int i = 0; i < n; ++i) {
            double tt = t + double(i0 + i) / kAudioRate;
            double g = v0 + (v1 - v0) * i / n;
            if (c.fadeIn > 0) g *= std::clamp((tt - c.start) / c.fadeIn, 0.0, 1.0);
            if (c.fadeOut > 0) g *= std::clamp((c.end() - tt) / c.fadeOut, 0.0, 1.0);
            float* o = out + size_t(i0 + i) * 2;
            if (m == n) {
                o[0] += float(g) * d->src[size_t(i) * 2];
                o[1] += float(g) * d->src[size_t(i) * 2 + 1];
            } else {                                    // linear resample m -> n
                double p = double(i) * m / n;
                int k = int(p); double f = p - k;
                int k2 = std::min(k + 1, m - 1);
                for (int ch = 0; ch < 2; ++ch)
                    o[ch] += float(g) * float(d->src[size_t(k) * 2 + ch] * (1 - f) + d->src[size_t(k2) * 2 + ch] * f);
            }
        }
        }
    }
    for (size_t i = 0; i < size_t(frames) * 2; ++i) out[i] = std::clamp(out[i], -1.f, 1.f);
    for (auto it = d->readers.begin(); it != d->readers.end();)
        it = now - it->second.used > std::chrono::seconds(30) ? d->readers.erase(it) : std::next(it);
    for (auto it = d->inner.begin(); it != d->inner.end();)
        it = now - it->second.used > std::chrono::seconds(30) ? d->inner.erase(it) : std::next(it);
    for (auto it = d->clean.begin(); it != d->clean.end();)
        it = now - it->second.used > std::chrono::seconds(30) ? d->clean.erase(it) : std::next(it);
}

// ---------------------------------------------------------------- AudioPlayer

size_t convertToDevice(const float* in, size_t inFrames, double& frac, const QAudioFormat& f, char* out, size_t outFrames) {
    auto put = [&](float v) {
        v = std::clamp(v, -1.f, 1.f);
        switch (f.sampleFormat()) {
        case QAudioFormat::Float: std::memcpy(out, &v, 4); out += 4; break;
        case QAudioFormat::Int32: { const int32_t s = int32_t(double(v) * 2147483647.0); std::memcpy(out, &s, 4); out += 4; break; }
        case QAudioFormat::Int16: { const int16_t s = int16_t(v * 32767); std::memcpy(out, &s, 2); out += 2; break; }
        default: *out++ = char(uint8_t(v * 127 + 128)); break;   // UInt8
        }
    };
    const double step = double(kAudioRate) / f.sampleRate();      // input frames per output frame
    for (size_t k = 0; k < outFrames; ++k) {
        const double sp = frac + double(k) * step;
        const size_t i0 = size_t(sp);
        float lr[2] = {0, 0};                                      // past the input (underrun): silence
        if (i0 < inFrames) {
            const size_t i1 = std::min(i0 + 1, inFrames - 1);
            const float w = float(sp - double(i0));
            for (int c = 0; c < 2; ++c) lr[c] = in[i0 * 2 + c] * (1 - w) + in[i1 * 2 + c] * w;
        }
        if (f.channelCount() == 1) put((lr[0] + lr[1]) / 2);
        else for (int c = 0; c < f.channelCount(); ++c) put(c < 2 ? lr[c] : 0.f);
    }
    const double end = frac + double(outFrames) * step;
    frac = end - std::floor(end);
    return size_t(end);
}

void mixAtRate(AudioMixer& mixer, double t, double rate, float* out, int frames) {
    if (rate == 1) { mixer.mix(t, out, frames); return; }
    const double k = std::abs(rate);
    const int m = std::max(1, int(std::lround(frames * k)));
    std::vector<float> src(size_t(m) * 2);
    mixer.mix(rate < 0 ? t - double(m) / kAudioRate : t, src.data(), m);
    for (int i = 0; i < frames; ++i) {
        const int a = std::min(m - 1, int(i * k)), b = std::clamp(int((i + 1) * k), a + 1, m);
        for (int c = 0; c < 2; ++c) {
            float sum = 0;
            for (int j = a; j < b; ++j) sum += src[size_t(rate < 0 ? m - 1 - j : j) * 2 + c];
            out[size_t(i) * 2 + c] = sum / (b - a);
        }
    }
}

namespace {
constexpr int kChunk = 1024;                  // frames mixed per step
constexpr int kAhead = kAudioRate * 150 / 1000;
constexpr int kBackChunk = kAudioRate / 4;    // backwards every step is a seek in the file, so the steps are longer
constexpr int kRing = kAudioRate;             // 1 s of frames, far above kAhead
}

struct AudioPlayer::Impl {
    // ring: written by the mixer thread, read by the sink
    std::mutex m;
    std::condition_variable cv;
    std::vector<float> ring = std::vector<float>(size_t(kRing) * 2);
    size_t rd = 0, count = 0;                 // in frames
    std::shared_ptr<const Timeline> tl;
    bool run = false, quit = false;
    unsigned gen = 0;
    double rate = 1;
    std::atomic<float> peak[2]{};
    double tmix = 0;                          // timeline time of the next chunk to mix
    std::thread th;

    // GUI-thread state
    std::unique_ptr<QAudioSink> sink;
    bool on = false, hasDevice = false;
    double start = 0, lastPos = 0;
    QElapsedTimer clock;

    // Feeds the sink in the device's own format: the ring is always 48 kHz stereo float, and a device
    // that refuses that gets linear resampling + channel/sample-type conversion here.
    struct Dev : QIODevice {
        Impl* p;
        QAudioFormat f;
        double frac = 0;                      // fractional ring position carried between reads
        Dev(Impl* i, const QAudioFormat& fmt) : p(i), f(fmt) { open(ReadOnly | Unbuffered); }
        bool isSequential() const override { return true; }
        qint64 bytesAvailable() const override { return qint64(p->count) * f.bytesPerFrame() * f.sampleRate() / kAudioRate; }
        qint64 writeData(const char*, qint64) override { return -1; }
        std::vector<float> tmp;
        qint64 readData(char* data, qint64 len) override {
            const size_t want = size_t(len) / size_t(f.bytesPerFrame());
            std::lock_guard<std::mutex> l(p->m);
            // copy the ring frames this read can touch into one contiguous block
            const size_t need = std::min(p->count, size_t(frac + want * double(kAudioRate) / f.sampleRate()) + 2);
            tmp.resize(need * 2);
            for (size_t i = 0; i < need; ++i) {
                const size_t k = (p->rd + i) % kRing;
                tmp[i * 2] = p->ring[k * 2]; tmp[i * 2 + 1] = p->ring[k * 2 + 1];
            }
            for (int c = 0; c < 2; ++c) {
                float top = p->peak[c];
                for (size_t i = 0; i < need; ++i) top = std::max(top, std::abs(tmp[i * 2 + c]));
                p->peak[c] = top;
            }
            const size_t used = std::min(convertToDevice(tmp.data(), need, frac, f, data, want), p->count);
            p->rd = (p->rd + used) % kRing; p->count -= used;
            p->cv.notify_one();
            return qint64(want) * f.bytesPerFrame();
        }
    };
    std::unique_ptr<Dev> dev;

    void loop() {
        AudioMixer mixer;
        std::shared_ptr<const Timeline> cur;
        std::vector<float> chunk(size_t(kBackChunk) * 2);
        std::unique_lock<std::mutex> l(m);
        while (!quit) {
            if (!run || count >= size_t(kAhead)) { cv.wait_for(l, std::chrono::milliseconds(20)); continue; }
            unsigned g = gen; const double t = tmix, r = rate; const int n = r < 0 ? kBackChunk : kChunk;
            if (tl != cur) { cur = tl; mixer.setTimeline(cur); }
            l.unlock();
            mixAtRate(mixer, t, r, chunk.data(), n);
            l.lock();
            if (g != gen || !run) continue;            // play() or stop() happened meanwhile
            for (int i = 0; i < n; ++i) {
                size_t k = (rd + count + i) % kRing;
                ring[k * 2] = chunk[size_t(i) * 2]; ring[k * 2 + 1] = chunk[size_t(i) * 2 + 1];
            }
            count += n; tmix += r * n / kAudioRate;
        }
    }
};

AudioPlayer::AudioPlayer(QObject* parent) : QObject(parent), d(new Impl) {}

AudioPlayer::~AudioPlayer() {
    if (d->sink) d->sink->stop();
    { std::lock_guard<std::mutex> l(d->m); d->quit = true; d->cv.notify_all(); }
    if (d->th.joinable()) d->th.join();
}

void AudioPlayer::setTimeline(std::shared_ptr<const Timeline> tl) {
    std::lock_guard<std::mutex> l(d->m);
    d->tl = std::move(tl);
}

void AudioPlayer::play(double t, double rate) {
    stop();
    d->rate = rate;                                    // the mixer thread is idle: stop() ended its run
    d->peak[0] = d->peak[1] = 0;
    d->on = true; d->start = t; d->lastPos = t;
    d->clock.start();
    QAudioDevice info = QMediaDevices::defaultAudioOutput();
    d->hasDevice = !info.isNull();
    if (!d->hasDevice) return;                         // silent: position() uses the steady clock
    QAudioFormat f;
    f.setSampleRate(kAudioRate); f.setChannelCount(2); f.setSampleFormat(QAudioFormat::Float);
    if (!info.isFormatSupported(f)) f = info.preferredFormat();    // e.g. 44.1 kHz or Int16 devices: Dev converts
    if (!f.isValid() || f.sampleRate() <= 0 || f.channelCount() <= 0) { d->hasDevice = false; return; }
    if (!d->th.joinable()) d->th = std::thread([this] { d->loop(); });
    {
        std::lock_guard<std::mutex> l(d->m);
        d->rd = d->count = 0; d->tmix = t; d->run = true; ++d->gen;
        d->cv.notify_all();
    }
    d->sink = std::make_unique<QAudioSink>(info, f);
    d->dev = std::make_unique<Impl::Dev>(d.get(), f);
    d->sink->start(d->dev.get());
}

void AudioPlayer::stop() {
    if (!d->on) return;
    d->lastPos = position();
    d->on = false;
    if (d->sink) { d->sink->stop(); d->sink.reset(); }
    d->dev.reset();
    std::lock_guard<std::mutex> l(d->m);
    d->run = false; ++d->gen;
}

bool AudioPlayer::playing() const { return d->on; }

double AudioPlayer::position() const {
    if (!d->on) return d->lastPos;
    const double p = d->start + d->rate * (d->hasDevice && d->sink ? d->sink->processedUSecs() / 1e6 : d->clock.nsecsElapsed() / 1e9);
    return d->lastPos = d->rate < 0 ? std::min(d->lastPos, p) : std::max(d->lastPos, p);   // never against the direction
}

std::pair<float, float> AudioPlayer::takePeaks() { return {d->peak[0].exchange(0), d->peak[1].exchange(0)}; }

// ---------------------------------------------------------------- WAV export

bool renderAudioWav(const Timeline& tl, double t0, double t1, const QString& wavPath,
                    const std::atomic<bool>& cancel, QString* error) {
    auto fail = [&](const QString& e) { if (error) *error = e; return false; };
    QFile f(wavPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return fail("cannot write " + wavPath + ": " + f.errorString());

    const int64_t total = std::max<int64_t>(0, std::llround((t1 - t0) * kAudioRate));
    if (total * 4 > int64_t(UINT32_MAX) - 36) return fail("audio longer than about 6 hours cannot be exported");   // WAV size limit
    const uint32_t bytes = uint32_t(total * 4);
    char h[44];
    auto put32 = [&](int at, uint32_t v) { std::memcpy(h + at, &v, 4); };   // little endian host
    auto put16 = [&](int at, uint16_t v) { std::memcpy(h + at, &v, 2); };
    std::memcpy(h, "RIFF", 4); put32(4, 36 + bytes); std::memcpy(h + 8, "WAVEfmt ", 8);
    put32(16, 16); put16(20, 1); put16(22, 2); put32(24, kAudioRate); put32(28, kAudioRate * 4);
    put16(32, 4); put16(34, 16); std::memcpy(h + 36, "data", 4); put32(40, bytes);
    if (f.write(h, 44) != 44) return fail("write failed: " + f.errorString());

    AudioMixer mixer;
    mixer.setTimeline(std::make_shared<const Timeline>(tl));
    std::vector<float> mix(size_t(kAudioRate) * 2);
    std::vector<int16_t> pcm(mix.size());
    for (int64_t done = 0; done < total;) {
        if (cancel) { f.close(); f.remove(); return fail("cancelled"); }
        int n = int(std::min<int64_t>(kAudioRate, total - done));
        mixer.mix(t0 + double(done) / kAudioRate, mix.data(), n);
        for (int i = 0; i < n * 2; ++i) pcm[i] = int16_t(std::lrintf(mix[i] * 32767.f));
        if (f.write(reinterpret_cast<const char*>(pcm.data()), qint64(n) * 4) != qint64(n) * 4)
            return fail("write failed: " + f.errorString());
        done += n;
    }
    return true;
}
