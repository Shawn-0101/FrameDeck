#include "prefs.h"
#include <QtWidgets>
#include <algorithm>
#include <cmath>

Prefs Prefs::load(const QString& dir) {
    Prefs p;
    QFile f(dir + "/cache/prefs.json");
    if (!f.open(QIODevice::ReadOnly)) return p;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    const auto num = [&](const char* k, double now, double lo, double hi) {
        const double v = o.value(k).toDouble(now);
        return std::isfinite(v) ? std::clamp(v, lo, hi) : now;
    };
    p.previewQuality = int(num("previewQuality", p.previewQuality, 0, 2));
    p.photoSeconds = num("photoSeconds", p.photoSeconds, 0.1, 600);
    p.autosaveSeconds = int(num("autosaveSeconds", p.autosaveSeconds, 10, 3600));
    p.stepFrames = int(num("stepFrames", p.stepFrames, 2, 300));
    p.proxies = o.value("proxies").toBool(p.proxies);
    p.meter = o.value("meter").toBool(p.meter);
    p.scopes = o.value("scopes").toBool(p.scopes);
    return p;
}

bool Prefs::save(const QString& dir) const {
    QDir().mkpath(dir + "/cache");
    QSaveFile f(dir + "/cache/prefs.json");
    return f.open(QIODevice::WriteOnly)
        && f.write(QJsonDocument(QJsonObject{{"previewQuality", previewQuality}, {"photoSeconds", photoSeconds}, {"autosaveSeconds", autosaveSeconds},
                                             {"stepFrames", stepFrames}, {"proxies", proxies}, {"meter", meter}, {"scopes", scopes}}).toJson()) >= 0
        && f.commit();
}

PrefsDialog::PrefsDialog(const Prefs& now, const QString& cacheDir, std::function<qint64()> clean, QWidget* parent) : QDialog(parent), p(now) {
    setWindowTitle("Preferences");
    setMinimumWidth(420);
    auto* form = new QFormLayout(this);
    form->setVerticalSpacing(10);
    const auto check = [&](const char* name, const QString& text, bool Prefs::*m) {
        auto* b = new QCheckBox(text);
        b->setObjectName(name);
        b->setChecked(p.*m);
        connect(b, &QCheckBox::toggled, this, [this, m](bool on) { p.*m = on; });
        form->addRow(b);
    };
    auto* q = new QComboBox;
    q->setObjectName("previewQuality");
    q->addItems({"Full", "Half", "Quarter"});
    q->setCurrentIndex(p.previewQuality);
    connect(q, &QComboBox::currentIndexChanged, this, [this](int i) { p.previewQuality = i; });
    form->addRow("Preview quality at the start", q);
    auto* photo = new QDoubleSpinBox;
    photo->setObjectName("photoSeconds");
    photo->setRange(0.1, 600);
    photo->setDecimals(1);
    photo->setSuffix(" s");
    photo->setValue(p.photoSeconds);
    connect(photo, &QDoubleSpinBox::valueChanged, this, [this](double v) { p.photoSeconds = v; });
    form->addRow("Length of a new photo", photo);
    const auto whole = [&](const char* name, const QString& label, const QString& suffix, int lo, int hi, int Prefs::*m) {
        auto* b = new QSpinBox;
        b->setObjectName(name);
        b->setRange(lo, hi);
        b->setSuffix(suffix);
        b->setValue(p.*m);
        connect(b, &QSpinBox::valueChanged, this, [this, m](int v) { p.*m = v; });
        form->addRow(label, b);
    };
    whole("stepFrames", "Big step (Shift + arrow keys)", " frames", 2, 300, &Prefs::stepFrames);
    whole("autosaveSeconds", "Save unsaved work every", " s", 10, 3600, &Prefs::autosaveSeconds);
    check("proxies", "Make small preview copies of large clips (smoother editing)", &Prefs::proxies);
    check("meter", "Show the sound meter", &Prefs::meter);
    check("scopes", "Show the colour scopes", &Prefs::scopes);

    auto* size = new QLabel;
    const auto measure = [size, cacheDir] {
        qint64 bytes = 0;
        QDirIterator it(cacheDir, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) { it.next(); bytes += it.fileInfo().size(); }
        size->setText(QLocale().formattedDataSize(bytes));
    };
    measure();
    auto* free = new QPushButton("Delete unused files");
    free->setObjectName("clean");
    free->setToolTip("Deletes preview copies, thumbnails and waveforms of files that are not open now. FrameDeck makes them again when it needs them.");
    connect(free, &QPushButton::clicked, this, [this, clean, measure] {
        if (QMessageBox::question(this, "Delete unused files", "Delete the preview copies of all files that are not open now?\n"
                                  "Your videos and projects are not touched. FrameDeck makes the copies again when it needs them.") != QMessageBox::Yes) return;
        clean();
        measure();
    });
    auto* row = new QHBoxLayout;
    row->addWidget(size, 1);
    row->addWidget(free);
    form->addRow("Disk space for previews", row);

    form->addRow(new QLabel("FrameDeck " FD_VERSION));
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(box);
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
}
