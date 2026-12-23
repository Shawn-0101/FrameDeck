#include "keypanel.h"
#include "theme.h"
#include <QComboBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace {
struct Value { const char* name; double lo, hi, k; const char* unit; };   // limits; shown = value * k
const Value kNames[KeyPanel::kValues] = {{"Position X", -1, 1, 100, " %"}, {"Position Y", -1, 1, 100, " %"}, {"Scale", 0.1, 4, 100, " %"},
                                         {"Rotation", -180, 180, 1, "°"}, {"Opacity", 0, 1, 100, " %"}, {"Volume", 0, 2, 100, " %"}};
}

KeyPanel::KeyPanel(Timeline* t, QWidget* parent) : QWidget(parent), tl(t) {
    setFixedHeight(132);
    setToolTip("Drag a diamond to change its time and value. Double-click adds or removes one.");
    box = new QComboBox(this);
    box->setObjectName("keyValue");
    for (const Value& v : kNames) box->addItem(v.name);
    box->setCurrentIndex(which);
    box->setFocusPolicy(Qt::NoFocus);
    box->setGeometry(8, 8, 120, 28);
    connect(box, &QComboBox::currentIndexChanged, this, [this](int i) { which = i; update(); });
}

void KeyPanel::showClip(int index) { if (held < 0) idx = index; update(); }
void KeyPanel::setPlayhead(double t) { ph = t; if (isVisible()) update(); }
void KeyPanel::setValue(int w) { box->setCurrentIndex(w); }

Clip* KeyPanel::clip() const {
    if (idx < 0 || idx >= int(tl->clips.size())) return nullptr;
    Clip& c = tl->clips[idx];
    return tl->tracks[c.track].locked || (!c.visual() && which != 5) ? nullptr : &c;
}

double& KeyPanel::value(Keyframe& k) const {
    double* const v[] = {&k.tf.x, &k.tf.y, &k.tf.scale, &k.tf.rotation, &k.tf.opacity, &k.volume};
    return *v[which];
}

std::pair<double, double> KeyPanel::span() const {
    if (held >= 0) return frozen;
    const Clip* c = clip();
    double lo = 1e18, hi = -1e18;
    if (c) {
        Keyframe own; own.tf = c->tf; own.volume = c->volume;
        if (c->keys.empty()) lo = hi = value(own);
        for (const Keyframe& k : c->keys) { lo = std::min(lo, value(k)); hi = std::max(hi, value(k)); }
    }
    const Value& v = kNames[which];
    const double pad = std::max((hi - lo) * 0.25, (v.hi - v.lo) * 0.05);
    return {std::max(v.lo, lo - pad), std::min(v.hi, hi + pad)};
}

QRectF KeyPanel::area() const { return QRectF(140, 12, std::max(10, width() - 152), height() - 24); }

QPointF KeyPanel::at(const Keyframe& k) const {
    const Clip* c = clip();
    const auto [lo, hi] = span();
    const QRectF a = area();
    return {a.left() + (c ? k.t / std::max(1e-6, c->length()) : 0) * a.width(), a.bottom() - (value(k) - lo) / std::max(1e-9, hi - lo) * a.height()};
}

int KeyPanel::under(QPointF p) const {
    if (const Clip* c = clip())
        for (size_t i = 0; i < c->keys.size(); ++i)
            if (c->keys[i].t <= c->length() + 1e-6 && QLineF(at(c->keys[i]), p).length() < 9) return int(i);
    return -1;
}

