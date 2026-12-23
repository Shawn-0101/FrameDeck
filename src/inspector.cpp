#include "inspector.h"
#include "theme.h"
#include <QtWidgets>
#include <algorithm>
#include <cmath>
#include <set>

#define REF(e) [this](bool) -> double& { return e; }
// Animated fields: the keyframe at the playhead when the clip has keys, else the clip's own value.
#define TFREF(f) [this](bool w) -> double& { return tfTarget(w).f; }

namespace {
// Text box that tells us when the user is done typing.
struct TextEdit : QPlainTextEdit {
    std::function<void()> onBlur;
    void focusOutEvent(QFocusEvent* e) override { QPlainTextEdit::focusOutEvent(e); if (onBlur) onBlur(); }
};

// The speed curve of a clip: time in the source from left to right, speed from 0.1x (bottom) to 10x (top).
// Drag a point; double-click adds one, or removes the one under the mouse. The ends stay at the edges.
class CurveEdit : public QWidget {
public:
    std::vector<SpeedPoint> points;                // s = 0..1
    std::function<void()> changed;                 // at the end of a gesture
    explicit CurveEdit(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedHeight(110);
        setObjectName("speedCurve");
        setToolTip("Drag the points up for faster, down for slower. Double-click adds or removes a point.");
    }
    QPointF at(const SpeedPoint& p) const { return {8 + p.s * (width() - 16), 8 + (1 - std::log10(p.v)) / 2 * (height() - 16)}; }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(theme::bg1);
        p.drawRoundedRect(rect(), theme::kRadius, theme::kRadius);
        p.setPen(QPen(theme::bg3, 1, Qt::DashLine));
        p.drawLine(8, height() / 2, width() - 8, height() / 2);
        p.setPen(theme::t2);
        p.drawText(rect().adjusted(10, 4, -10, -4), Qt::AlignRight | Qt::AlignTop, "10x");
        p.drawText(rect().adjusted(10, 4, -10, -4), Qt::AlignRight | Qt::AlignBottom, "0.1x");
        QPainterPath path;
        for (size_t i = 0; i < points.size(); ++i) {
            if (!i) { path.moveTo(at(points[0])); continue; }
            for (int k = 1; k <= 12; ++k) {
                const SpeedPoint &a = points[i - 1], &b = points[i];
                path.lineTo(at({a.s + (b.s - a.s) * k / 12, a.v + (b.v - a.v) * k / 12}));
            }
        }
        p.setPen(QPen(theme::accent, 2));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
        for (size_t i = 0; i < points.size(); ++i) {
            p.setPen(QPen(theme::bg0, 1));
            p.setBrush(int(i) == held ? theme::t0 : theme::accent);
            p.drawEllipse(at(points[i]), 5, 5);
        }
    }
    void mousePressEvent(QMouseEvent* e) override { held = under(e->position()); moved = false; update(); }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (held < 0) return;
        const QPointF q = e->position();
        SpeedPoint& p = points[held];
        p.v = std::clamp(std::pow(10, 1 - 2 * (q.y() - 8) / (height() - 16)), 0.1, 10.0);
        if (held > 0 && held + 1 < int(points.size()))
        {
            const double a = points[held - 1].s, b = points[held + 1].s, gap = std::min(0.01, (b - a) / 3);
            p.s = std::clamp((q.x() - 8) / (width() - 16), a + gap, b - gap);
        }
        moved = true;
        update();
    }
    void mouseReleaseEvent(QMouseEvent*) override {
        held = -1;
        update();
        if (moved && changed) changed();
        moved = false;
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override {
        const int i = under(e->position());
        if (i > 0 && i + 1 < int(points.size())) points.erase(points.begin() + i);
        else if (i < 0 && points.size() < 20) {
            const double s = std::clamp((e->position().x() - 8) / (width() - 16), 0.0, 1.0);
            const auto next = std::upper_bound(points.begin(), points.end(), s, [](double x, const SpeedPoint& p) { return x < p.s; });
            if (next == points.begin() || next == points.end() || s - (next - 1)->s < 0.01 || next->s - s < 0.01) return;
            const SpeedPoint a = *(next - 1), b = *next;
            points.insert(next, {s, a.v + (b.v - a.v) * (s - a.s) / (b.s - a.s)});
        } else return;
        update();
        if (changed) changed();
    }
private:
    int under(QPointF q) const {
        for (size_t i = 0; i < points.size(); ++i) if (QLineF(at(points[i]), q).length() < 9) return int(i);
        return -1;
    }
    int held = -1;
    bool moved = false;
};

// Sections the user folded stay folded when the panel is rebuilt for another clip.
std::set<QString>& folded() { static std::set<QString> s; return s; }

// Right-pointing chevron turned toward "down" as the section opens (open: 0..1).
QIcon chevron(double open) {
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(8, 8);
    p.rotate(90 * open);
    p.translate(-8, -8);
    QPen pen(theme::t1, 1.5);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.drawPolyline(QPolygonF({{6, 4}, {10, 8}, {6, 12}}));
    return QIcon(pm);
}

