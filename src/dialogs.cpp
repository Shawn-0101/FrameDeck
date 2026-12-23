#include "dialogs.h"
#include <QtWidgets>
#include <algorithm>
#include <cmath>

QSize exportSize(const Timeline& tl, int preset) {
    static const int shortSide[] = {0, 2160, 1440, 1080, 720, 480};
    const double k = preset ? shortSide[preset] / double(std::min(tl.width, tl.height)) : 1;
    auto even = [](double v) { return std::max(2, int(std::lround(v / 2)) * 2); };
    return {even(tl.width * k), even(tl.height * k)};
}

int exportKbps(QSize size, double fps, int quality) {
    static const int at1080p30[] = {4000, 8000, 16000, 30000};
    const double k = size.width() * double(size.height()) / (1920 * 1080) * fps / 30;
    return std::max(200, int(std::lround(at1080p30[quality] * k)));
}

QString windowTitle(const QString& path, bool modified) {
    return (path.isEmpty() ? QString("Untitled") : QFileInfo(path).completeBaseName()) + (modified ? "*" : "") + " - FrameDeck";
}

static std::vector<double> cuts(const Timeline& tl) {
    std::vector<double> c{0};
    for (const Clip& k : tl.clips) { c.push_back(k.start); c.push_back(k.end()); }
    return c;
}

double nextCut(const Timeline& tl, double t) {
    double best = t;
    for (double c : cuts(tl)) if (c > t + 1e-6 && (best == t || c < best)) best = c;
    return best;
}

double prevCut(const Timeline& tl, double t) {
    double best = 0;
    for (double c : cuts(tl)) if (c < t - 1e-6 && c > best) best = c;
    return best;
}

Timeline cropToRange(const Timeline& src, double in, double out) {
    Timeline t = src;
    t.rangeIn = t.rangeOut = -1;
    if (out <= in) { t.clips.clear(); t.markers.clear(); return t; }
    constexpr double eps = 1e-6;
    for (size_t i = t.clips.size(); i-- > 0;) {          // from the back: erasing keeps the lower indexes
        const Clip& c = t.clips[i];
        if (std::min(c.end(), out) - std::max(c.start, in) < 1 / t.fps - 1e-9) { t.clips.erase(t.clips.begin() + i); continue; }
        const bool cutLeft = c.start < in - eps, cutRight = c.end() > out + eps;
        if (cutLeft) t.trim(int(i), in, true, eps);
        if (cutRight) t.trim(int(i), out, false, eps);
        Clip& k = t.clips[i];                            // what was cut off must not play again at the new edge
        if (cutLeft) { k.anim.in = Anim::None; k.fadeIn = 0; k.transition = Transition::None; }
        if (cutRight) { k.anim.out = Anim::None; k.fadeOut = 0; }
    }
    for (Clip& c : t.clips) c.start = std::max(0.0, c.start - in);
    for (size_t i = 0; i < t.clips.size(); ++i)
        if (t.clips[i].transition != Transition::None && t.prevAdjacent(int(i)) < 0) t.clips[i].transition = Transition::None;
    std::vector<Marker> m;
    for (const Marker& x : t.markers) if (x.t >= in && x.t <= out) m.emplace_back(x.t - in, x.color);
    t.markers = m;
    return t;
}