void KeyPanel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), theme::bg1);
    const QRectF a = area();
    p.setPen(Qt::NoPen);
    p.setBrush(theme::bg0);
    p.drawRoundedRect(a.adjusted(-6, -6, 6, 6), theme::kRadius, theme::kRadius);
    const Clip* c = clip();
    if (!c) {
        p.setPen(theme::t2);
        p.drawText(a, Qt::AlignCenter, "Select a clip on an unlocked track");
        return;
    }
    const auto sampled = [&](double u) {
        Keyframe k;
        k.t = u;
        k.tf = c->tfAt(c->start + u);
        k.volume = c->volumeAt(c->start + u);
        return at(k);
    };
    QPainterPath path(sampled(0));
    for (int i = 1; i <= 120; ++i) path.lineTo(sampled(c->length() * i / 120));
    p.setPen(QPen(theme::accent, 2));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    const auto [lo, hi] = span();
    const Value& v = kNames[which];
    p.setPen(theme::t2);
    p.drawText(QRectF(8, a.top() + 32, 120, 16), Qt::AlignRight, QString::number(hi * v.k, 'f', 0) + v.unit);
    p.drawText(QRectF(8, a.bottom() - 14, 120, 16), Qt::AlignRight, QString::number(lo * v.k, 'f', 0) + v.unit);
    if (ph >= c->start && ph <= c->end()) {
        const double x = a.left() + (ph - c->start) / c->length() * a.width();
        p.setPen(QPen(theme::t0, 1));
        p.drawLine(QPointF(x, a.top() - 6), QPointF(x, a.bottom() + 6));
    }
    for (size_t i = 0; i < c->keys.size(); ++i) {
        if (c->keys[i].t > c->length() + 1e-6) continue;
        const QPointF m = at(c->keys[i]);
        p.setPen(QPen(theme::bg0, 1));
        p.setBrush(int(i) == held ? theme::t0 : theme::accent);
        p.drawPolygon(QPolygonF({m + QPointF(0, -7), m + QPointF(7, 0), m + QPointF(0, 7), m + QPointF(-7, 0)}));
        if (int(i) == held) {
            p.setPen(theme::t0);
            p.drawText(m + QPointF(10, -8), QString::number(value(c->keys[i]) * v.k, 'f', which == 3 ? 0 : 1) + v.unit);
        }
    }
    if (c->keys.empty()) { p.setPen(theme::t2); p.drawText(a, Qt::AlignCenter, "No keyframes. Double-click to add one."); }
}

void KeyPanel::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || !clip()) return;
    const int k = under(e->position());
    moved = false;
    if (k >= 0) { frozen = span(); held = k; before = *tl; update(); return; }
    const QRectF a = area();
    if (seek && a.adjusted(-6, -6, 6, 6).contains(e->position()))
        seek(clip()->start + std::clamp((e->position().x() - a.left()) / a.width(), 0.0, 1.0) * clip()->length());
}

void KeyPanel::mouseMoveEvent(QMouseEvent* e) {
    Clip* c = clip();
    if (held < 0 || !c || held >= int(c->keys.size())) return;
    const QRectF a = area();
    Keyframe& k = c->keys[held];
    const double gap = 0.5 / tl->fps;                 // two keyframes never share a frame
    const double lo = held ? c->keys[held - 1].t + gap : 0, hi = std::min(c->length(), held + 1 < int(c->keys.size()) ? c->keys[held + 1].t - gap : c->length());
    k.t = std::clamp((e->position().x() - a.left()) / a.width() * c->length(), lo, std::max(lo, hi));
    value(k) = std::clamp(frozen.first + (a.bottom() - e->position().y()) / a.height() * (frozen.second - frozen.first), kNames[which].lo, kNames[which].hi);
    moved = true;
    update();
    if (changed) changed();
}

void KeyPanel::mouseReleaseEvent(QMouseEvent*) {
    if (held < 0) return;
    held = -1;
    if (moved && commit) commit(std::move(before));
    if (moved && changed) changed();
    update();
}

void KeyPanel::mouseDoubleClickEvent(QMouseEvent* e) {
    Clip* c = clip();
    const QRectF a = area();
    if (!c || e->button() != Qt::LeftButton || !a.adjusted(-6, -6, 6, 6).contains(e->position())) return;
    Timeline b = *tl;
    if (const int i = under(e->position()); i >= 0) {
        if (c->keys.size() == 1) { c->tf = c->keys[0].tf; c->volume = c->keys[0].volume; }   // the last one leaves its values
        c->keys.erase(c->keys.begin() + i);
    } else {
        Keyframe k;
        k.t = std::clamp((e->position().x() - a.left()) / a.width(), 0.0, 1.0) * c->length();
        for (const Keyframe& o : c->keys) if (std::abs(o.t - k.t) < 0.5 / tl->fps) return;
        k.tf = c->tfAt(c->start + k.t);
        k.volume = c->volumeAt(c->start + k.t);
        c->keys.insert(std::upper_bound(c->keys.begin(), c->keys.end(), k.t, [](double t, const Keyframe& o) { return t < o.t; }), k);
    }
    if (commit) commit(std::move(b));
    if (changed) changed();
    update();
}
