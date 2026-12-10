#include "mediapanel.h"
#include "media.h"
#include "theme.h"
#include <QtWidgets>
#include <QCryptographicHash>
#include <QThreadPool>
#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------- presets

static TextStyle textStyle(double size, bool bold, QColor color, double outline, QColor box = QColor(0, 0, 0, 0)) {
    TextStyle s;
    s.size = size; s.bold = bold; s.color = color; s.outlineWidth = outline; s.box = box;
    return s;
}

const std::vector<TextPreset>& textPresets() {
    static const std::vector<TextPreset> p = {
        {"Title", textStyle(0.12, true, Qt::white, 0.004), 0, 0},
        {"Subtitle", textStyle(0.06, false, Qt::white, 0.003), 0, 0.12},
        {"Lower third", textStyle(0.06, true, Qt::white, 0, QColor(0, 0, 0, 170)), -0.22, 0.32},
        {"Caption with box", textStyle(0.05, false, Qt::white, 0, QColor(0, 0, 0, 190)), 0, 0.36},
        {"Big outline", textStyle(0.16, true, Qt::white, 0.012), 0, 0},
        {"Minimal", textStyle(0.05, false, QColor(235, 235, 240), 0), 0, 0},
    };
    return p;
}

const std::vector<EffectPreset>& effectPresets() {
    static const std::vector<EffectPreset> p = {
        {"Blur", [](Clip& c) { c.fx.blur = 0.5; }},
        {"Sharpen", [](Clip& c) { c.fx.sharpen = 0.6; }},
        {"Vignette", [](Clip& c) { c.fx.vignette = 0.6; }},
        {"Green screen", [](Clip& c) { c.fx.chromaKey = true; }},
        {"Black & white", [](Clip& c) { c.color = colorLook("B&W"); }},
        {"Warm", [](Clip& c) { c.color = colorLook("Warm"); }},
        {"Cool", [](Clip& c) { c.color = colorLook("Cool"); }},
        {"Vivid", [](Clip& c) { c.color = colorLook("Vivid"); }},
    };
    return p;
}

const std::vector<AnimPreset>& animPresets() {
    static const std::vector<AnimPreset> p = {
        {"Typewriter", Anim::Typewriter, false}, {"Pop", Anim::Pop, false}, {"Fade", Anim::Fade, false}, {"Slide up", Anim::SlideUp, false},
        {"Fade in", Anim::Fade, false}, {"Fade out", Anim::Fade, true}, {"Zoom in", Anim::Zoom, false},
        {"Slide in", Anim::SlideLeft, false}, {"Spin in", Anim::Spin, false}, {"Wipe in", Anim::Wipe, false},
    };
    return p;
}

const std::vector<const char*>& transitionNames() {
    static const std::vector<const char*> n = {"Crossfade", "Fade to black", "Wipe", "Slide"};
    return n;
}
static const Transition kTransitions[] = {Transition::Crossfade, Transition::FadeBlack, Transition::WipeLeft, Transition::SlideLeft};

QString applyMessage(Apply a) {
    switch (a) {
        case Apply::Locked: return "This track is locked";
        case Apply::NoClip: return "Drop on a clip, or select one first";
        case Apply::NoPrev: return "Drop on a clip that follows another clip";
        case Apply::WrongKind: return "This works on video, image and text clips";
        case Apply::TextOnly: return "Typewriter works on text clips only";
        default: return {};
    }
}

int addTextPreset(Timeline& tl, double t, int preset) {
    if (preset < 0 || preset >= int(textPresets().size())) return -1;
    const int i = tl.addText(t);
    if (i < 0) return -1;
    const TextPreset& p = textPresets()[preset];
    tl.clips[i].style = p.style;
    tl.clips[i].tf.x = p.x;
    tl.clips[i].tf.y = p.y;
    return i;
}

static Apply checkClip(const Timeline& tl, int clip) {
    if (clip < 0 || clip >= int(tl.clips.size())) return Apply::NoClip;
    if (tl.tracks[tl.clips[clip].track].locked) return Apply::Locked;
    return tl.clips[clip].visual() ? Apply::Ok : Apply::WrongKind;
}

Apply applyEffect(Timeline& tl, int clip, int effect) {
    if (Apply r = checkClip(tl, clip); r != Apply::Ok) return r;
    if (effect < 0 || effect >= int(effectPresets().size())) return Apply::NoClip;
    effectPresets()[effect].apply(tl.clips[clip]);
    return Apply::Ok;
}

