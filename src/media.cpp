#include "media.h"
#include <algorithm>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libswscale/swscale.h>
}

VideoReader::VideoReader(const QString& path, bool gpu, int threads) {
    QByteArray p = path.toUtf8();
    if (avformat_open_input(&fmt, p.constData(), nullptr, nullptr) < 0) return;
    if (avformat_find_stream_info(fmt, nullptr) < 0) return;
    const AVCodec* codec = nullptr;
    int s = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (s < 0 || !codec) return;
    dec = avcodec_alloc_context3(codec);
    if (!dec || avcodec_parameters_to_context(dec, fmt->streams[s]->codecpar) < 0) return;
    // 1080p needs no more than 4; above that FFmpeg takes one per core
    dec->thread_count = threads > 0 ? threads : fmt->streams[s]->codecpar->height <= 1088 ? 4 : 0;
    // GPU only for heavy streams: copying each frame back from the GPU costs more than it saves on light
    // ones (1080p H.264: 18.8 ms GPU vs 5.4 ms CPU per frame, pipeline_test). FFmpeg falls back to
    // software by itself if the GPU cannot decode the stream.
    const AVCodecParameters* cp = fmt->streams[s]->codecpar;
    gpu = gpu && cp->codec_id != AV_CODEC_ID_H264 && cp->height > 1080;
    if (gpu && av_hwdevice_ctx_create(&dec->hw_device_ctx, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0) < 0)
        dec->hw_device_ctx = nullptr;
    if (avcodec_open2(dec, codec, nullptr) < 0) return;
    frm = av_frame_alloc();
    cpuFrm = av_frame_alloc();
    pkt = av_packet_alloc();
    if (!frm || !cpuFrm || !pkt) return;
    codecName = codec->name;
    h = fmt->streams[s]->codecpar->height;

    AVStream* st = fmt->streams[s];
    tb = av_q2d(st->time_base);
    t0 = st->start_time == AV_NOPTS_VALUE ? 0 : st->start_time * tb;
    dur = fmt->duration > 0 ? fmt->duration / double(AV_TIME_BASE) : st->duration * tb;
    if (st->avg_frame_rate.num > 0) frameDur = 1.0 / av_q2d(st->avg_frame_rate);
    audio = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0;
    vs = s;
}

double VideoReader::keyInterval() const {
    if (!ok()) return 0;
    const int n = avformat_index_get_entries_count(fmt->streams[vs]);
    int keys = 0;
    for (int i = 0; i < n; ++i) keys += avformat_index_get_entry(fmt->streams[vs], i)->flags & AVINDEX_KEYFRAME ? 1 : 0;
    return n > 1 && keys > 0 ? dur / keys : 0;
}

VideoReader::~VideoReader() {
    sws_freeContext(sws);
    av_packet_free(&pkt);
    av_frame_free(&frm);
    av_frame_free(&cpuFrm);
    avcodec_free_context(&dec);
    avformat_close_input(&fmt);
}

bool VideoReader::decodeOne() {
    for (;;) {
        // receive into cpuFrm (scratch), so a failed call at end of file never wipes the last good frame
        av_frame_unref(cpuFrm);
        int r = avcodec_receive_frame(dec, cpuFrm);
        if (r == 0) {
            av_frame_unref(frm);
            av_frame_move_ref(frm, cpuFrm);
            if (frm->best_effort_timestamp != AV_NOPTS_VALUE) lastPts = frm->best_effort_timestamp * tb - t0;
            else lastPts += frameDur;
            lastLen = frm->duration > 0 ? frm->duration * tb : frameDur;
            return true;
        }
        if (r != AVERROR(EAGAIN)) return false;       // EOF or error
        if (av_read_frame(fmt, pkt) < 0) {
            avcodec_send_packet(dec, nullptr);        // drain the last frames
            continue;
        }
        if (pkt->stream_index == vs) avcodec_send_packet(dec, pkt);
        av_packet_unref(pkt);
    }
}

