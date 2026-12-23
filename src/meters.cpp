#include "meters.h"
#include "theme.h"
#include <QMouseEvent>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <vector>

AudioMeter::AudioMeter(QWidget* parent) : QWidget(parent) {
    setFixedWidth(22);
    setMinimumHeight(80);
    setToolTip("Sound level. Red on top: the sound was too loud and got cut off; click to clear.");
    timer.setInterval(33);
    connect(&timer, &QTimer::timeout, this, [this] {
        const auto [l, r] = source ? source() : std::pair(0.f, 0.f);
        feed(l, r, clock.restart() / 1000.0);
        if (!source && ch[0].level <= -60 && ch[1].level <= -60) timer.stop();
    });
}

void AudioMeter::setRunning(bool on) {
    if (on) {
        for (Channel& c : ch) c.clip = false;
        clock.start();
        timer.start();
    } else {
        timer.stop();
        for (Channel& c : ch) { c.level = c.peak = -60; c.held = 0; }
        update();
    }
}

void AudioMeter::feed(float left, float right, double seconds) {
    const float in[] = {left, right};
    for (int i = 0; i < 2; ++i) {
        Channel& c = ch[i];
        const double db = std::clamp(20 * std::log10(std::max(double(in[i]), 1e-3)), -60.0, 0.0);
        c.level = std::max(db, c.level - 40 * seconds);          // rises at once, falls 40 dB a second
        c.held += seconds;
        if (db >= c.peak) { c.peak = db; c.held = 0; }
        else if (c.held > 1.2) c.peak = std::max(c.level, c.peak - 20 * seconds);
        c.clip |= in[i] >= 0.999f;
    }
    update();
}

void AudioMeter::mousePressEvent(QMouseEvent*) {
    for (Channel& c : ch) c.clip = false;
    update();
}

void AudioMeter::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const int top = 8, h = height() - top - 2, w = 8;
    const auto y = [&](double db) { return top + int(std::lround(h * -db / 60)); };
    for (int i = 0; i < 2; ++i) {
        const int x = 2 + i * (w + 2);
        p.fillRect(x, 2, w, 4, ch[i].clip ? theme::danger : theme::bg3);
        p.fillRect(x, top, w, h, theme::bg2);
        const struct { double from, to; QColor c; } bands[] = {{-60, -18, QColor("#4fbf67")}, {-18, -6, QColor("#d9c04a")}, {-6, 0, theme::warn}};
        for (const auto& b : bands)
            if (ch[i].level > b.from) { const int a = y(std::min(ch[i].level, b.to)); p.fillRect(x, a, w, y(b.from) - a, b.c); }
        if (ch[i].peak > -60) p.fillRect(x, y(ch[i].peak), w, 2, theme::t0);
    }
}

static void grid(QPainter& p, Scope kind, int W, int H) {
    p.setPen(theme::withAlpha(theme::t2, 120));
    if (kind == Scope::Vectorscope) {
        p.setRenderHint(QPainter::Antialiasing);
        const double r = std::min(W, H) / 2.0 - 2;
        p.drawEllipse(QPointF(W / 2.0, H / 2.0), r, r);
        p.drawLine(QPointF(W / 2.0 - r, H / 2.0), QPointF(W / 2.0 + r, H / 2.0));
        p.drawLine(QPointF(W / 2.0, H / 2.0 - r), QPointF(W / 2.0, H / 2.0 + r));
        const double a = 123 * 3.14159265358979 / 180;                                   // where skin lies
        p.setPen(theme::withAlpha(theme::warn, 140));
        p.drawLine(QPointF(W / 2.0, H / 2.0), QPointF(W / 2.0 + r * std::cos(a), H / 2.0 - r * std::sin(a)));
    } else {
        for (int k = 1; k < 4; ++k)
            if (kind == Scope::Histogram) p.drawLine(W * k / 4, 0, W * k / 4, H); else p.drawLine(0, H * k / 4, W, H * k / 4);
    }
}