Apply applyAnim(Timeline& tl, int clip, int preset) {
    if (Apply r = checkClip(tl, clip); r != Apply::Ok) return r;
    if (preset < 0 || preset >= int(animPresets().size())) return Apply::NoClip;
    const AnimPreset& a = animPresets()[preset];
    Clip& c = tl.clips[clip];
    if (a.anim == Anim::Typewriter && c.kind != ClipKind::Text) return Apply::TextOnly;
    (a.out ? c.anim.out : c.anim.in) = a.anim;
    return Apply::Ok;
}

Apply applyTransition(Timeline& tl, int clip, int transition) {
    if (Apply r = checkClip(tl, clip); r != Apply::Ok) return r;
    if (transition < 0 || transition >= int(transitionNames().size()) || tl.prevAdjacent(clip) < 0) return Apply::NoPrev;
    tl.clips[clip].transition = kTransitions[transition];
    return Apply::Ok;
}

// ---------------------------------------------------------------- hover scrub cache

// 12 small frames per video, made in one background thread from the proxy (else the original) and kept as one
// strip PNG per file under cache/scrub, so the GUI thread never decodes.
class ScrubCache {
public:
    ScrubCache(QString folder, QObject* context, std::function<void(const QString&)> ready)
        : dir(std::move(folder)), ctx(context), onReady(std::move(ready)) {
        QDir().mkpath(dir);
        pool.setMaxThreadCount(1);
        pool.setThreadPriority(QThread::LowPriority);
    }
    ~ScrubCache() { pool.clear(); pool.waitForDone(); }

    QImage frame(const QString& path, int i) const {
        const QImage strip = strips.value(path);
        return strip.isNull() ? QImage() : strip.copy(i * kScrubW, 0, kScrubW, kScrubH);
    }

    void request(const QString& path, const QString& source, double dur) {   // GUI thread
        if (strips.contains(path) || busy.contains(path)) return;
        busy.insert(path);
        const QFileInfo fi(path);
        const QString file = dir + "/" + QCryptographicHash::hash((fi.absoluteFilePath() + '|' + QString::number(fi.size()) + '|' +
            QString::number(fi.lastModified().toMSecsSinceEpoch())).toUtf8(), QCryptographicHash::Sha1).toHex().left(24) + ".png";
        pool.start([=] {
            BackgroundScope background;
            QImage strip;
            if (!strip.load(file) || strip.size() != QSize(kScrubW * kScrubFrames, kScrubH)) strip = build(source, dur, file);
            QMetaObject::invokeMethod(ctx, [=] {
                busy.remove(path);
                if (!strip.isNull()) strips.insert(path, strip);
                onReady(path);
            });
        });
    }

private:
    static QImage build(const QString& source, double dur, const QString& file) {
        VideoReader r(source);
        if (!r.ok()) return {};
        QImage strip(kScrubW * kScrubFrames, kScrubH, QImage::Format_RGB32);
        strip.fill(theme::bg3);
        QPainter p(&strip);
        bool any = false;
        for (int i = 0; i < kScrubFrames; ++i) {
            // keyframes only for big originals (fast); proxies and small files are decoded exactly
            const QImage f = r.frameAt(dur * (i + 0.5) / kScrubFrames, {kScrubW, kScrubH}, r.height() <= 1080);
            if (f.isNull()) continue;
            p.drawImage(i * kScrubW + (kScrubW - f.width()) / 2, (kScrubH - f.height()) / 2, f);
            any = true;
        }
        p.end();
        if (!any) return {};
        strip.save(file);
        return strip;
    }

    QString dir;
    QObject* ctx;
    std::function<void(const QString&)> onReady;
    QThreadPool pool;
    QHash<QString, QImage> strips;   // GUI thread only
    QSet<QString> busy;
};

// ---------------------------------------------------------------- tiles

constexpr QSize kTile(128, 72);

static QPixmap roundedTile(const std::function<void(QPainter&, QRect)>& draw, QSize size = kTile) {
    QPixmap pm(size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(pm.rect()), theme::kRadius, theme::kRadius);
    p.setClipPath(clip);
    draw(p, pm.rect());
    return pm;
}