QImage VideoReader::frameAt(double t, QSize box, bool exact) {
    if (!ok()) return {};
    const double eps = frameDur / 2;
    bool hasFrame = lastPts >= 0;
    // Target a little ahead of what we have (playback, slow scrub): keep decoding, no seek.
    bool forward = hasFrame && t >= lastPts - eps && t - lastPts < 1.0;
    if (hasFrame && exact && !forward && t > lastPts) {   // further ahead: a seek helps only if a keyframe lies in between
        const AVIndexEntry* key = avformat_index_get_entry_from_timestamp(fmt->streams[vs], int64_t((t + t0) / tb), AVSEEK_FLAG_BACKWARD);
        forward = key && key->timestamp * tb - t0 <= lastPts;
    }
    if (!forward) {
        // Some files (MPEG-TS with B-frames) land behind t: then start further back, even before 0 for the first keyframe.
        for (double back = 0;; back = back > 0 ? back * 4 : 1) {
            av_seek_frame(fmt, vs, int64_t((t - back + t0) / tb), AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(dec);
            lastPts = -1;
            const bool got = decodeOne();
            if (got && (!exact || lastPts <= t + eps)) break;
            if (t - back <= -2) { if (got) break; return {}; }
        }
        if (!exact) return toImage(box);
    }
    while (lastPts < t - eps)
        if (!decodeOne()) break;
    return lastPts >= 0 ? toImage(box) : QImage();
}

QImage VideoReader::toImage(QSize box) {
    if (frm->format < 0 || frm->width <= 0) return {};   // nothing decoded
    AVFrame* f = frm;
    if (frm->hw_frames_ctx) {                    // GPU frame: copy to system memory first
        av_frame_unref(cpuFrm);
        if (av_hwframe_transfer_data(cpuFrm, frm, 0) < 0) return {};
        f = cpuFrm;
    }
    QSize src(f->width, f->height);
    QSize dst = src.scaled(box, Qt::KeepAspectRatio);
    if (dst.isEmpty()) return {};
    // MJPEG proxies are "yuvj" (full range): pass the plain format plus the range explicitly.
    AVPixelFormat pf = AVPixelFormat(f->format);
    bool full = f->color_range == AVCOL_RANGE_JPEG;
    switch (pf) {
        case AV_PIX_FMT_YUVJ420P: pf = AV_PIX_FMT_YUV420P; full = true; break;
        case AV_PIX_FMT_YUVJ422P: pf = AV_PIX_FMT_YUV422P; full = true; break;
        case AV_PIX_FMT_YUVJ444P: pf = AV_PIX_FMT_YUV444P; full = true; break;
        default: break;
    }
    sws = sws_getCachedContext(sws, src.width(), src.height(), pf, dst.width(), dst.height(), AV_PIX_FMT_RGB32,
                               SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws) return {};
    // AVCOL_SPC_* values match SWS_CS_*; untagged video: guess from size (HD = BT.709)
    int cs = f->colorspace != AVCOL_SPC_UNSPECIFIED ? int(f->colorspace) : src.height() > 576 ? SWS_CS_ITU709 : SWS_CS_ITU601;
    const int* coefs = sws_getCoefficients(cs);
    sws_setColorspaceDetails(sws, coefs, full ? 1 : 0, coefs, 1, 0, 1 << 16, 1 << 16);
    QImage img(dst, QImage::Format_RGB32);
    uint8_t* data[4] = {img.bits(), nullptr, nullptr, nullptr};
    int lines[4] = {int(img.bytesPerLine()), 0, 0, 0};
    sws_scale(sws, f->data, f->linesize, 0, src.height(), data, lines);
    return img;
}

void VideoReader::setFast(bool on) {
    if (!dec) return;
    dec->skip_loop_filter = on ? AVDISCARD_ALL : AVDISCARD_DEFAULT;
    dec->skip_frame = on ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
}
