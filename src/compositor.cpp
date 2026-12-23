#include "compositor.h"
#include "media.h"
#include <QFileInfo>
#include <QPainter>
#include <QPainterPath>
#include <QStringList>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <emmintrin.h>
#include <list>
#include <memory>
#include <vector>
#include <QDir>
extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
}

struct ReaderPool::Impl {
    int maxOpen;
    bool gpu;
    QHash<QString, QString> map;
    std::list<std::pair<QString, std::unique_ptr<VideoReader>>> open;   // front = most recently used
    QString imgPath;   // last still image: export asks for the same one every frame
    QImage img;
    bool fast = false;
    int threads = 0;
    QSet<QString> bad, used;   // used: files read since the last takeUsed()
    VideoReader& open_(const QString& file) {
        open.emplace_front(file, std::make_unique<VideoReader>(file, gpu, threads));
        while (int(open.size()) > maxOpen) open.pop_back();
        return *open.front().second;
    }
};
static bool isImage(const QString& file) {
    static const QStringList kImages{"png", "jpg", "jpeg", "bmp", "webp", "gif"};
    return kImages.contains(QFileInfo(file).suffix().toLower());
}

ReaderPool::ReaderPool(int maxOpen, bool gpu, QHash<QString, QString> pathMap, int threads)
    : d(new Impl{maxOpen, gpu, std::move(pathMap), {}, {}, {}}) { d->threads = threads; }
void ReaderPool::setPathMap(QHash<QString, QString> pathMap) { d->map = std::move(pathMap); }
int ReaderPool::capacity() const { return d->maxOpen; }
void ReaderPool::setFast(bool on) { d->fast = on; }

QImage ReaderPool::frame(const QString& path, double srcT, QSize box, bool exact) {
    const QString file = d->map.value(path, path);
    if (file == path && path.contains('|')) return {};   // a reversed-copy key (Clip::reverseKey) that is not in the map yet; '|' is not valid in a Windows path
    if (isImage(file)) {
        if (d->imgPath != file) { d->img = QImage(file); d->imgPath = file; }
        const QImage& im = d->img;
        return im.width() > box.width() || im.height() > box.height()
            ? im.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation) : im;
    }
    d->used.insert(file);
    auto it = std::find_if(d->open.begin(), d->open.end(), [&](auto& e) { return e.first == file; });
    if (it != d->open.end()) d->open.splice(d->open.begin(), d->open, it);
    else d->open_(file);
    VideoReader& r = *d->open.front().second;
    r.setFast(d->fast && file == path);   // proxies are already cheap; only originals need it
    const QImage img = r.frameAt(srcT, box, exact);
    if (img.isNull() || (exact && r.position() + r.frameLength() < srcT - 1)) d->bad.insert(path);
    return img;
}

const QSet<QString>& ReaderPool::unreadable() const { return d->bad; }

int ReaderPool::takeUsed() {
    const int n = int(d->used.size());
    d->used.clear();
    return n;
}

bool ReaderPool::prepare(const QString& path, double srcT) {
    const QString file = d->map.value(path, path);
    if (path.isEmpty() || file.contains('|') || isImage(file)
        || std::any_of(d->open.begin(), d->open.end(), [&](auto& e) { return e.first == file; })) return false;
    VideoReader& r = d->open_(file);
    r.setFast(d->fast && file == path);
    r.frameAt(srcT, {16, 16}, true);
    if (d->open.size() > 1) std::iter_swap(d->open.begin(), std::next(d->open.begin()));   // the file on screen stays the most recent
    return true;
}

static bool prepareNext(const Timeline& tl, double t, double ahead, ReaderPool& pool) {
    for (const Clip& c : tl.clips) {
        if (c.start <= t || c.start > t + ahead || !c.enabled || tl.tracks[c.track].hidden) continue;
        if (c.kind == ClipKind::Video && pool.prepare(c.reversed && !c.still ? c.reverseKey() : c.path, c.srcAt(c.start))) return true;
        if (c.nested && prepareNext(*c.nested, c.in - 1e-6, ahead, pool)) return true;
    }
    return false;
}

bool prepareAhead(const Timeline& tl, double t, double ahead, ReaderPool& pool) {
    return pool.takeUsed() < pool.capacity() && prepareNext(tl, t, ahead, pool);   // else it would close a file that is on screen
}