// kind: 0 outlined diamond, 1 filled diamond, 2 left arrow, 3 right arrow.
QIcon keyIcon(int kind) {
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QPolygonF poly;
    if (kind < 2) poly = QPolygonF({{8, 2}, {14, 8}, {8, 14}, {2, 8}});
    else if (kind == 2) poly = QPolygonF({{10, 4}, {5, 8}, {10, 12}});
    else poly = QPolygonF({{6, 4}, {11, 8}, {6, 12}});
    QPen pen(kind < 2 ? theme::accent : theme::t1, 1.5);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(kind == 1 ? QBrush(theme::accent) : kind > 1 ? QBrush(theme::t1) : Qt::NoBrush);
    p.drawPolygon(poly);
    return QIcon(pm);
}

struct Canvas { const char* name; int w, h; };
const Canvas kCanvas[] = {{"16:9", 1920, 1080}, {"9:16", 1080, 1920}, {"1:1", 1080, 1080},
                          {"4:5", 1080, 1350}, {"4:3", 1440, 1080}, {"21:9", 2560, 1080}};
const double kFps[] = {24, 25, 30, 50, 60};

bool sameLook(const ColorAdjust& a, const ColorAdjust& b) {
    return a.brightness == b.brightness && a.contrast == b.contrast && a.saturation == b.saturation && a.temperature == b.temperature;
}

QComboBox* addCombo(QGridLayout* g, const QString& label, const QString& name, const QStringList& items, int cur) {
    auto* c = new QComboBox;
    c->setObjectName(name);
    c->addItems(items);
    c->setCurrentIndex(cur);
    int r = g->rowCount();
    g->addWidget(new QLabel(label), r, 0);
    g->addWidget(c, r, 1, 1, 2);
    return c;
}

QCheckBox* addCheck(QGridLayout* g, const QString& label, const QString& name, bool on) {
    auto* c = new QCheckBox(label);
    c->setObjectName(name);
    c->setChecked(on);
    g->addWidget(c, g->rowCount(), 0, 1, 3);
    return c;
}

void restoreFolds(QWidget* w) {
    for (auto* t : w->findChildren<QPushButton*>("sectionHead"))
        if (folded().count(t->property("title").toString())) {
            t->setProperty("instant", true);
            t->click();
            t->setProperty("instant", false);
        }
}
}  // namespace

Inspector::Inspector(Timeline* t, QWidget* parent) : QWidget(parent), tl(t) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    lay->addWidget(scroll);
    setMinimumWidth(414);
    showClip(-1);
}

Clip& Inspector::clip() {
    static Clip none;   // the clip list can change under us for a moment; never crash on it
    return idx >= 0 && idx < int(tl->clips.size()) ? tl->clips[idx] : none;
}

bool Inspector::locked() {
    return idx >= 0 && idx < int(tl->clips.size()) && tl->tracks[tl->clips[idx].track].locked;
}

void Inspector::edit(const std::function<void()>& f) {
    if (locked()) return;
    Timeline before = *tl;
    f();
    syncKeys();
    emit changed();
    if (commit) commit(std::move(before));
}

int Inspector::keyIndex() {
    const Clip& c = clip();
    const double rel = ph - c.start, half = 0.5 / tl->fps;
    for (size_t i = 0; i < c.keys.size(); ++i)
        if (std::abs(c.keys[i].t - rel) <= half) return int(i);
    return -1;
}

// The keyframe at or before the playhead whose curve leads to a next keyframe, -1 = none.
int Inspector::segmentKey() {
    const Clip& c = clip();
    const double rel = ph - c.start + 0.5 / tl->fps;
    int k = -1;
    for (size_t i = 0; i < c.keys.size(); ++i) if (c.keys[i].t <= rel) k = int(i);
    return k >= 0 && k + 1 < int(c.keys.size()) ? k : -1;
}

void Inspector::setCurve(int preset) {
    const int k = segmentKey();
    if (k < 0 || preset < 0 || preset >= int(std::size(kKeyEases))) return;
    edit([&] { clip().keys[k].ease1 = kKeyEases[preset].ease1; clip().keys[k].ease2 = kKeyEases[preset].ease2; });
}

// The keyframe at the playhead; a new one starts from the value shown there, so nothing jumps.
Keyframe& Inspector::ensureKey() {
    Clip& c = clip();
    if (const int i = keyIndex(); i >= 0) return c.keys[i];
    Keyframe k;
    k.t = std::clamp(ph - c.start, 0.0, c.length());
    k.tf = c.tfAt(c.start + k.t);
    k.volume = c.volumeAt(c.start + k.t);
    auto at = std::upper_bound(c.keys.begin(), c.keys.end(), k.t, [](double v, const Keyframe& e) { return v < e.t; });
    return *c.keys.insert(at, k);
}

Transform& Inspector::tfTarget(bool write) {
    Clip& c = clip();
    if (c.keys.empty()) return c.tf;
    if (write) return ensureKey().tf;
    return scratchTf = c.tfAt(ph);
}

double& Inspector::volTarget(bool write) {
    Clip& c = clip();
    if (c.keys.empty()) return c.volume;
    if (write) return ensureKey().volume;
    return scratchVol = c.volumeAt(ph);
}