ExportDialog::ExportDialog(const Timeline& timeline, const QString& path, QWidget* parent, std::pair<double, double> r)
    : QDialog(parent), tl(timeline), range(r) {
    setWindowTitle("Export video");
    preset = new QComboBox; preset->setObjectName("preset");
    fps = new QComboBox; fps->setObjectName("fps");
    quality = new QComboBox; quality->setObjectName("quality");
    target = new QComboBox; target->setObjectName("target");
    for (const ExportTarget& t : kExportTargets) target->addItem(t.name);
    for (int i = 0; i < 6; ++i) {
        const QSize s = exportSize(tl, i);
        preset->addItem(i ? kExportPresets[i] : QString("Canvas (%1x%2)").arg(s.width()).arg(s.height()));
    }
    for (int f : kExportFps) fps->addItem(f ? QString::number(f) + " fps" : QString("Canvas (%1 fps)").arg(tl.fps));
    for (const char* q : kExportQualities) quality->addItem(q);
    preset->setCurrentIndex(0);
    quality->setCurrentIndex(2);
    pathEdit = new QLineEdit(path); pathEdit->setObjectName("path");
    auto* browse = new QPushButton("Browse...");
    info = new QLabel; info->setObjectName("info");

    auto* pathRow = new QHBoxLayout;
    pathRow->addWidget(pathEdit, 1);
    pathRow->addWidget(browse);
    auto* form = new QFormLayout(this);
    form->addRow("Export as", target);
    form->addRow("Resolution", preset);
    form->addRow("Frame rate", fps);
    form->addRow("Quality", quality);
    if (range.second > range.first) {
        rangeBox = new QCheckBox(QString("Range only  (%1 s to %2 s)").arg(range.first, 0, 'f', 2).arg(range.second, 0, 'f', 2));
        rangeBox->setObjectName("rangeOnly");
        rangeBox->setChecked(true);
        form->addRow(rangeBox);
        connect(rangeBox, &QCheckBox::toggled, this, [this] { refresh(); });
    }
    form->addRow("Save to", pathRow);
    form->addRow("Estimate", info);
    auto* ok = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    ok->button(QDialogButtonBox::Ok)->setText("Export");
    form->addRow(ok);
    connect(ok, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(ok, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString p = QFileDialog::getSaveFileName(this, "Export video", pathEdit->text(), QString("%1 (*.%2)").arg(suffix().toUpper(), suffix()));
        if (!p.isEmpty()) pathEdit->setText(p);
    });
    connect(target, &QComboBox::currentIndexChanged, this, [this](int i) {
        const ExportTarget& t = kExportTargets[i];
        preset->setCurrentIndex(t.preset);
        fps->setCurrentIndex(t.fps);
        quality->setCurrentIndex(t.quality);
        const bool sound = suffix() == "mp3" || suffix() == "wav";
        for (QComboBox* c : {preset, fps}) c->setEnabled(!sound);
        quality->setEnabled(suffix() == "mp4");
        const QFileInfo f(pathEdit->text().trimmed());
        if (!f.fileName().isEmpty()) pathEdit->setText(QDir(f.path()).filePath(f.completeBaseName() + "." + suffix()));
        refresh();
    });
    for (QComboBox* c : {preset, fps, quality}) connect(c, &QComboBox::currentIndexChanged, this, [this] { refresh(); });
    refresh();
}

QString ExportDialog::suffix() const { return kExportTargets[target->currentIndex()].suffix; }

ExportSettings ExportDialog::settings() const {
    ExportSettings s;
    s.path = pathEdit->text().trimmed();
    if (!s.path.isEmpty() && QFileInfo(s.path).suffix().toLower() != suffix()) s.path += "." + suffix();   // the ending chooses the format
    const QSize z = exportSize(tl, preset->currentIndex());
    s.width = z.width(); s.height = z.height();
    s.fps = fps->currentIndex() ? kExportFps[fps->currentIndex()] : tl.fps;
    s.videoKbps = exportKbps(z, s.fps, quality->currentIndex());
    return s;
}

bool ExportDialog::rangeOnly() const { return rangeBox && rangeBox->isChecked(); }

void ExportDialog::refresh() {
    const ExportSettings s = settings();
    const double dur = rangeOnly() ? range.second - range.first : tl.duration();
    if (suffix() == "gif") { info->setText(QString("%1x%2, %3 fps. Keep it short: a GIF gets large quickly.").arg(s.width).arg(s.height).arg(s.fps)); return; }
    if (suffix() != "mp4") { info->setText(QString("about %1 MB").arg((suffix() == "mp3" ? 256 : 1536) * dur / 8000, 0, 'f', 1)); return; }
    const double mb = (s.videoKbps + 128) * dur / 8 / 1000;   // 128 kbps AAC
    info->setText(QString("%1x%2, %3 kbps, about %4").arg(s.width).arg(s.height).arg(s.videoKbps)
                  .arg(mb >= 1000 ? QString::number(mb / 1000, 'f', 2) + " GB" : QString::number(mb, 'f', 1) + " MB"));
}

static int attributesOff = 0;   // what the user unticked last time