namespace {

QImage colorAdjusted(QImage img, const ColorAdjust& c) {
    const bool alpha = img.hasAlphaChannel();
    img = img.convertToFormat(alpha ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    const double warm[3] = {0.1 * c.temperature, 0, -0.1 * c.temperature};   // R, G, B
    uchar lut[3][256];
    for (int ch = 0; ch < 3; ++ch)
        for (int v = 0; v < 256; ++v)
            lut[ch][v] = uchar(std::clamp(((v / 255.0 - 0.5) * c.contrast + 0.5 + c.brightness + warm[ch]) * 255 + 0.5, 0.0, 255.0));
    for (int y = 0; y < img.height(); ++y) {
        QRgb* px = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            int r = lut[0][qRed(px[x])], g = lut[1][qGreen(px[x])], b = lut[2][qBlue(px[x])];
            if (c.saturation != 1) {
                double grey = 0.299 * r + 0.587 * g + 0.114 * b;
                r = std::clamp(int(grey + (r - grey) * c.saturation + 0.5), 0, 255);
                g = std::clamp(int(grey + (g - grey) * c.saturation + 0.5), 0, 255);
                b = std::clamp(int(grey + (b - grey) * c.saturation + 0.5), 0, 255);
            }
            px[x] = qRgba(r, g, b, qAlpha(px[x]));
        }
    }
    return alpha ? img.convertToFormat(QImage::Format_ARGB32_Premultiplied) : img;
}

// One libavfilter chain, BGRA in and out. Building one is slow (LUT files are parsed), so each thread
// keeps its last few: renderFrame runs on the preview and the export thread at the same time.
struct Graph {
    QString key;
    std::unique_ptr<AVFilterGraph, void (*)(AVFilterGraph*)> g{nullptr, [](AVFilterGraph* p) { avfilter_graph_free(&p); }};
    AVFilterContext *src = nullptr, *sink = nullptr;
    int64_t pts = 0;
};

bool buildGraph(Graph& gr, const QString& desc, QSize size) {
    gr.g.reset(avfilter_graph_alloc());
    AVFilterGraph* g = gr.g.get();
    if (!g) return false;
    g->nb_threads = 2;
    const QByteArray args = QString("video_size=%1x%2:pix_fmt=%3:time_base=1/30:pixel_aspect=1/1")
                                .arg(size.width()).arg(size.height()).arg(int(AV_PIX_FMT_BGRA)).toLatin1();
    if (avfilter_graph_create_filter(&gr.src, avfilter_get_by_name("buffer"), "in", args.constData(), nullptr, g) < 0
        || avfilter_graph_create_filter(&gr.sink, avfilter_get_by_name("buffersink"), "out", nullptr, nullptr, g) < 0)
        return false;
    AVFilterInOut* out = avfilter_inout_alloc();
    AVFilterInOut* in = avfilter_inout_alloc();
    if (!out || !in) { avfilter_inout_free(&out); avfilter_inout_free(&in); return false; }
    out->name = av_strdup("in");  out->filter_ctx = gr.src;  out->pad_idx = 0; out->next = nullptr;
    in->name = av_strdup("out");  in->filter_ctx = gr.sink;  in->pad_idx = 0; in->next = nullptr;
    const QByteArray d = (desc + ",format=pix_fmts=bgra").toUtf8();
    const bool ok = avfilter_graph_parse_ptr(g, d.constData(), &in, &out, nullptr) >= 0 && avfilter_graph_config(g, nullptr) >= 0;
    avfilter_inout_free(&in);
    avfilter_inout_free(&out);
    return ok;
}

struct VignetteEntry { QSize size; double angle; std::vector<quint16> factor; };
struct MaskEntry { QSize size; Mask m; QImage img; };

// What each rendering thread keeps between frames, most recent first. ~ReaderPool deletes it while the thread still
// runs: at thread exit it is too late, MinGW has freed thread_local objects by then and FFmpeg would join its slice
// threads under the Windows loader lock.
struct RenderCache { std::list<Graph> graphs; std::list<VignetteEntry> vignettes; std::list<MaskEntry> masks; };
thread_local RenderCache* threadCache = nullptr;
RenderCache& renderCache() { if (!threadCache) threadCache = new RenderCache; return *threadCache; }

// Runs a Format_ARGB32 or opaque Format_RGB32 image through the filter chain `desc`; a null image means the chain could not be built.
QImage runGraph(const QImage& img, const QString& desc) {
    std::list<Graph>& cache = renderCache().graphs;
    const QString key = desc + QString("@%1x%2").arg(img.width()).arg(img.height());
    auto it = std::find_if(cache.begin(), cache.end(), [&](const Graph& e) { return e.key == key; });
    if (it != cache.end()) cache.splice(cache.begin(), cache, it);
    else {
        cache.emplace_front();
        cache.front().key = key;
        if (!buildGraph(cache.front(), desc, img.size())) { cache.pop_front(); return {}; }
        if (cache.size() > 8) cache.pop_back();
    }
    Graph& gr = cache.front();
    AVFrame* f = av_frame_alloc();
    AVFrame* o = av_frame_alloc();
    QImage res;
    f->format = AV_PIX_FMT_BGRA; f->width = img.width(); f->height = img.height();
    f->data[0] = const_cast<uint8_t*>(img.constBits()); f->linesize[0] = int(img.bytesPerLine());
    f->pts = gr.pts++;
    // KEEP_REF: the frame is not refcounted, so the graph copies the pixels instead of keeping our pointer.
    if (av_buffersrc_add_frame_flags(gr.src, f, AV_BUFFERSRC_FLAG_KEEP_REF) >= 0 && av_buffersink_get_frame(gr.sink, o) >= 0
        && o->width == img.width() && o->height == img.height()) {
        res = QImage(img.size(), img.format());
        for (int y = 0; y < img.height(); ++y) memcpy(res.scanLine(y), o->data[0] + y * o->linesize[0], size_t(img.width()) * 4);
    }
    av_frame_free(&f);
    av_frame_free(&o);
    return res;
}

// Darkens the corners by cos^4 of the lens angle (radians; larger = darker), as ffmpeg's "vignette" filter does.
void applyVignette(QImage& img, double angle) {
    const int w = img.width(), h = img.height();
    std::list<VignetteEntry>& cache = renderCache().vignettes;
    auto it = std::find_if(cache.begin(), cache.end(), [&](const VignetteEntry& e) { return e.size == img.size() && e.angle == angle; });
    if (it != cache.end()) cache.splice(cache.begin(), cache, it);
    else {
        std::vector<quint16> f(size_t(w) * h);
        const double toAngle = angle / std::hypot(w / 2.0, h / 2.0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const double c = std::cos(toAngle * std::hypot(x - w / 2.0, y - h / 2.0)), c2 = c * c;
                f[size_t(y) * w + x] = quint16(c2 * c2 * 65535 + 0.5);
            }
        cache.push_front({img.size(), angle, std::move(f)});
        if (cache.size() > 4) cache.pop_back();
    }
    const __m128i zero = _mm_setzero_si128(), half = _mm_set1_epi16(128), alpha = _mm_set1_epi32(int(0xff000000));
    for (int y = 0; y < h; ++y) {
        const quint16* f = cache.front().factor.data() + size_t(y) * w;
        QRgb* px = reinterpret_cast<QRgb*>(img.scanLine(y));
        const auto four = [&](QRgb* p, const quint16* k) {   // 4 pixels: colour * factor, alpha kept
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            __m128i m = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(k));
            m = _mm_unpacklo_epi16(m, m);
            const __m128i lo = _mm_mulhi_epu16(_mm_unpacklo_epi8(zero, v), _mm_unpacklo_epi32(m, m));
            const __m128i hi = _mm_mulhi_epu16(_mm_unpackhi_epi8(zero, v), _mm_unpackhi_epi32(m, m));
            const __m128i r = _mm_packus_epi16(_mm_srli_epi16(_mm_add_epi16(lo, half), 8), _mm_srli_epi16(_mm_add_epi16(hi, half), 8));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm_or_si128(_mm_andnot_si128(alpha, r), _mm_and_si128(alpha, v)));
        };
        int x = 0;
        for (; x + 4 <= w; x += 4) four(px + x, f + x);
        if (x < w) {
            QRgb p[4] = {};
            quint16 k[4] = {};
            std::copy(px + x, px + w, p);
            std::copy(f + x, f + w, k);
            four(p, k);
            std::copy(p, p + (w - x), px + x);
        }
    }
}