void Inspector::toggleKey() {
    edit([this] {
        Clip& c = clip();
        const int i = keyIndex();
        if (i < 0) { ensureKey(); return; }
        if (c.keys.size() == 1) { c.tf = c.keys[0].tf; c.volume = c.keys[0].volume; }   // last key: its value becomes the constant
        c.keys.erase(c.keys.begin() + i);
    });
}

bool Inspector::toggleKeyframe() {
    const Clip& c = clip();
    const double rel = ph - c.start, half = 0.5 / tl->fps;
    if (idx < 0 || locked() || rel < -half || rel > c.length() + half) return false;
    toggleKey();
    return true;
}

bool Inspector::jumpKey(int dir) {
    const Clip& c = clip();
    const double rel = ph - c.start, half = 0.5 / tl->fps;
    const Keyframe* best = nullptr;
    for (const Keyframe& k : c.keys)
        if (dir < 0 ? k.t < rel - half && (!best || k.t > best->t) : k.t > rel + half && (!best || k.t < best->t)) best = &k;
    if (best) emit seekRequested(c.start + best->t);
    return best;
}

QWidget* Inspector::openSection(const QString& title) {
    for (auto* t : scroll->widget()->findChildren<QPushButton*>("sectionHead")) {
        if (t->property("title").toString() != title) continue;
        if (folded().count(title)) {
            t->setProperty("instant", true);
            t->click();
            t->setProperty("instant", false);
        }
        scroll->ensureWidgetVisible(t);
        return t->parentWidget();
    }
    return nullptr;
}

void Inspector::syncKeys() {
    for (auto& f : keySync) f();
}

void Inspector::setPlayhead(double t) {
    ph = t;
    syncKeys();
    if (!clip().keys.empty()) for (auto& f : valueSync) f();
}

bool Inspector::setTiming(const std::function<void(Clip&)>& f) {
    Clip t = clip();
    f(t);
    const bool packed = tl->magnetMain && t.track == 0;
    if (!packed && tl->overlaps(t.track, t.start, t.end(), idx)) return false;
    edit([&] {
        const std::vector<int> ride = tl->riders(tl->starts());
        clip() = t;
        if (packed) tl->packMain(true, ride);
    });
    return true;
}

// A card with a clickable header (chevron, title, Reset) and a body that folds: height + opacity, 180 ms.
// Callers add their rows to the returned grid.
QGridLayout* Inspector::section(QVBoxLayout* v, const QString& title, std::function<void()> reset, bool animated) {
    auto* box = new QGroupBox;
    box->setObjectName(title);
    auto* outer = new QVBoxLayout(box);
    outer->setContentsMargins(12, 8, 12, 12);
    outer->setSpacing(8);
    auto* head = new QHBoxLayout;
    auto* toggle = new QPushButton(title);
    toggle->setObjectName("sectionHead");
    toggle->setProperty("flat", true);
    toggle->setProperty("title", title);
    toggle->setIcon(chevron(1));
    toggle->setCursor(Qt::PointingHandCursor);
    auto* b = new QPushButton("Reset");
    b->setObjectName("reset" + title);
    b->setProperty("flat", true);
    head->addWidget(toggle, 1);
    if (animated) {   // previous keyframe, add / remove at the playhead, next keyframe
        const auto mk = [&](const char* name, const char* tip) {
            auto* k = new QPushButton;
            k->setObjectName(name + title);
            k->setProperty("flat", true);
            k->setToolTip(tip);
            k->setFixedSize(24, 24);
            k->setCursor(Qt::PointingHandCursor);
            head->addWidget(k);
            return k;
        };
        auto* prev = mk("prevKey", "Previous keyframe");
        auto* dia = mk("keyDiamond", "Add or remove a keyframe at the playhead");
        auto* next = mk("nextKey", "Next keyframe");
        auto* curve = new QComboBox;
        curve->setObjectName("keyCurve" + title);
        curve->setToolTip("Speed curve from the keyframe at or before the playhead to the next one");
        curve->setPlaceholderText("Curve");
        for (const KeyEase& e : kKeyEases) curve->addItem(e.name);
        head->addWidget(curve);
        connect(curve, &QComboBox::activated, this, [this](int i) { setCurve(i); });
        prev->setIcon(keyIcon(2));
        next->setIcon(keyIcon(3));
        connect(dia, &QPushButton::clicked, this, [this] { toggleKey(); });
        connect(prev, &QPushButton::clicked, this, [this] { jumpKey(-1); });
        connect(next, &QPushButton::clicked, this, [this] { jumpKey(1); });
        keySync.push_back([=] {
            const Clip& c = clip();
            const double rel = ph - c.start, half = 0.5 / tl->fps;
            const bool on = keyIndex() >= 0;
            dia->setProperty("filled", on);
            dia->setIcon(keyIcon(on));
            dia->setEnabled(!locked() && rel >= -half && rel <= c.length() + half);
            const int seg = segmentKey(), presets = int(std::size(kKeyEases));
            int shown = -1;
            for (int i = 0; seg >= 0 && i < presets; ++i)
                if (std::abs(c.keys[seg].ease1 - kKeyEases[i].ease1) < 1e-9 && std::abs(c.keys[seg].ease2 - kKeyEases[i].ease2) < 1e-9) shown = i;
            QSignalBlocker bl(curve);
            if (seg >= 0 && shown < 0) { if (curve->count() == presets) curve->addItem("Custom"); shown = presets; }
            else if (curve->count() > presets) curve->removeItem(presets);
            curve->setCurrentIndex(shown);
            curve->setEnabled(seg >= 0 && !locked());
            prev->setEnabled(std::any_of(c.keys.begin(), c.keys.end(), [=](const Keyframe& k) { return k.t < rel - half; }));
            next->setEnabled(std::any_of(c.keys.begin(), c.keys.end(), [=](const Keyframe& k) { return k.t > rel + half; }));
        });
        keySync.back()();
    }
    head->addWidget(b);
    outer->addLayout(head);
    auto* body = new QWidget;
    auto* g = new QGridLayout(body);
    g->setContentsMargins(0, 0, 0, 0);
    g->setSpacing(8);
    g->setColumnStretch(1, 1);
    outer->addWidget(body);
    connect(b, &QPushButton::clicked, this, [reset] { reset(); });

    auto* fx = new QGraphicsOpacityEffect(body);
    fx->setEnabled(false);
    body->setGraphicsEffect(fx);
    auto* anim = new QVariantAnimation(box);
    auto open = std::make_shared<double>(1.0);     // 0 folded .. 1 open; the animation retargets from here
    auto full = std::make_shared<int>(0);
    auto show = [=](double x) {
        *open = x;
        body->setMaximumHeight(x >= 1 ? QWIDGETSIZE_MAX : int(*full * x));
        fx->setEnabled(x > 0 && x < 1);
        fx->setOpacity(x);
        body->setVisible(x > 0);
        toggle->setIcon(chevron(x));
    };
    connect(anim, &QVariantAnimation::valueChanged, box, [show](const QVariant& x) { show(x.toDouble()); });
    connect(toggle, &QPushButton::clicked, box, [=] {
        const bool opening = *open < 0.5 || (anim->state() == QAbstractAnimation::Running && anim->endValue().toDouble() < 0.5);
        if (opening) folded().erase(title); else folded().insert(title);
        const bool instant = theme::reducedMotion() || toggle->property("instant").toBool();
        anim->stop();
        if (instant) { show(opening); return; }
        if (*open >= 1 || *open <= 0) *full = body->sizeHint().height();
        anim->setStartValue(*open);
        anim->setEndValue(opening ? 1.0 : 0.0);
        anim->setDuration(opening ? 180 : 140);
        anim->setEasingCurve(theme::easeOut());
        anim->start();
    });
    v->addWidget(box);
    return g;
}

