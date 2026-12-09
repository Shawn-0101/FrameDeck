#include "inspector.h"
#include "theme.h"
#include <QtWidgets>
#include <cmath>
#include <set>

#define REF(e) [this]() -> double& { return e; }

namespace {
// Text box that tells us when the user is done typing.
struct TextEdit : QPlainTextEdit {
    std::function<void()> onBlur;
    void focusOutEvent(QFocusEvent* e) override { QPlainTextEdit::focusOutEvent(e); if (onBlur) onBlur(); }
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

struct Canvas { const char* name; int w, h; };
const Canvas kCanvas[] = {{"16:9", 1920, 1080}, {"9:16", 1080, 1920}, {"1:1", 1080, 1080},
                          {"4:5", 1080, 1350}, {"4:3", 1440, 1080}, {"21:9", 2560, 1080}};
const double kFps[] = {24, 25, 30, 50, 60};

struct Look { const char* name; ColorAdjust c; };
const Look kLooks[] = {{"None", {0, 1, 1, 0}}, {"B&W", {0, 1.1, 0, 0}}, {"Warm", {0, 1, 1.1, 0.4}},
                       {"Cool", {0, 1, 1.05, -0.4}}, {"Vivid", {0, 1.2, 1.5, 0}}, {"Faded", {0.1, 0.8, 0.7, 0}}};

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
    setMinimumWidth(300);
    showClip(-1);
}

Clip& Inspector::clip() {
    static Clip none;   // the clip list can change under us for a moment; never crash on it
    return idx >= 0 && idx < int(tl->clips.size()) ? tl->clips[idx] : none;
}

void Inspector::edit(const std::function<void()>& f) {
    Timeline before = *tl;
    f();
    emit changed();
    if (commit) commit(std::move(before));
}

bool Inspector::setSpeed(double v) {
    Clip t = clip();
    t.speed = v;
    if (tl->overlaps(t.track, t.start, t.end(), idx)) return false;
    edit([&] { clip().speed = v; });
    return true;
}

// A card with a clickable header (chevron, title, Reset) and a body that folds: height + opacity, 180 ms.
// Callers add their rows to the returned grid.
QGridLayout* Inspector::section(QVBoxLayout* v, const QString& title, std::function<void()> reset) {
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
    b->setValue(ref() * k);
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
        if (pending) { ref() = ui / k; emit changed(); }
        else edit([&] { ref() = ui / k; });          // keyboard / wheel / click on the groove
    });
    connect(s, &QSlider::sliderReleased, this, [this] {
        if (!pending) return;
        Timeline before = std::move(*pending);
        pending.reset();
        if (commit) commit(std::move(before));
    });
    connect(b, &QDoubleSpinBox::valueChanged, this, [=](double v) {
        { QSignalBlocker bl(s); s->setValue(qRound((v - lo) / step)); }
        edit([&] { ref() = v / k; });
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
    const bool text = c.kind == ClipKind::Text, audio = c.kind == ClipKind::Audio;
    title->setText(text ? "Text clip" : audio ? "Audio clip" : c.kind == ClipKind::Image ? "Image clip" : "Video clip");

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

    if (!audio) {
        auto* g = section(v, "Transform", resetWith([this] {
            Transform& t = clip().tf;
            t.x = t.y = t.rotation = 0; t.scale = t.opacity = 1;
        }));
        slider(g, "Position X (% of width)", "x", REF(clip().tf.x), -100, 100, 0.5, 100, " %");
        slider(g, "Position Y (% of height)", "y", REF(clip().tf.y), -100, 100, 0.5, 100, " %");
        slider(g, "Scale", "scale", REF(clip().tf.scale), 10, 400, 1, 100, " %");
        slider(g, "Rotation", "rotation", REF(clip().tf.rotation), -180, 180, 1, 1, " degrees");
        slider(g, "Opacity", "opacity", REF(clip().tf.opacity), 0, 100, 1, 100, " %");
    }

    if (!audio && !text) {
        auto* g = section(v, "Crop", resetWith([this] {
            Transform& t = clip().tf;
            t.cropL = t.cropT = t.cropR = t.cropB = 0;
        }));
        slider(g, "Crop left", "cropL", REF(clip().tf.cropL), 0, 90, 1, 100, " %");
        slider(g, "Crop top", "cropT", REF(clip().tf.cropT), 0, 90, 1, 100, " %");
        slider(g, "Crop right", "cropR", REF(clip().tf.cropR), 0, 90, 1, 100, " %");
        slider(g, "Crop bottom", "cropB", REF(clip().tf.cropB), 0, 90, 1, 100, " %");

        g = section(v, "Colour", resetWith([this] { clip().color = ColorAdjust{}; }));
        QStringList looks;
        int cur = -1;
        for (int i = 0; i < 6; ++i) { looks << kLooks[i].name; if (sameLook(c.color, kLooks[i].c)) cur = i; }
        auto* p = addCombo(g, "Look", "colorPreset", looks, cur);
        connect(p, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i < 0) return;
            edit([&] { clip().color = kLooks[i].c; });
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

    if ((c.kind == ClipKind::Video && !c.still) || audio) {
        auto* msg = new QLabel;
        msg->setObjectName("speedMsg");
        msg->setStyleSheet(QString("color: %1;").arg(theme::danger.name()));
        msg->setWordWrap(true);
        auto* g = section(v, "Speed", [this, msg] {
            if (setSpeed(1)) showClip(idx);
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
        connect(b, &QDoubleSpinBox::valueChanged, this, [this, b, msg](double s) {
            if (setSpeed(s)) { msg->clear(); return; }
            QSignalBlocker bl(b);
            b->setValue(clip().speed);
            msg->setText("Not enough room: the longer clip would overlap the next clip.");
        });
    }

    if (c.kind == ClipKind::Video || audio) {
        auto* g = section(v, "Audio", resetWith([this] {
            Clip& k = clip();
            k.volume = 1; k.muted = false; k.fadeIn = k.fadeOut = 0;
        }));
        slider(g, "Volume", "volume", REF(clip().volume), 0, 200, 1, 100, " %");
        auto* m = addCheck(g, "Mute", "muted", c.muted);
        connect(m, &QCheckBox::toggled, this, [this](bool on) { edit([&] { clip().muted = on; }); });
        slider(g, "Fade in", "fadeIn", REF(clip().fadeIn), 0, 10, 0.1, 1, " s");
        slider(g, "Fade out", "fadeOut", REF(clip().fadeOut), 0, 10, 0.1, 1, " s");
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
    scroll->setWidget(w);
    restoreFolds(w);
}