// Gaussian blur. A wide blur leaves no fine detail, so it is made at 1/2 or 1/4 size: same picture, much less work.
QImage blurred(const QImage& img, double sigma) {
    const int w = img.width(), h = img.height();
    if (w < 2 || h < 2) return img;   // gblur cannot do these
    const auto gauss = [](const QImage& im, double r) { return runGraph(im, "gblur=sigma=" + QString::number(std::max(0.1, r), 'f', 4)); };
    const int ds = std::min(w, h) < 32 ? 1 : sigma >= 10 ? 4 : sigma >= 4 ? 2 : 1;
    if (ds == 1) return gauss(img, sigma);
    // The edge pixels are repeated outwards first, or the smaller picture would mix them with their neighbours.
    const int pad = ds * int(std::ceil(3 * sigma / ds)), pw = (w + 2 * pad + ds - 1) / ds * ds, ph = (h + 2 * pad + ds - 1) / ds * ds;
    QImage big(pw, ph, img.format());
    for (int y = 0; y < ph; ++y) {
        const QRgb* from = reinterpret_cast<const QRgb*>(img.constScanLine(std::clamp(y - pad, 0, h - 1)));
        QRgb* to = reinterpret_cast<QRgb*>(big.scanLine(y));
        std::fill(to, to + pad, from[0]);
        std::copy(from, from + w, to + pad);
        std::fill(to + pad + w, to + pw, from[w - 1]);
    }
    const QImage small = gauss(big.scaled(big.size() / ds, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(img.format()), sigma / ds);
    if (small.isNull()) return {};
    return small.scaled(big.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).copy(pad, pad, w, h).convertToFormat(img.format());
}

// `sigma` is the blur radius in pixels of this image. A failing filter or LUT file leaves that step out.
QImage applyFx(QImage img, const Effects& fx, double sigma) {
    const bool opaque = !img.hasAlphaChannel() && !fx.chromaKey;   // opaque pictures skip the alpha conversions
    img = img.convertToFormat(opaque ? QImage::Format_RGB32 : QImage::Format_ARGB32);
    const auto num = [](double v) { return QString::number(v, 'f', 4); };

    if (!fx.lut.isEmpty() && QFileInfo(fx.lut).isFile()) {
        // Two escape levels: single quotes for the filter graph, backslash for the ':' in the option list.
        const QString path = QDir::fromNativeSeparators(fx.lut).replace('\'', "'\\''").replace(':', "\\:");
        const QImage lutted = runGraph(img, "lut3d=file='" + path + "'");
        const double s = std::clamp(fx.lutStrength, 0.0, 1.0);
        if (!lutted.isNull() && s >= 1) img = lutted;
        else if (!lutted.isNull()) {   // mix with the original
            for (int y = 0; y < img.height(); ++y) {
                QRgb* a = reinterpret_cast<QRgb*>(img.scanLine(y));
                const QRgb* b = reinterpret_cast<const QRgb*>(lutted.constScanLine(y));
                for (int x = 0; x < img.width(); ++x)
                    a[x] = qRgba(int(qRed(a[x]) + (qRed(b[x]) - qRed(a[x])) * s + 0.5), int(qGreen(a[x]) + (qGreen(b[x]) - qGreen(a[x])) * s + 0.5),
                                 int(qBlue(a[x]) + (qBlue(b[x]) - qBlue(a[x])) * s + 0.5), qAlpha(a[x]));
            }
        }
    }

    // The key is made from the picture before these effects; at the end it can only take alpha away.
    QImage out = img;
    if (fx.blur > 0)
        if (const QImage r = blurred(out, sigma); !r.isNull()) out = r;
    if (fx.sharpen > 0)
        if (const QImage r = runGraph(out, "unsharp=luma_msize_x=5:luma_msize_y=5:luma_amount=" + num(2 * fx.sharpen)); !r.isNull()) out = r;
    if (fx.vignette > 0) applyVignette(out, std::clamp(fx.vignette, 0.0, 1.0));
    if (fx.chromaKey) {
        const QImage k = runGraph(img, QString("colorkey=color=0x%1:similarity=%2:blend=%3")
                                           .arg(fx.keyColor.rgb() & 0xffffff, 6, 16, QChar('0'))
                                           .arg(num(std::clamp(fx.keySimilarity, 0.001, 1.0))).arg(num(std::clamp(fx.keyBlend, 0.0, 1.0))));
        if (!k.isNull()) {
            out.detach();
            for (int y = 0; y < out.height(); ++y) {
                QRgb* a = reinterpret_cast<QRgb*>(out.scanLine(y));
                const QRgb* b = reinterpret_cast<const QRgb*>(k.constScanLine(y));
                for (int x = 0; x < out.width(); ++x) a[x] = (a[x] & 0x00ffffff) | std::min(a[x] & 0xff000000, b[x] & 0xff000000);
            }
        }
    }
    return opaque ? out : out.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

// Box blur (radius r, `passes` times, edges clamped) over all four channels of a 32-bit image.
void boxBlur(QImage& im, int r, int passes = 2) {
    if (r < 1) return;
    const int w = im.width(), h = im.height(), bpl = int(im.bytesPerLine());
    std::vector<uchar> tmp(size_t(std::max(w, h)) * 4);
    const auto line = [&](uchar* p, int n, int step) {
        for (int ch = 0; ch < 4; ++ch) {
            int sum = 0;
            for (int i = -r; i <= r; ++i) sum += p[std::clamp(i, 0, n - 1) * step + ch];
            for (int i = 0; i < n; ++i) {
                tmp[size_t(i) * 4 + ch] = uchar(sum / (2 * r + 1));
                sum += p[std::min(i + r + 1, n - 1) * step + ch] - p[std::max(i - r, 0) * step + ch];
            }
        }
        for (int i = 0; i < n; ++i) memcpy(p + i * step, &tmp[size_t(i) * 4], 4);
    };
    for (int k = 0; k < passes; ++k) {
        for (int y = 0; y < h; ++y) line(im.scanLine(y), w, 4);
        for (int x = 0; x < w; ++x) line(im.bits() + x * 4, h, bpl);
    }
}

// Alpha mask for an image of `size`, white where the clip stays visible. Static masks are built once per
// thread (preview and export render at the same time).
QImage maskImage(QSize size, const Mask& m) {
    std::list<MaskEntry>& cache = renderCache().masks;
    const auto same = [&](const MaskEntry& e) {
        return e.size == size && e.m.shape == m.shape && e.m.cx == m.cx && e.m.cy == m.cy && e.m.w == m.w && e.m.h == m.h
            && e.m.angle == m.angle && e.m.feather == m.feather && e.m.invert == m.invert;
    };
    auto it = std::find_if(cache.begin(), cache.end(), same);
    if (it != cache.end()) { cache.splice(cache.begin(), cache, it); return cache.front().img; }

    // A feathered edge is soft anyway: draw it at 1/4 size, blur, and let the draw below scale it back up.
    const int ds = m.feather > 0 && std::min(size.width(), size.height()) >= 16 ? 4 : 1;
    const QSize ms = size / ds;
    const double W = ms.width(), H = ms.height();
    QPainterPath path;
    if (m.shape == MaskShape::Split) path.addRect(QRectF(-(W + H), -(W + H), W + H, 2 * (W + H)));
    else {   // unit shapes in a box of w x h around the origin
        const QRectF box(-0.5 * m.w * W, -0.5 * m.h * H, m.w * W, m.h * H);
        if (m.shape == MaskShape::Rect) path.addRect(box);
        else if (m.shape == MaskShape::Ellipse) path.addEllipse(box);
        else if (m.shape == MaskShape::Star) {
            QPolygonF poly;
            for (int i = 0; i < 10; ++i) {
                const double a = -M_PI / 2 + i * M_PI / 5, r = i % 2 ? 0.2 : 0.5;   // 0.5 = reaches the box edge
                poly << QPointF(std::cos(a) * r / 0.5 * box.width() / 2, std::sin(a) * r / 0.5 * box.height() / 2);
            }
            path.addPolygon(poly);
        } else if (m.shape == MaskShape::Heart) {
            const double x = box.width() / 2, y = box.height() / 2;   // two arcs on top, a point at the bottom
            path.moveTo(0, y);
            path.cubicTo(-1.3 * x, 0.25 * y, -1.0 * x, -y, 0, -0.45 * y);
            path.cubicTo(1.0 * x, -y, 1.3 * x, 0.25 * y, 0, y);
        }
    }
    QImage img(ms, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(m.cx * W, m.cy * H);
        p.rotate(m.angle);
        p.fillPath(path, Qt::white);
    }
    if (m.feather > 0) boxBlur(img, std::max(1, int(m.feather * std::min(W, H) / 2 + 0.5)));
    if (m.invert) img.invertPixels(QImage::InvertRgba);   // premultiplied white: every channel equals alpha
    if (ds > 1) img = img.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    cache.emplace_front(MaskEntry{size, m, img});
    if (cache.size() > 4) cache.pop_back();
    return img;
}

QPainter::CompositionMode blendMode(Blend b) {
    switch (b) {
    case Blend::Multiply: return QPainter::CompositionMode_Multiply;
    case Blend::Screen: return QPainter::CompositionMode_Screen;
    case Blend::Overlay: return QPainter::CompositionMode_Overlay;
    case Blend::Darken: return QPainter::CompositionMode_Darken;
    case Blend::Lighten: return QPainter::CompositionMode_Lighten;
    case Blend::Add: return QPainter::CompositionMode_Plus;
    case Blend::Difference: return QPainter::CompositionMode_Difference;
    default: return QPainter::CompositionMode_SourceOver;
    }
}

struct Canvas {
    const Timeline& tl;
    QSize size;
    FrameSource& src;
    bool exact;
    QPainter& p;
};

// Moves the origin to the clip centre and applies Transform + opacity (the caller already saved the painter).
void placeClip(Canvas& c, const Transform& tf, double opacity, QPointF shift, Blend blend) {
    c.p.setCompositionMode(blendMode(blend));
    c.p.translate(shift);
    c.p.translate(c.size.width() / 2.0 + tf.x * c.size.width(), c.size.height() / 2.0 + tf.y * c.size.height());
    c.p.rotate(tf.rotation);
    c.p.scale(tf.scale, tf.scale);
    c.p.setOpacity(std::clamp(tf.opacity * opacity, 0.0, 1.0));
}

void drawText(Canvas& c, const Clip& clip, double t, double opacity, QPointF shift) {
    const double H = c.size.height();
    QFont f(clip.style.font);
    f.setPixelSize(std::max(1, int(clip.style.size * H + 0.5)));
    f.setBold(clip.style.bold);
    const QFontMetricsF fm(f);
    double reveal = 1;
    const Transform tf = animate(clip, clip.tfAt(t), t, &reveal);
    const bool typed = activeAnim(clip, t) == Anim::Typewriter;
    int budget = typed ? int(reveal * clip.text.size() + 1e-9) : INT_MAX;   // whole characters; the layout stays that of the full text
    const QStringList lines = clip.text.split('\n');
    double w = 0;
    for (const QString& l : lines) w = std::max(w, fm.horizontalAdvance(l));
    const double h = lines.size() * fm.lineSpacing();
    QPainterPath path;
    double y = -h / 2;
    for (const QString& l : lines) {
        path.addText(-fm.horizontalAdvance(l) / 2, y + fm.ascent(), f, l.left(std::max(0, budget)));
        budget -= l.size() + 1;
        y += fm.lineSpacing();
    }
    if (reveal <= 0) return;

    c.p.save();
    placeClip(c, tf, opacity, shift, clip.blend);
    const double pad = 0.3 * f.pixelSize(), edge = pad + clip.style.outlineWidth * H;
    if (!typed && reveal < 1) c.p.setClipRect(QRectF(-w / 2 - edge, -h / 2 - edge, reveal * (w + 2 * edge), h + 2 * edge));   // Wipe
    if (clip.style.box.alpha() > 0) {
        c.p.fillRect(QRectF(-w / 2 - pad, -h / 2 - pad, w + 2 * pad, h + 2 * pad), clip.style.box);
    }
    if (clip.style.outlineWidth > 0)
        c.p.strokePath(path, QPen(clip.style.outline, clip.style.outlineWidth * H, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    c.p.fillPath(path, clip.style.color);
    c.p.restore();
}

// The clip's fill over the whole canvas: its own frame blown up to cover it and blurred, or a flat colour.
// The blur is made at 1/16 size, so it costs about the same at any canvas size. `hole` is where the clip
// will cover the fill for sure (empty = unknown): not painted, which saves most of the work for a clip that nearly fills the canvas.
void drawFill(Canvas& c, const Clip& clip, const QImage& img, double opacity, QPointF shift, QRectF hole) {
    hole = hole.adjusted(1, 1, -1, -1);   // 1 px under the clip edge: no seam
    if (hole.contains(QRectF(QPoint(), c.size))) return;
    c.p.save();
    c.p.translate(shift);
    if (!hole.isEmpty()) {
        QPainterPath keep;
        keep.addRect(QRectF(QPoint(), c.size));
        keep.addRect(hole);   // odd-even fill: the hole is cut out
        c.p.setClipPath(keep);
    }
    c.p.setOpacity(opacity);
    const QRect all(QPoint(), c.size);
    if (clip.fill == Fill::Color) c.p.fillRect(all, clip.fillColor);
    else {
        const QSize small(std::max(2, c.size.width() / 16), std::max(2, c.size.height() / 16));
        const QSize cover = QSizeF(img.size()).scaled(small, Qt::KeepAspectRatioByExpanding).toSize().expandedTo(small);
        QImage s(small, QImage::Format_ARGB32_Premultiplied);
        QPainter sp(&s);
        sp.drawImage(QRect(QPoint((small.width() - cover.width()) / 2, (small.height() - cover.height()) / 2), cover), img);
        sp.end();
        boxBlur(s, std::max(1, int(std::clamp(clip.fillBlur, 0.0, 1.0) * small.width() * 0.08 + 0.5)));
        c.p.drawImage(all, s);
    }
    c.p.restore();
}

QImage renderCanvas(const Timeline& tl, double t, QSize size, FrameSource& src, bool exact, bool transparent);

// An adjustment layer: colour, effects and mask on the picture drawn so far; the clip's opacity is its strength.
void adjustCanvas(Canvas& c, const Clip& clip, double t, double opacity) {
    const double strength = std::clamp(animate(clip, clip.tfAt(t), t, nullptr).opacity * opacity, 0.0, 1.0);
    auto* target = dynamic_cast<QImage*>(c.p.device());
    if (!target || strength <= 0 || (clip.color.isIdentity() && clip.fx.isIdentity())) return;
    QImage img = target->copy();
    if (!clip.color.isIdentity()) img = colorAdjusted(img, clip.color);
    if (!clip.fx.isIdentity()) img = applyFx(img, clip.fx, clip.fx.blur * 0.02 * c.size.height());
    const bool masked = clip.mask.shape != MaskShape::None;
    if (masked) {
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter mp(&img);
        mp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        mp.drawImage(0, 0, maskImage(img.size(), clip.mask));
    }
    c.p.save();
    const bool whole = strength >= 1 && !masked && !clip.fx.chromaKey;
    c.p.setCompositionMode(whole ? QPainter::CompositionMode_Source
                           : target->hasAlphaChannel() ? QPainter::CompositionMode_SourceAtop : QPainter::CompositionMode_SourceOver);
    c.p.setOpacity(strength);
    c.p.drawImage(0, 0, img);
    c.p.restore();
}

// Draws one clip at timeline time t. A clip that is outside its range shows its edge frame.
void drawLayer(Canvas& c, const Clip& clip, double t, double opacity = 1, QPointF shift = {}) {
    if (clip.kind == ClipKind::Text) return drawText(c, clip, t, opacity, shift);
    if (clip.kind == ClipKind::Adjust) return adjustCanvas(c, clip, t, opacity);
    double reveal = 1;
    const Transform tf = animate(clip, clip.tfAt(t), t, &reveal);
    if (reveal <= 0) return;
    const double keepW = std::max(0.05, 1 - tf.cropL - tf.cropR), keepH = std::max(0.05, 1 - tf.cropT - tf.cropB);
    const double s = std::min(1.0, tf.scale);   // never decode bigger than the output needs
    const QSize box(std::max(2, int(c.size.width() * s / keepW)), std::max(2, int(c.size.height() * s / keepH)));
    const bool rev = clip.reversed && !clip.still;
    QImage img;
    if (clip.nested) {
        const QSize inner = QSize(clip.nested->width, clip.nested->height).scaled(box, Qt::KeepAspectRatio).expandedTo({2, 2});
        img = renderCanvas(*clip.nested, std::clamp(clip.srcAt(t), clip.in, std::max(clip.in, clip.out - 0.5 / clip.nested->fps)), inner, c.src, c.exact, true);
    }
    if (rev) img = c.src.frame(clip.reverseKey(), std::clamp(clip.srcAt(t), 0.0, clip.out - clip.in), box, c.exact);
    if (img.isNull() && !clip.nested)   // not reversed, or its copy is not ready yet: forward
        img = c.src.frame(clip.path, std::clamp(rev ? clip.sourceAfter(clip.in, t - clip.start) : clip.srcAt(t), clip.in, std::max(clip.in, clip.out)), box, c.exact);
    if (img.isNull()) return;
    const QRect r = QRect(qRound(tf.cropL * img.width()), qRound(tf.cropT * img.height()),
                          qRound(keepW * img.width()), qRound(keepH * img.height())).intersected(img.rect());
    if (r.isEmpty()) return;
    if (r != img.rect()) img = img.copy(r);
    if (!clip.color.isIdentity()) img = colorAdjusted(img, clip.color);
    const QSizeF fit = QSizeF(img.size()).scaled(c.size, Qt::KeepAspectRatio);
    if (!clip.fx.isIdentity())   // blur radius is a share of the canvas height, so preview == export
        img = applyFx(img, clip.fx, clip.fx.blur * 0.02 * c.size.height() * img.height() / fit.height());

    if (clip.fill != Fill::None) {
        const double op = std::clamp(tf.opacity * opacity, 0.0, 1.0);
        const bool solid = tf.rotation == 0 && op >= 1 && reveal >= 1 && clip.blend == Blend::Normal
                        && clip.mask.shape == MaskShape::None && !img.hasAlphaChannel();
        const QSizeF sz = fit * tf.scale;
        drawFill(c, clip, img, op, shift, solid ? QRectF(QPointF(c.size.width() * (0.5 + tf.x) - sz.width() / 2,
                                                                  c.size.height() * (0.5 + tf.y) - sz.height() / 2), sz) : QRectF());
    }
    if (clip.mask.shape != MaskShape::None) {
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter mp(&img);
        mp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        mp.drawImage(0, 0, maskImage(img.size(), clip.mask));
    }

    c.p.save();
    placeClip(c, tf, opacity, shift, clip.blend);
    if (reveal < 1) c.p.setClipRect(QRectF(-fit.width() / 2, -fit.height() / 2, fit.width() * reveal, fit.height()));   // Wipe
    c.p.drawImage(QRectF(-fit.width() / 2, -fit.height() / 2, fit.width(), fit.height()), img);
    c.p.restore();
}

double transitionLen(const Clip& A, const Clip& B) { return std::min({B.transitionDur, A.length(), B.length()}); }

// The transition (outgoing a, incoming b) on clip i's track whose window contains t, or false.
// A clip can be in two: the one into it and the one out of it, so the window decides.
// One pass over the clips (same track only): this runs for every layer of every frame.
bool transitionPair(const Timeline& tl, int i, double t, int& a, int& b) {
    const Clip& c = tl.clips[i];
    auto inWindow = [&](const Clip& A, const Clip& B) {
        const double d = transitionLen(A, B);
        return d > 0 && t >= B.start - d / 2 && t < B.start + d / 2;
    };
    for (int j = 0; j < int(tl.clips.size()); ++j) {
        const Clip& o = tl.clips[j];
        if (j == i || o.track != c.track || !o.enabled) continue;
        if (c.transition != Transition::None && std::abs(o.end() - c.start) < 1e-6 && inWindow(o, c)) { a = j; b = i; return true; }
        if (o.transition != Transition::None && std::abs(c.end() - o.start) < 1e-6 && inWindow(c, o)) { a = i; b = j; return true; }
    }
    return false;
}

}  // namespace

ReaderPool::~ReaderPool() {
    delete threadCache;   // see RenderCache; another pool on this thread makes a new one when it needs it
    threadCache = nullptr;
}

QImage renderFrame(const Timeline& tl, double t, QSize size, FrameSource& src, bool exact) { return renderCanvas(tl, t, size, src, exact, false); }

namespace {
// transparent: without the background colour, for a compound clip.
QImage renderCanvas(const Timeline& tl, double t, QSize size, FrameSource& src, bool exact, bool transparent) {
    QImage img(size, transparent ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    img.fill(transparent ? QColor(Qt::transparent) : tl.background);
    QPainter p(&img);
    p.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing | QPainter::TextAntialiasing);
    Canvas c{tl, size, src, exact, p};
    const double W = size.width(), H = size.height();

    for (int i : tl.visualStackAt(t)) {
        int ia, ib;
        if (transitionPair(tl, i, t, ia, ib)) {
            const Clip &A = tl.clips[ia], &B = tl.clips[ib];
            const double d = transitionLen(A, B), T = B.start;
            {
                const double q = std::clamp((t - (T - d / 2)) / d, 0.0, 1.0);
                switch (B.transition) {
                case Transition::Crossfade: drawLayer(c, A, t); drawLayer(c, B, t, q); break;
                case Transition::FadeBlack:   // through full black, also over lower tracks
                    drawLayer(c, q < 0.5 ? A : B, t);
                    p.fillRect(QRectF(0, 0, W, H), QColor(0, 0, 0, int(255 * (1 - std::abs(2 * q - 1)))));
                    break;
                case Transition::WipeLeft:
                    drawLayer(c, A, t);
                    p.save(); p.setClipRect(QRectF(0, 0, W * q, H)); drawLayer(c, B, t); p.restore();
                    break;
                case Transition::SlideLeft: drawLayer(c, A, t, 1, {-q * W, 0}); drawLayer(c, B, t, 1, {(1 - q) * W, 0}); break;
                case Transition::None: break;
                }
                continue;
            }
        }
        drawLayer(c, tl.clips[i], t);
    }
    return img;
}
}  // namespace