// Slider + spin box for one number. The UI shows model value * k.
void Inspector::slider(QGridLayout* g, const QString& label, const QString& name, Ref ref,
                       double lo, double hi, double step, double k, const QString& unit) {
    auto* s = new QSlider(Qt::Horizontal);
    s->setObjectName(name + "Slider");
    auto* b = new QDoubleSpinBox;
    b->setObjectName(name + "Spin");
    b->setRange(lo, hi);
    b->setSingleStep(step);
    b->setDecimals(step >= 1 ? 0 : step >= 0.1 ? 1 : 2);
    b->setSuffix(unit);
    b->setKeyboardTracking(false);   // typing commits on Enter / focus out, arrows commit per step
    b->setValue(ref(false) * k);
    s->setRange(0, qRound((hi - lo) / step));
    s->setValue(qRound((b->value() - lo) / step));
    int r = g->rowCount();
    g->addWidget(new QLabel(label), r, 0);
    g->addWidget(s, r, 1);
    g->addWidget(b, r, 2);

    connect(s, &QSlider::sliderPressed, this, [this] { pending = *tl; });
    connect(s, &QSlider::valueChanged, this, [=](int v) {
        const double ui = lo + v * step;
        { QSignalBlocker bl(b); b->setValue(ui); }
        if (pending) { ref(true) = ui / k; syncKeys(); emit changed(); }
        else edit([&] { ref(true) = ui / k; });      // keyboard / wheel / click on the groove
    });
    connect(s, &QSlider::sliderReleased, this, [this] {
        if (!pending) return;
        Timeline before = std::move(*pending);
        pending.reset();
        if (commit) commit(std::move(before));
    });
    connect(b, &QDoubleSpinBox::valueChanged, this, [=](double v) {
        { QSignalBlocker bl(s); s->setValue(qRound((v - lo) / step)); }
        edit([&] { ref(true) = v / k; });
    });
    valueSync.push_back([=] {                        // the playhead moved: show the animated value
        const double ui = ref(false) * k;
        QSignalBlocker b1(s), b2(b);
        b->setValue(ui);
        s->setValue(qRound((ui - lo) / step));
    });
}

void Inspector::colorButton(QGridLayout* g, const QString& label, const QString& name,
                            std::function<QColor&()> ref, bool alpha) {
    auto* b = new QPushButton;
    b->setObjectName(name);
    auto paint = [=] {
        const QColor c = ref();
        b->setText(alpha && c.alpha() == 0 ? "None" : c.name());
        b->setStyleSheet(QString("background: rgba(%1,%2,%3,%4); color: %5;")
                         .arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha())
                         .arg(c.lightness() > 128 && c.alpha() > 0 ? "black" : "white"));
    };
    paint();
    int r = g->rowCount();
    g->addWidget(new QLabel(label), r, 0);
    g->addWidget(b, r, 1, 1, 2);
    connect(b, &QPushButton::clicked, this, [=] {
        QColor c = QColorDialog::getColor(ref(), this, label, alpha ? QColorDialog::ShowAlphaChannel : QColorDialog::ColorDialogOptions());
        if (!c.isValid()) return;
        edit([&] { ref() = c; });
        paint();
    });
}