static QPixmap textTile(const TextPreset& t) {
    return roundedTile([&](QPainter& p, QRect r) {
        QLinearGradient g(r.topLeft(), r.bottomRight());
        g.setColorAt(0, theme::bg3);
        g.setColorAt(1, theme::bg0);
        p.fillRect(r, g);
        QFont f(t.style.font);
        f.setBold(t.style.bold);
        QPainterPath path;
        for (double px = std::max(11.0, t.style.size * r.height() * 2.4); px >= 8; px -= 1) {   // shrink to fit the tile
            f.setPixelSize(int(px));
            path = QPainterPath();
            path.addText(0, 0, f, "Your text");
            if (path.boundingRect().width() < r.width() - 16) break;
        }
        const QRectF b = path.boundingRect();
        path.translate(r.center().x() + t.x * r.width() - b.center().x(), r.center().y() + t.y * r.height() - b.center().y());
        if (t.style.box.alpha()) p.fillRect(path.boundingRect().adjusted(-5, -3, 5, 3), t.style.box);
        if (t.style.outlineWidth > 0) {
            p.setPen(QPen(t.style.outline, std::max(1.2, t.style.outlineWidth * r.height() * 4), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPath(path);
        }
        p.fillPath(path, t.style.color);
    });
}

// Two colour blocks A and B, p = how far the transition is (0..1).
static void drawBlend(QPainter& p, QRect r, int id, double q) {
    const QColor a = theme::clipVideo.lighter(150), b = theme::warn.darker(110);
    const int w = r.width();
    p.fillRect(r, a);
    switch (id) {
        case 0: p.setOpacity(q); p.fillRect(r, b); break;                                        // crossfade
        case 1: p.fillRect(r, Qt::black); p.setOpacity(q < 0.5 ? 1 - 2 * q : 2 * q - 1); p.fillRect(r, q < 0.5 ? a : b); break;
        case 2: p.fillRect(QRect(int(w * (1 - q)), 0, w - int(w * (1 - q)), r.height()), b); break;   // wipe
        default: p.fillRect(r.translated(-int(w * q), 0), a); p.fillRect(r.translated(w - int(w * q), 0), b); break;   // slide
    }
    p.setOpacity(1);
}

// secs < 0: the resting picture. Otherwise a looping 1.2 s blend: 1 s of easing, 0.2 s hold.
static QPixmap transitionTile(int id, double secs) {
    static const double rest[] = {0.5, 0.3, 0.65, 0.35};
    const double q = secs < 0 ? rest[id] : theme::easeInOut().valueForProgress(std::min(1.0, std::fmod(secs, 1.2)));
    return roundedTile([&](QPainter& p, QRect r) { drawBlend(p, r, id, q); });
}

// Animation tiles are small and calm: "Text" (text presets) or a block, run through the real animate().
constexpr QSize kAnimTile(72, 40);
constexpr double kAnimLoop = 1.6, kAnimDur = 0.6;   // preview loop and length of the animation inside it

// secs < 0: the resting picture, a quarter into the animation. Otherwise a looping preview.
static QPixmap animTile(int id, double secs) {
    const AnimPreset& a = animPresets()[id];
    Clip c;
    c.kind = ClipKind::Text;
    c.still = true;
    c.out = kAnimLoop;
    (a.out ? c.anim.out : c.anim.in) = a.anim;
    c.anim.inDur = c.anim.outDur = kAnimDur;
    const double quarter = kAnimDur / 4, t = secs < 0 ? (a.out ? kAnimLoop - quarter : quarter) : std::fmod(secs, kAnimLoop);
    double reveal;
    const Transform tf = animate(c, {}, t, &reveal);
    return roundedTile([&](QPainter& p, QRect r) {
        QLinearGradient g(r.topLeft(), r.bottomRight());
        g.setColorAt(0, theme::bg3);
        g.setColorAt(1, theme::bg0);
        p.fillRect(r, g);
        p.translate(r.center().x() + tf.x * r.width(), r.center().y() + tf.y * r.height());
        p.rotate(tf.rotation);
        p.scale(tf.scale, tf.scale);
        p.setOpacity(std::clamp(tf.opacity, 0.0, 1.0));
        QFont f;
        f.setBold(true);
        f.setPixelSize(r.height() / 2);
        const QFontMetricsF fm(f);
        const QString word = "Text";
        const bool text = id < 4;
        const QRectF box = text ? QRectF(-fm.horizontalAdvance(word) / 2, -fm.height() / 2, fm.horizontalAdvance(word), fm.height())
                                : QRectF(-r.width() * 0.25, -r.height() * 0.25, r.width() * 0.5, r.height() * 0.5);
        if (!text) {
            p.setClipRect(QRectF(box.left(), box.top(), box.width() * reveal, box.height()));
            p.setPen(Qt::NoPen);
            p.setBrush(theme::accent);
            p.drawRoundedRect(box, 4, 4);
        } else {
            if (a.anim != Anim::Typewriter && reveal < 1) p.setClipRect(QRectF(box.left(), box.top(), box.width() * reveal, box.height()));
            p.setFont(f);
            p.setPen(theme::t0);
            p.drawText(QPointF(box.left(), box.top() + fm.ascent()), a.anim == Anim::Typewriter ? word.left(int(reveal * word.size() + 1e-9)) : word);
        }
    }, kAnimTile);
}

static QImage scene() {
    QImage im(kTile, QImage::Format_ARGB32);
    QPainter p(&im);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient sky(0, 0, 0, 48);
    sky.setColorAt(0, QColor("#4f86c6"));
    sky.setColorAt(1, QColor("#bcd7ee"));
    p.fillRect(0, 0, 128, 72, sky);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#f6d365")); p.drawEllipse(QPointF(100, 18), 9, 9);
    p.setBrush(QColor("#4c8a4a")); p.drawRect(0, 46, 128, 26);
    p.setBrush(QColor("#c0392b")); p.drawRect(22, 32, 34, 26);
    p.setBrush(QColor("#7a2418")); p.drawPolygon(QPolygon({{18, 33}, {39, 16}, {60, 33}}));
    p.setBrush(QColor("#f4f1de")); p.drawRect(34, 42, 10, 16);
    p.setBrush(QColor("#5b3a1e")); p.drawRect(86, 44, 4, 16);
    p.setBrush(QColor("#2e6b34")); p.drawEllipse(QPointF(88, 38), 13, 13);
    return im;
}

// Rough preview of a colour look (the real one is made by the compositor).
static QImage look(QImage im, const ColorAdjust& c) {
    for (int y = 0; y < im.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(im.scanLine(y));
        for (int x = 0; x < im.width(); ++x) {
            double v[3] = {qRed(row[x]) / 255.0, qGreen(row[x]) / 255.0, qBlue(row[x]) / 255.0};
            v[0] += 0.15 * c.temperature; v[2] -= 0.15 * c.temperature;
            const double grey = 0.299 * v[0] + 0.587 * v[1] + 0.114 * v[2];
            for (double& k : v) k = std::clamp((grey + (k - grey) * c.saturation - 0.5) * c.contrast + 0.5 + c.brightness * 0.5, 0.0, 1.0);
            row[x] = qRgb(int(v[0] * 255), int(v[1] * 255), int(v[2] * 255));
        }
    }
    return im;
}

static QPixmap effectTile(int id) {
    const QString name = effectPresets()[id].name;
    QImage im = scene();
    if (name == "Blur") im = im.scaled(kTile / 7, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(kTile, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    else if (name == "Sharpen") {   // unsharp mask: halos along every edge
        const QImage soft = im.scaled(kTile / 3, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(kTile, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        for (int y = 0; y < im.height(); ++y) for (int x = 0; x < im.width(); ++x) {
            const QRgb a = im.pixel(x, y), s = soft.pixel(x, y);
            auto k = [](int o, int b) { return std::clamp(o + 2 * (o - b), 0, 255); };
            im.setPixel(x, y, qRgb(k(qRed(a), qRed(s)), k(qGreen(a), qGreen(s)), k(qBlue(a), qBlue(s))));
        }
    } else if (name == "Green screen") {   // left half keyed out (checker), right half still green
        QPainter p(&im);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(im.rect(), QColor("#1fc41f"));
        p.setPen(Qt::NoPen);
        for (int y = 0; y < 72; y += 8) for (int x = 0; x < 64; x += 8)
            p.fillRect(x, y, 8, 8, ((x + y) / 8) % 2 ? QColor("#4a4a52") : QColor("#34343a"));
        p.setBrush(QColor("#f08a4b"));
        p.drawEllipse(QPointF(64, 30), 15, 15);
        p.drawRoundedRect(QRectF(42, 42, 44, 40), 12, 12);
    } else if (name == "Vignette") {
        QPainter p(&im);
        QRadialGradient g(QPointF(64, 36), 78);
        g.setColorAt(0.45, QColor(0, 0, 0, 0));
        g.setColorAt(1, QColor(0, 0, 0, 230));
        p.fillRect(im.rect(), g);
    } else {
        Clip clip;
        effectPresets()[id].apply(clip);
        im = look(im, clip.color);
    }
    return roundedTile([&](QPainter& p, QRect r) { p.drawImage(r, im); });
}

// Icon grid whose items drag out as "application/x-framedeck-<type>" with the tile id as payload.
// With `anim`, the tile under the mouse plays while hovered (and only then).
class TileList : public QListWidget {
public:
    std::function<QPixmap(int, double)> anim;

    explicit TileList(const QString& kind, QSize icon = kTile, QSize grid = {150, 104}) : mime("application/x-framedeck-" + kind) {
        setViewMode(QListView::IconMode);
        setIconSize(icon);
        setGridSize(grid);
        setTextElideMode(Qt::ElideMiddle);
        setResizeMode(QListView::Adjust);
        setMovement(QListView::Static);
        setUniformItemSizes(true);
        setDragEnabled(true);
        setDragDropMode(QAbstractItemView::DragOnly);
        setMouseTracking(true);
        tick.setInterval(33);
        connect(&tick, &QTimer::timeout, this, [this] {
            if (hot) hot->setIcon(anim(hot->data(Qt::UserRole).toInt(), clock.elapsed() / 1000.0));
        });
    }

protected:
    QStringList mimeTypes() const override { return {mime}; }
    QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override {
        auto* md = new QMimeData;
        md->setData(mime, QByteArray::number(items.first()->data(Qt::UserRole).toInt()));
        return md;
    }
    void mouseMoveEvent(QMouseEvent* e) override { QListWidget::mouseMoveEvent(e); setHot(e->buttons() ? nullptr : itemAt(e->pos())); }
    void leaveEvent(QEvent* e) override { QListWidget::leaveEvent(e); setHot(nullptr); }

private:
    void setHot(QListWidgetItem* it) {
        if (it == hot || !anim) return;
        if (hot) hot->setIcon(anim(hot->data(Qt::UserRole).toInt(), -1));
        hot = it;
        if (hot && !theme::reducedMotion()) { clock.start(); tick.start(); } else tick.stop();
    }
    QString mime;
    QListWidgetItem* hot = nullptr;
    QTimer tick;
    QElapsedTimer clock;
};

// ---------------------------------------------------------------- panel

QMimeData* MediaList::mimeData(const QList<QListWidgetItem*>& items) const {
    QStringList ids;
    for (auto* i : items) ids << QString::number(i->data(Qt::UserRole).toInt());
    auto* md = new QMimeData;
    md->setData("application/x-framedeck-media", ids.join(',').toUtf8());
    return md;
}

QPixmap MediaPanel::binIcon(const Media& m) {
    QPixmap pm(128, 72);
    pm.fill(theme::bg3);
    QPainter p(&pm);
    if (m.kind == ClipKind::Audio) {               // drawn waveform
        p.setPen(theme::clipAudio.lighter(190));
        for (int x = 0; x < pm.width() && !m.peaks.empty(); ++x) {
            const size_t a = m.peaks.size() * x / pm.width(), b = std::max(a + 1, m.peaks.size() * (x + 1) / pm.width());
            const int h = int(std::sqrt(*std::max_element(m.peaks.begin() + a, m.peaks.begin() + b)) * 34);
            p.drawLine(x, 36 - h, x, 36 + h);
        }
    } else if (!m.thumb.isNull()) {
        QImage t = m.thumb.scaled(pm.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        p.drawImage((pm.width() - t.width()) / 2, (pm.height() - t.height()) / 2, t);
    }
    QString badge;
    switch (m.proxyState) {
        case ProxyState::Waiting: badge = "waiting"; break;
        case ProxyState::Running: badge = QString("optimizing %1%").arg(int(m.proxyProgress * 100)); break;
        case ProxyState::Failed: badge = "proxy failed"; break;
        default: break;
    }
    if (!badge.isEmpty()) {
        const QRect r(0, pm.height() - 18, pm.width(), 18);
        p.fillRect(r, theme::withAlpha(theme::bg0, 200));
        p.setPen(m.proxyState == ProxyState::Failed ? theme::danger : theme::t0);
        p.drawText(r, Qt::AlignCenter, badge);
    }
    return pm;
}

MediaPanel::MediaPanel(MediaLibrary* l, QWidget* parent) : QWidget(parent), lib(l) {
    setObjectName("mediaPanel");
    setMinimumWidth(300);
    setStyleSheet(QString(R"(
QWidget#panelTabs, QWidget#panelBody { background: %1; border-radius: 10px; }
QToolButton#panelTab { padding: 6px 2px 4px 2px; color: %2; font-size: 8pt; }
QToolButton#panelTab:hover { color: %3; }
QToolButton#panelTab:checked { background: rgba(61,139,253,45); color: %3; }
QPushButton#chip { background: transparent; color: %2; border-radius: 11px; padding: 1px 10px; min-height: 20px; }
QPushButton#chip:hover { background: %4; color: %3; }
QPushButton#chip:checked { background: rgba(61,139,253,55); color: %3; }
QWidget#panelBody QListWidget { background: transparent; border: none; padding: 0; }
QLabel#hint { color: %5; font-size: 8pt; }
)").arg(theme::bg1.name(), theme::t1.name(), theme::t0.name(), theme::bg3.name(), theme::t2.name()));

    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(8);

    auto* strip = new QWidget;
    strip->setObjectName("panelTabs");
    strip->setAttribute(Qt::WA_StyledBackground);
    auto* sh = new QHBoxLayout(strip);
    sh->setContentsMargins(4, 4, 4, 4);
    sh->setSpacing(2);
    tabs = new QButtonGroup(this);
    const char* labels[] = {"Media", "Audio", "Text", "Transitions", "Effects"};
    const char* icons[] = {"media", "volume", "text", "transition", "effects"};
    for (int i = 0; i < 5; ++i) {
        auto* b = new QToolButton;
        b->setObjectName("panelTab");
        b->setText(labels[i]);
        b->setIcon(theme::icon(icons[i]));
        b->setIconSize({18, 18});
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setCheckable(true);
        b->setFocusPolicy(Qt::NoFocus);              // Space and the arrow keys stay with the shortcuts
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        tabs->addButton(b, i);
        sh->addWidget(b);
    }
    connect(tabs, &QButtonGroup::idClicked, this, &MediaPanel::setTab);
    v->addWidget(strip);

    auto* body = new QWidget;
    body->setObjectName("panelBody");
    body->setAttribute(Qt::WA_StyledBackground);
    auto* bv = new QVBoxLayout(body);
    bv->setContentsMargins(0, 0, 0, 0);
    pages = new QStackedWidget;
    bv->addWidget(pages);
    v->addWidget(body, 1);

    // page 0: the bin (Media and Audio tabs), with the filter chips and the empty state
    auto* lib0 = new QWidget;
    auto* lv = new QVBoxLayout(lib0);
    lv->setContentsMargins(8, 8, 8, 0);
    lv->setSpacing(4);
    chips = new QWidget;
    auto* ch = new QHBoxLayout(chips);
    ch->setContentsMargins(0, 0, 0, 0);
    ch->setSpacing(4);
    auto* chipGroup = new QButtonGroup(this);
    int n = 0;
    for (const char* label : {"All", "Video", "Images", "Audio"}) {
        auto* b = new QPushButton(label);
        b->setObjectName("chip");
        b->setCheckable(true);
        b->setChecked(n == 0);
        b->setFocusPolicy(Qt::NoFocus);
        chipGroup->addButton(b, n++);
        ch->addWidget(b);
    }
    ch->addStretch();
    connect(chipGroup, &QButtonGroup::idClicked, this, &MediaPanel::setFilter);
    lv->addWidget(chips);

    bin = new MediaList;
    bin->setViewMode(QListView::IconMode);
    bin->setIconSize({128, 72});
    bin->setGridSize({150, 110});
    bin->setTextElideMode(Qt::ElideMiddle);      // long camera names keep their start and extension
    bin->setResizeMode(QListView::Adjust);
    bin->setMovement(QListView::Static);
    bin->setUniformItemSizes(true);              // lets the view skip per-item layout
    bin->setLayoutMode(QListView::Batched);
    bin->setSelectionMode(QAbstractItemView::ExtendedSelection);
    bin->setDragEnabled(true);
    bin->setDragDropMode(QAbstractItemView::DragOnly);
    bin->setMouseTracking(true);
    bin->viewport()->installEventFilter(this);

    empty = new QWidget;
    auto* ev = new QVBoxLayout(empty);
    ev->setAlignment(Qt::AlignCenter);
    ev->setSpacing(12);
    auto* eicon = new QLabel;
    eicon->setPixmap(theme::icon("media").pixmap(40, 40, QIcon::Disabled));
    eicon->setAlignment(Qt::AlignCenter);
    emptyText = new QLabel;
    emptyText->setAlignment(Qt::AlignCenter);
    emptyText->setWordWrap(true);
    emptyText->setStyleSheet(QString("color: %1;").arg(theme::t1.name()));
    importBtn = new QPushButton(theme::icon("import"), "Import");
    importBtn->setProperty("primary", true);
    importBtn->setFocusPolicy(Qt::NoFocus);
    connect(importBtn, &QPushButton::clicked, this, &MediaPanel::importRequested);
    ev->addWidget(eicon);
    ev->addWidget(emptyText);
    ev->addWidget(importBtn, 0, Qt::AlignHCenter);

    libStack = new QStackedWidget;
    libStack->addWidget(bin);
    libStack->addWidget(empty);
    lv->addWidget(libStack, 1);
    pages->addWidget(lib0);

    // pages 1..3: tiles
    QStringList textNames, effectNames, transNames;
    for (const auto& t : textPresets()) textNames << t.name;
    for (const auto& e : effectPresets()) effectNames << e.name;
    for (const char* t : transitionNames()) transNames << t;
    QWidget* textPage = tilePage("text", "Double-click, or drag onto the timeline, to add text.", textNames,
                                 [](int i) { return textTile(textPresets()[i]); });
    pages->addWidget(textPage);
    pages->addWidget(tilePage("transition", "Drag onto a clip that follows another clip, or double-click to apply to the selected clip. Hover to preview.",
                              transNames, [](int i) { return transitionTile(i, -1); }, transitionTile));
    QWidget* effectPage = tilePage("effect", "Drag onto a clip, or double-click to apply to the selected clip.", effectNames, effectTile);
    pages->addWidget(effectPage);
    animGroup(textPage, "Animate a clip: drag onto it, or double-click.", "textAnimTiles", 0, 4, 72);
    animGroup(effectPage, "Animations", "effectAnimTiles", 4, 10, 144);

    scrub = std::make_unique<ScrubCache>(dataDir() + "/cache/scrub", this, [this](const QString& path) {
        if (hot && lib->at(hot->data(Qt::UserRole).toInt()).path == path) showScrub();
    });
    setTab(MediaTab);
    updateEmpty();
}

MediaPanel::~MediaPanel() = default;

QWidget* MediaPanel::tilePage(const QString& type, const QString& hint, const QStringList& names,
                              const std::function<QPixmap(int)>& idle, const std::function<QPixmap(int, double)>& anim) {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(8, 8, 8, 0);
    v->setSpacing(8);
    auto* h = new QLabel(hint);
    h->setObjectName("hint");
    h->setWordWrap(true);
    v->addWidget(h);
    auto* list = new TileList(type);
    list->setObjectName(type + "Tiles");
    list->anim = anim;
    for (int i = 0; i < names.size(); ++i) {
        auto* it = new QListWidgetItem(idle(i), names[i]);
        it->setData(Qt::UserRole, i);
        it->setToolTip(names[i]);
        list->addItem(it);
    }
    connect(list, &QListWidget::itemDoubleClicked, this, [this, type](QListWidgetItem* it) {
        emit activated(type, it->data(Qt::UserRole).toInt());
    });
    list->setMinimumHeight(220);                     // two tile rows stay visible above an animation group
    v->addWidget(list, 1);
    return page;
}

// Appends a titled row of animation tiles (presets first..last-1) to a tile page; they drag out as "anim".
void MediaPanel::animGroup(QWidget* page, const QString& title, const QString& name, int first, int last, int height) {
    auto* v = static_cast<QVBoxLayout*>(page->layout());
    auto* h = new QLabel(title);
    h->setObjectName("hint");
    v->addWidget(h);
    auto* list = new TileList("anim", kAnimTile, {82, 66});
    list->setObjectName(name);
    list->anim = animTile;
    list->setFixedHeight(height);
    for (int i = first; i < last; ++i) {
        auto* it = new QListWidgetItem(animTile(i, -1), animPresets()[i].name);
        it->setData(Qt::UserRole, i);
        it->setToolTip(animPresets()[i].name);
        list->addItem(it);
    }
    connect(list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) { emit activated("anim", it->data(Qt::UserRole).toInt()); });
    v->addWidget(list);
}

bool MediaPanel::shown(const Media& m) const {
    const int f = tabIndex == AudioTab ? AudioOnly : chipFilter;
    return f == All || (f == VideoOnly && m.kind == ClipKind::Video) || (f == ImagesOnly && m.kind == ClipKind::Image) ||
           (f == AudioOnly && m.kind == ClipKind::Audio);
}

QListWidgetItem* MediaPanel::add(int idx) {
    const Media& m = lib->at(idx);
    auto* it = new QListWidgetItem(QFileInfo(m.path).fileName());
    it->setData(Qt::UserRole, idx);
    it->setIcon(binIcon(m));
    it->setHidden(!shown(m));
    bin->addItem(it);
    updateEmpty();
    return it;
}

void MediaPanel::setFilter(int f) {
    chipFilter = f;
    if (auto* b = chips->findChildren<QPushButton*>().value(f)) b->setChecked(true);
    setTab(tabIndex);
}

void MediaPanel::setTab(int t) {
    endScrub();
    tabIndex = t;
    tabs->button(t)->setChecked(true);
    pages->setCurrentIndex(t <= AudioTab ? 0 : t - 1);
    chips->setVisible(t == MediaTab);
    for (int i = 0; i < bin->count(); ++i) bin->item(i)->setHidden(!shown(lib->at(bin->item(i)->data(Qt::UserRole).toInt())));
    updateEmpty();
}

void MediaPanel::updateEmpty() {
    bool any = false;
    for (int i = 0; i < bin->count() && !any; ++i) any = !bin->item(i)->isHidden();
    libStack->setCurrentWidget(any ? static_cast<QWidget*>(bin) : empty);
    const bool none = bin->count() == 0;
    emptyText->setText(none ? "Drop videos, photos or music here" : "Nothing of this type yet");
    importBtn->setVisible(none);
}

// ---- hover scrub: x over the thumbnail -> one of the cached frames ----

bool MediaPanel::eventFilter(QObject* o, QEvent* e) {
    if (o == bin->viewport()) {
        if (e->type() == QEvent::MouseMove) {
            auto* me = static_cast<QMouseEvent*>(e);
            scrubAt(me->position().toPoint(), me->buttons());
        } else if (e->type() == QEvent::Leave) {
            endScrub();
        }
    }
    return false;
}

void MediaPanel::scrubAt(const QPoint& pos, Qt::MouseButtons buttons) {
    QListWidgetItem* it = buttons ? nullptr : bin->itemAt(pos);   // a drag in progress is not a scrub
    if (it != hot) { endScrub(); hot = it; }
    if (!hot) return;
    const Media& m = lib->at(hot->data(Qt::UserRole).toInt());
    if (m.kind != ClipKind::Video || !m.ready) return;
    scrub->request(m.path, lib->playPath(m.path), m.dur);
    hotFrame = scrubFrame(pos.x() - (bin->visualItemRect(hot).center().x() - 64), 128);
    showScrub();
}

void MediaPanel::showScrub() {
    const Media& m = lib->at(hot->data(Qt::UserRole).toInt());
    const QImage f = scrub->frame(m.path, hotFrame);
    if (f.isNull()) return;                          // the thumbnail stays until the frames are made
    QPixmap pm(128, 72);
    pm.fill(theme::bg3);
    QPainter p(&pm);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QSize s = f.size().scaled(pm.size(), Qt::KeepAspectRatio);
    p.drawImage(QRect(QPoint((128 - s.width()) / 2, (72 - s.height()) / 2), s), f);
    p.fillRect(0, 70, 128 * (hotFrame + 1) / kScrubFrames, 2, theme::accent);   // where in the clip
    hot->setIcon(pm);
}

void MediaPanel::endScrub() {
    if (hot) hot->setIcon(binIcon(lib->at(hot->data(Qt::UserRole).toInt())));
    hot = nullptr;
}