AttributesDialog::AttributesDialog(int available, QWidget* parent) : QDialog(parent) {
    static const std::pair<int, const char*> names[] = {
        {AttrTransform, "Position, size, rotation, opacity and crop"}, {AttrBlend, "Blend mode"}, {AttrColour, "Colour"},
        {AttrEffects, "Effects"}, {AttrMask, "Mask"}, {AttrBackground, "Background fill"}, {AttrAnimation, "In / out animation"},
        {AttrTextStyle, "Text style"}, {AttrAudio, "Volume, fades and noise reduction"}};
    setWindowTitle("Paste attributes");
    auto* l = new QVBoxLayout(this);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Paste");
    const auto refresh = [this, buttons] { buttons->button(QDialogButtonBox::Ok)->setEnabled(chosen()); };
    for (const auto& [a, name] : names) {
        if (!(available & a)) continue;
        auto* b = new QCheckBox(name);
        b->setChecked(!(attributesOff & a));
        connect(b, &QCheckBox::toggled, this, refresh);
        l->addWidget(b);
        boxes.emplace_back(a, b);
    }
    l->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        for (const auto& [a, b] : boxes) attributesOff = b->isChecked() ? attributesOff & ~a : attributesOff | a;
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    refresh();
}

int AttributesDialog::chosen() const {
    int m = 0;
    for (const auto& [a, b] : boxes) if (b->isChecked()) m |= a;
    return m;
}

ExportProgress::ExportProgress(const Timeline& timeline, const ExportSettings& settings, QWidget* parent)
    : QDialog(parent), tl(timeline), s(settings) {
    setWindowTitle("Exporting");
    setMinimumWidth(380);
    bar = new QProgressBar; bar->setRange(0, 1000);
    text = new QLabel("Starting...");
    cancelBtn = new QPushButton("Cancel");
    auto* l = new QVBoxLayout(this);
    l->addWidget(bar);
    l->addWidget(text);
    l->addWidget(cancelBtn, 0, Qt::AlignRight);
    connect(cancelBtn, &QPushButton::clicked, this, [this] { reject(); });

    auto* ui = new QTimer(this);
    connect(ui, &QTimer::timeout, this, [this] {
        const double p = pct;
        bar->setValue(int(p * 1000));
        const double el = clock.elapsed() / 1000.0;
        auto fmt = [](double sec) { return QString("%1:%2").arg(int(sec) / 60).arg(int(sec) % 60, 2, 10, QChar('0')); };
        text->setText(QString("%1%  -  elapsed %2  -  left %3").arg(int(p * 100)).arg(fmt(el))
                      .arg(p > 0.02 ? fmt(el * (1 - p) / p) : QString("estimating...")));
    });
    ui->start(250);

    worker = QThread::create([this] {
        err = exportTimeline(tl, s, [this](double p) { pct = p; }, cancel);
    });
    worker->setParent(this);
    connect(worker, &QThread::finished, this, [this] { done(cancel ? Rejected : Accepted); });
    clock.start();
    worker->start(QThread::LowPriority);
}

ExportProgress::~ExportProgress() {
    cancel = true;
    worker->wait();
}

void ExportProgress::reject() {
    cancel = true;
    cancelBtn->setEnabled(false);
    cancelBtn->setText("Cancelling...");   // the thread's finished signal closes the dialog
}

namespace {
class EditKeysGuard : public QObject {
public:
    using QObject::QObject;
protected:
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() != QEvent::ShortcutOverride) return false;
        switch (static_cast<QKeyEvent*>(e)->key()) {
        case Qt::Key_Up: case Qt::Key_Down: case Qt::Key_Left: case Qt::Key_Right:
        case Qt::Key_Home: case Qt::Key_End: case Qt::Key_PageUp: case Qt::Key_PageDown: break;
        default: return false;
        }
        for (QObject* w = o; w; w = w->parent())   // a spin box's inner line edit counts as the spin box
            if (qobject_cast<QAbstractSpinBox*>(w) || qobject_cast<QAbstractSlider*>(w) ||
                qobject_cast<QComboBox*>(w) || qobject_cast<QAbstractItemView*>(w)) {
                e->accept();                       // the widget gets the key, the shortcut does not fire
                return true;
            } else if (w->isWidgetType() && static_cast<QWidget*>(w)->isWindow()) {
                break;
            }
        return false;
    }
};
}  // namespace

void installEditKeysGuard(QObject* app) { app->installEventFilter(new EditKeysGuard(app)); }