void Inspector::showClip(int index) {
    if (pending) {                                   // typing in progress: close that undo step first
        Timeline before = std::move(*pending);
        pending.reset();
        if (commit) commit(std::move(before));
    }
    idx = index >= 0 && index < int(tl->clips.size()) ? index : -1;
    keySync.clear();
    valueSync.clear();
    if (QWidget* old = scroll->takeWidget()) { old->setParent(nullptr); old->deleteLater(); }   // may run inside its own slot

    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    auto* title = new QLabel;
    title->setStyleSheet("font-weight: 600; font-size: 11pt;");
    v->addWidget(title);
    // A reset button rebuilds the panel so every control shows the new values.
    auto resetWith = [this](std::function<void()> f) { return [this, f] { edit(f); showClip(idx); }; };

    if (idx < 0) {
        title->setText("Project");
        auto* g = section(v, "Canvas", resetWith([this] {
            tl->width = 1920; tl->height = 1080; tl->fps = 30; tl->background = Qt::black;
        }));
        int cur = -1;
        QStringList names;
        for (int i = 0; i < 6; ++i) {
            names << QString("%1  (%2 x %3)").arg(kCanvas[i].name).arg(kCanvas[i].w).arg(kCanvas[i].h);
            if (kCanvas[i].w == tl->width && kCanvas[i].h == tl->height) cur = i;
        }
        auto* c = addCombo(g, "Canvas size", "canvasPreset", names, cur);
        connect(c, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i >= 0) edit([&] { tl->width = kCanvas[i].w; tl->height = kCanvas[i].h; });
        });
        QStringList fps;
        int fi = -1;
        for (int i = 0; i < 5; ++i) { fps << QString::number(kFps[i]) + " frames/s"; if (kFps[i] == tl->fps) fi = i; }
        auto* f = addCombo(g, "Frame rate", "fps", fps, fi);
        connect(f, &QComboBox::currentIndexChanged, this, [this](int i) { if (i >= 0) edit([&] { tl->fps = kFps[i]; }); });
        colorButton(g, "Background colour", "background", [this]() -> QColor& { return tl->background; }, false);
        v->addStretch();
        scroll->setWidget(w);
        restoreFolds(w);
        return;
    }

    const Clip& c = clip();
    const bool text = c.kind == ClipKind::Text, audio = c.kind == ClipKind::Audio, adjust = c.kind == ClipKind::Adjust, compound = c.kind == ClipKind::Compound;
    title->setText(adjust ? "Adjustment layer" : compound ? "Compound clip" : text ? "Text clip" : audio ? "Audio clip" : c.kind == ClipKind::Image ? "Image clip" : "Video clip");

    if (text) {
        auto* g = section(v, "Text", resetWith([this] { clip().style = TextStyle{}; }));
        auto* te = new TextEdit;
        te->setObjectName("text");
        te->setPlainText(c.text);
        te->setFixedHeight(70);
        g->addWidget(te, g->rowCount(), 0, 1, 3);
        connect(te, &QPlainTextEdit::textChanged, this, [this, te] {
            if (!pending) pending = *tl;
            clip().text = te->toPlainText();
            emit changed();
        });
        te->onBlur = [this] {
            if (!pending) return;
            Timeline before = std::move(*pending);
            pending.reset();
            if (commit) commit(std::move(before));
        };
        auto* f = new QFontComboBox;
        f->setObjectName("font");
        f->setCurrentFont(QFont(c.style.font));
        int r = g->rowCount();
        g->addWidget(new QLabel("Font"), r, 0);
        g->addWidget(f, r, 1, 1, 2);
        connect(f, &QFontComboBox::currentFontChanged, this, [this](const QFont& ft) { edit([&] { clip().style.font = ft.family(); }); });
        slider(g, "Size (% of height)", "textSize", REF(clip().style.size), 1, 30, 0.5, 100, " %");
        colorButton(g, "Text colour", "textColor", [this]() -> QColor& { return clip().style.color; }, false);
        auto* bold = addCheck(g, "Bold", "bold", c.style.bold);
        connect(bold, &QCheckBox::toggled, this, [this](bool on) { edit([&] { clip().style.bold = on; }); });
        colorButton(g, "Outline colour", "outlineColor", [this]() -> QColor& { return clip().style.outline; }, false);
        slider(g, "Outline width", "outlineWidth", REF(clip().style.outlineWidth), 0, 2, 0.1, 100, " %");
        colorButton(g, "Background box", "boxColor", [this]() -> QColor& { return clip().style.box; }, true);
    }

    if (adjust) {
        auto* g = section(v, "Adjustment", resetWith([this] { tfTarget(true).opacity = 1; }), true);
        slider(g, "Strength", "opacity", TFREF(opacity), 0, 100, 1, 100, " %");
        auto* note = new QLabel("Colour, effects and mask change everything below this clip.");
        note->setWordWrap(true);
        g->addWidget(note, g->rowCount(), 0, 1, -1);
    }

    if (!audio && !adjust) {
        auto* g = section(v, "Transform", resetWith([this] {
            Transform& t = tfTarget(true);
            t.x = t.y = t.rotation = 0; t.scale = t.opacity = 1;
            clip().blend = Blend::Normal;
        }), true);
        slider(g, "Position X (% of width)", "x", TFREF(x), -100, 100, 0.5, 100, " %");
        slider(g, "Position Y (% of height)", "y", TFREF(y), -100, 100, 0.5, 100, " %");
        slider(g, "Scale", "scale", TFREF(scale), 10, 400, 1, 100, " %");
        slider(g, "Rotation", "rotation", TFREF(rotation), -180, 180, 1, 1, " degrees");
        slider(g, "Opacity", "opacity", TFREF(opacity), 0, 100, 1, 100, " %");
        auto* bl = addCombo(g, "Blend", "blend", {"Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten", "Add", "Difference"}, int(c.blend));
        connect(bl, &QComboBox::currentIndexChanged, this, [this](int i) { if (i >= 0) edit([&] { clip().blend = Blend(i); }); });
    }

    if (!audio && !adjust) {
        auto* g = section(v, "Animation", resetWith([this] { clip().anim = ClipAnim{}; }));
        QStringList names{"None", "Fade", "Slide left", "Slide right", "Slide up", "Slide down", "Zoom", "Pop", "Spin", "Wipe"};
        if (text) names << "Typewriter";             // index == int(Anim)
        const auto row = [&](const char* label, const char* name, Anim ClipAnim::*kind, double ClipAnim::*dur) {
            auto* combo = addCombo(g, label, name, names, int(c.anim.*kind));
            auto* spin = new QDoubleSpinBox;
            spin->setObjectName(QString(name) + "DurSpin");
            spin->setRange(0.1, 10);
            spin->setSingleStep(0.1);
            spin->setDecimals(1);
            spin->setSuffix(" s");
            spin->setKeyboardTracking(false);
            spin->setValue(c.anim.*dur);
            spin->setEnabled(c.anim.*kind != Anim::None);
            g->addWidget(new QLabel("Duration"), g->rowCount(), 0);
            g->addWidget(spin, g->rowCount() - 1, 1, 1, 2);
            connect(combo, &QComboBox::currentIndexChanged, this, [this, spin, kind](int i) {
                if (i < 0) return;
                edit([&] { clip().anim.*kind = Anim(i); });
                spin->setEnabled(i != 0);
            });
            connect(spin, &QDoubleSpinBox::valueChanged, this, [this, dur](double x) { edit([&] { clip().anim.*dur = x; }); });
        };
        row("In", "animIn", &ClipAnim::in, &ClipAnim::inDur);
        row("Out", "animOut", &ClipAnim::out, &ClipAnim::outDur);
    }

    if (!audio && !text) {
        QGridLayout* g = nullptr;
        if (!adjust) {
        g = section(v, "Crop", resetWith([this] {
            Transform& t = tfTarget(true);
            t.cropL = t.cropT = t.cropR = t.cropB = 0;
        }));
        slider(g, "Crop left", "cropL", TFREF(cropL), 0, 90, 1, 100, " %");
        slider(g, "Crop top", "cropT", TFREF(cropT), 0, 90, 1, 100, " %");
        slider(g, "Crop right", "cropR", TFREF(cropR), 0, 90, 1, 100, " %");
        slider(g, "Crop bottom", "cropB", TFREF(cropB), 0, 90, 1, 100, " %");

        g = section(v, "Background", resetWith([this] { clip().fill = Fill::None; clip().fillColor = Qt::black; clip().fillBlur = 0.5; }));
        auto* fm = addCombo(g, "Fill around the clip", "fillMode", {"None", "Blur", "Colour"}, int(c.fill));
        connect(fm, &QComboBox::currentIndexChanged, this, [this](int i) { if (i >= 0) edit([&] { clip().fill = Fill(i); }); });
        slider(g, "Blur amount", "fillBlur", REF(clip().fillBlur), 0, 100, 1, 100, " %");
        colorButton(g, "Fill colour", "fillColor", [this]() -> QColor& { return clip().fillColor; }, false);

        }

        g = section(v, "Mask", resetWith([this] { clip().mask = Mask{}; }));
        auto* ms = addCombo(g, "Shape", "maskShape", {"None", "Rectangle", "Ellipse", "Heart", "Star", "Split"}, int(c.mask.shape));
        connect(ms, &QComboBox::currentIndexChanged, this, [this](int i) { if (i >= 0) edit([&] { clip().mask.shape = MaskShape(i); }); });
        slider(g, "Centre X", "maskCx", REF(clip().mask.cx), 0, 100, 1, 100, " %");
        slider(g, "Centre Y", "maskCy", REF(clip().mask.cy), 0, 100, 1, 100, " %");
        slider(g, "Width", "maskW", REF(clip().mask.w), 1, 200, 1, 100, " %");
        slider(g, "Height", "maskH", REF(clip().mask.h), 1, 200, 1, 100, " %");
        slider(g, "Rotation", "maskAngle", REF(clip().mask.angle), -180, 180, 1, 1, " degrees");
        slider(g, "Feather", "maskFeather", REF(clip().mask.feather), 0, 50, 1, 100, " %");
        auto* inv = addCheck(g, "Invert", "maskInvert", c.mask.invert);
        connect(inv, &QCheckBox::toggled, this, [this](bool on) { edit([&] { clip().mask.invert = on; }); });

        g = section(v, "Colour", resetWith([this] { clip().color = ColorAdjust{}; }));
        QStringList looks;
        int cur = -1;
        for (int i = 0; i < int(std::size(kColorLooks)); ++i) { looks << kColorLooks[i].name; if (sameLook(c.color, kColorLooks[i].c)) cur = i; }
        auto* p = addCombo(g, "Look", "colorPreset", looks, cur);
        connect(p, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i < 0) return;
            edit([&] { clip().color = kColorLooks[i].c; });
            showClip(idx);
        });
        slider(g, "Brightness", "brightness", REF(clip().color.brightness), -100, 100, 1, 100, " %");
        slider(g, "Contrast", "contrast", REF(clip().color.contrast), 0, 200, 1, 100, " %");
        slider(g, "Saturation", "saturation", REF(clip().color.saturation), 0, 200, 1, 100, " %");
        slider(g, "Temperature (cool to warm)", "temperature", REF(clip().color.temperature), -100, 100, 1, 100, " %");

        g = section(v, "Effects", resetWith([this] { clip().fx = Effects{}; }));
        slider(g, "Blur", "blur", REF(clip().fx.blur), 0, 100, 1, 100, " %");
        slider(g, "Sharpen", "sharpen", REF(clip().fx.sharpen), 0, 100, 1, 100, " %");
        slider(g, "Vignette", "vignette", REF(clip().fx.vignette), 0, 100, 1, 100, " %");
        auto* key = addCheck(g, "Green screen", "chromaKey", c.fx.chromaKey);
        connect(key, &QCheckBox::toggled, this, [this](bool on) { edit([&] { clip().fx.chromaKey = on; }); });
        colorButton(g, "Key colour", "keyColor", [this]() -> QColor& { return clip().fx.keyColor; }, false);
        auto* pick = new QWidget;
        auto* ph = new QHBoxLayout(pick);
        ph->setContentsMargins(0, 0, 0, 0);
        for (const auto& [name, label, col] : {std::tuple{"pickGreen", "Pick green", QColor(0, 255, 0)}, std::tuple{"pickBlue", "Pick blue", QColor(0, 0, 255)}}) {
            auto* b = new QPushButton(label);
            b->setObjectName(name);
            ph->addWidget(b);
            connect(b, &QPushButton::clicked, this, [this, col = col] { edit([&] { clip().fx.keyColor = col; }); showClip(idx); });
        }
        g->addWidget(pick, g->rowCount(), 0, 1, 3);
        slider(g, "Key similarity", "keySimilarity", REF(clip().fx.keySimilarity), 1, 100, 1, 100, " %");
        slider(g, "Key softness", "keyBlend", REF(clip().fx.keyBlend), 0, 100, 1, 100, " %");
        auto* lutName = new QPushButton(c.fx.lut.isEmpty() ? "Choose .cube file..." : QFileInfo(c.fx.lut).fileName());
        lutName->setObjectName("lutChoose");
        auto* lutClear = new QPushButton("Clear");
        lutClear->setObjectName("lutClear");
        int r = g->rowCount();
        g->addWidget(new QLabel("LUT"), r, 0);
        g->addWidget(lutName, r, 1);
        g->addWidget(lutClear, r, 2);
        connect(lutName, &QPushButton::clicked, this, [this] {
            const QString f = QFileDialog::getOpenFileName(this, "Choose LUT", clip().fx.lut, "LUT (*.cube)");
            if (f.isEmpty()) return;
            edit([&] { clip().fx.lut = f; });
            showClip(idx);
        });
        connect(lutClear, &QPushButton::clicked, this, [this] { edit([&] { clip().fx.lut.clear(); }); showClip(idx); });
        slider(g, "LUT strength", "lutStrength", REF(clip().fx.lutStrength), 0, 100, 1, 100, " %");
    }

    if ((c.kind == ClipKind::Video && !c.still) || audio || compound) {
        auto* msg = new QLabel;
        msg->setObjectName("speedMsg");
        msg->setStyleSheet(QString("color: %1;").arg(theme::danger.name()));
        msg->setWordWrap(true);
        auto* g = section(v, "Speed", [this, msg] {
            if (setTiming([](Clip& k) { k.speed = 1; k.curve.clear(); })) showClip(idx);
            else msg->setText("Not enough room: the longer clip would overlap the next clip.");
        });
        auto* b = new QDoubleSpinBox;
        b->setObjectName("speedSpin");
        b->setRange(0.1, 4);
        b->setSingleStep(0.1);
        b->setDecimals(2);
        b->setSuffix(" x");
        b->setKeyboardTracking(false);
        b->setValue(c.speed);
        int r = g->rowCount();
        g->addWidget(new QLabel("Playback speed"), r, 0);
        g->addWidget(b, r, 1, 1, 2);
        g->addWidget(msg, r + 1, 0, 1, 3);
        if (!compound) {
            auto* rev = addCheck(g, "Reverse", "reversed", c.reversed);
            connect(rev, &QCheckBox::toggled, this, [this](bool on) { edit([&] { clip().reversed = on; }); });
        }
        QStringList names;
        for (const SpeedPreset& s : speedPresets()) names << s.name;
        if (!c.curve.empty()) names << "Own curve";
        auto* cb = addCombo(g, "Speed curve", "curvePreset", names, c.curve.empty() ? 0 : int(names.size()) - 1);
        const auto apply = [this, msg](const std::vector<SpeedPoint>& pts) {
            const bool ok = setTiming([&](Clip& k) {
                k.curve.clear();
                for (const SpeedPoint& s : pts) {     // always in order: anything else could not be loaded again
                    const double at = k.in + s.s * (k.out - k.in);
                    if (k.curve.empty() || at > k.curve.back().s + 1e-6) k.curve.push_back({at, s.v});
                }
            });
            if (ok) showClip(idx); else msg->setText("Not enough room: the longer clip would overlap the next clip.");
        };
        connect(cb, &QComboBox::currentIndexChanged, this, [this, apply, cb](int i) {
            if (i < 0 || i >= int(speedPresets().size())) return;
            QMetaObject::invokeMethod(this, [this, apply, i] { if (idx >= 0) apply(speedPresets()[i].points); }, Qt::QueuedConnection);   // the panel is rebuilt: not inside its own signal
        });
        if (!c.curve.empty() && c.out > c.in) {
            auto* ce = new CurveEdit;
            const auto v = [&](double s) { Clip k = c; k.speed = 1; k.reversed = false; k.in = 0; k.start = -k.played(0, s); return k.speedAt(0); };
            ce->points.push_back({0, v(c.in)});
            for (const SpeedPoint& s : c.curve) if (s.s > c.in + 1e-6 && s.s < c.out - 1e-6) ce->points.push_back({(s.s - c.in) / (c.out - c.in), s.v});
            ce->points.push_back({1, v(c.out)});
            ce->changed = [this, apply, ce] {
                const std::vector<SpeedPoint> pts = ce->points;
                QMetaObject::invokeMethod(this, [this, apply, pts] { if (idx >= 0) apply(pts); }, Qt::QueuedConnection);
            };
            g->addWidget(ce, g->rowCount(), 0, 1, 3);
        }
        connect(b, &QDoubleSpinBox::valueChanged, this, [this, b, msg](double s) {
            if (setSpeed(s)) { msg->clear(); return; }
            QSignalBlocker bl(b);
            b->setValue(clip().speed);
            msg->setText("Not enough room: the longer clip would overlap the next clip.");
        });
    }

    if (c.kind == ClipKind::Video || audio || compound) {
        auto* g = section(v, "Audio", resetWith([this] {
            Clip& k = clip();
            volTarget(true) = 1; k.muted = false; k.fadeIn = k.fadeOut = 0; k.denoise = 0;
        }), true);
        slider(g, "Volume", "volume", [this](bool w) -> double& { return volTarget(w); }, 0, 200, 1, 100, " %");
        auto* m = addCheck(g, "Mute", "muted", c.muted);
        connect(m, &QCheckBox::toggled, this, [this](bool on) { edit([&] { clip().muted = on; }); });
        slider(g, "Fade in", "fadeIn", REF(clip().fadeIn), 0, 10, 0.1, 1, " s");
        slider(g, "Fade out", "fadeOut", REF(clip().fadeOut), 0, 10, 0.1, 1, " s");
        slider(g, "Reduce noise", "denoise", REF(clip().denoise), 0, 100, 1, 100, " %");
    }

    if (c.visual() && tl->prevAdjacent(idx) >= 0) {
        auto* g = section(v, "Transition", resetWith([this] { clip().transition = Transition::None; clip().transitionDur = 0.5; }));
        auto* t = addCombo(g, "Type", "transitionType", {"None", "Crossfade", "Fade through black", "Wipe left", "Slide left"}, int(c.transition));
        connect(t, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i >= 0) edit([&] { clip().transition = Transition(i); });
        });
        slider(g, "Duration", "transitionDur", REF(clip().transitionDur), 0.1, 3, 0.1, 1, " s");
    }

    v->addStretch();
    if (locked()) {
        auto* hint = new QLabel("Track is locked");
        hint->setObjectName("lockedHint");
        hint->setStyleSheet(QString("color: %1;").arg(theme::warn.name()));
        v->insertWidget(1, hint);
        for (auto* cw : w->findChildren<QWidget*>()) {
            const QString n = cw->objectName();
            if ((qobject_cast<QAbstractButton*>(cw) && n != "sectionHead" && !n.startsWith("prevKey") && !n.startsWith("nextKey"))
                || qobject_cast<QAbstractSlider*>(cw) || qobject_cast<QAbstractSpinBox*>(cw) || qobject_cast<QComboBox*>(cw)
                || qobject_cast<QPlainTextEdit*>(cw))
                cw->setEnabled(false);
        }
    }
    scroll->setWidget(w);
    restoreFolds(w);
}