QImage renderScope(const QImage& source, Scope kind, QSize size) {
    QImage out(size, QImage::Format_RGB32);
    out.fill(theme::bg0);
    if (source.isNull() || size.width() < 16 || size.height() < 16) return out;
    const QImage img = source.format() == QImage::Format_RGB32 || source.format() == QImage::Format_ARGB32_Premultiplied
                       || source.format() == QImage::Format_ARGB32 ? source : source.convertToFormat(QImage::Format_RGB32);
    const bool fine = kind == Scope::Histogram;
    const int W = fine ? size.width() : size.width() / 2, H = fine ? size.height() : size.height() / 2;   // counted at half size, drawn smoothly
    QImage plot(W, H, QImage::Format_RGB32);
    plot.fill(theme::bg0);
    const int step = std::max(1, int(std::sqrt(double(img.width()) * img.height() / 100000)));
    const auto luma = [](QRgb c) { return (qRed(c) * 54 + qGreen(c) * 183 + qBlue(c) * 19) >> 8; };   // BT.709

    std::vector<float> hit[3];                        // what was counted at each pixel of the scope: red, green, blue
    for (auto& v : hit) v.assign(size_t(W) * H, 0);
    const auto add = [&](int channel, int x, int y, float n = 1) { hit[channel][size_t(std::clamp(y, 0, H - 1)) * W + std::clamp(x, 0, W - 1)] += n; };
    std::vector<int> counts[3];
    for (auto& v : counts) v.assign(256, 0);
    int samples = 0;
    for (int y = 0; y < img.height(); y += step) {
        const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); x += step, ++samples) {
            const QRgb c = line[x];
            const int rgb[] = {qRed(c), qGreen(c), qBlue(c)};
            if (kind == Scope::Waveform) {
                const int yy = (255 - luma(c)) * (H - 1) / 255, xx = x * W / img.width();
                for (int k = 0; k < 3; ++k) add(k, xx, yy);
            } else if (kind == Scope::Parade) {
                for (int k = 0; k < 3; ++k) add(k, (k * W + x * (W - 6) / img.width()) / 3 + k, (255 - rgb[k]) * (H - 1) / 255);
            } else if (kind == Scope::Histogram) {
                for (int k = 0; k < 3; ++k) ++counts[k][rgb[k]];
            } else {
                const double l = luma(c), cb = (rgb[2] - l) / 1.8556, cr = (rgb[0] - l) / 1.5748;   // -127.5 .. 127.5
                const double r = std::min(W, H) / 2.0 - 2;
                const int xx = int(W / 2.0 + cb / 127.5 * r), yy = int(H / 2.0 - cr / 127.5 * r);
                const float top = std::max({rgb[0], rgb[1], rgb[2], 1});
                for (int k = 0; k < 3; ++k) add(k, xx, yy, 0.25f + rgb[k] / top);
            }
        }
    }
    if (kind == Scope::Histogram) {
        for (auto& v : counts) {                      // a picture with few colours is all spikes: average 5 neighbours
            const std::vector<int> o = v;
            for (int i = 1; i < 255; ++i) { int sum = 0; for (int k = -2; k <= 2; ++k) sum += o[std::clamp(i + k, 1, 254)]; v[i] = sum / 5; }
        }
        int most = 1;
        for (const auto& v : counts) for (int i = 1; i < 255; ++i) most = std::max(most, v[i]);   // pure black and white may be cut off
        for (int x = 0; x < W; ++x)
            for (int k = 0; k < 3; ++k) {
                const int bar = std::min(H, int(std::lround(double(counts[k][x * 255 / (W - 1)]) * (H - 2) / most)));
                for (int y = H - bar; y < H; ++y) add(k, x, y, 1e6f);
            }
    }
    const float gain = fine ? 1 : float(W) * H / std::max(1, samples) * 0.5f;
    for (int y = 0; y < H; ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(plot.scanLine(y));
        for (int x = 0; x < W; ++x) {
            const size_t i = size_t(y) * W + x;
            if (hit[0][i] + hit[1][i] + hit[2][i] == 0) continue;
            int v[3];
            for (int k = 0; k < 3; ++k) v[k] = int(230 * (1 - std::exp(-hit[k][i] * gain)));
            o[x] = qRgb(std::max(v[0], qRed(o[x])), std::max(v[1], qGreen(o[x])), std::max(v[2], qBlue(o[x])));
        }
    }
    QPainter p(&out);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(out.rect(), plot);
    grid(p, kind, size.width(), size.height());
    return out;
}

ScopeView::ScopeView(QWidget* parent) : QWidget(parent) {
    setFixedSize(260, 180);
    setCursor(Qt::PointingHandCursor);
    setToolTip("Click for the next scope: brightness, red / green / blue, colour circle, histogram");
    later.setSingleShot(true);
    later.setInterval(100);
    connect(&later, &QTimer::timeout, this, [this] { refresh(); });
}

void ScopeView::setPicture(const QImage& img) {
    picture = img;
    if (isVisible() && !later.isActive()) later.start();
}

void ScopeView::refresh() {
    if (isVisible()) drawn = renderScope(picture, scope, size());
    update();
}

void ScopeView::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    scope = Scope((int(scope) + 1) % 4);
    refresh();
}

void ScopeView::paintEvent(QPaintEvent*) {
    static const char* const names[] = {"Brightness", "Red / green / blue", "Colour circle", "Histogram"};
    QPainter p(this);
    p.drawImage(0, 0, drawn);
    p.setPen(theme::t1);
    p.drawText(rect().adjusted(6, 4, -6, -4), Qt::AlignLeft | Qt::AlignTop, names[int(scope)]);
}
