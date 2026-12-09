#include "startscreen.h"
#include "theme.h"
#include <QtWidgets>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <algorithm>
#include <functional>

static QString recentFile(const QString& root) { return root + "/cache/recent.json"; }
static QString clean(const QString& p) { return QDir::cleanPath(QFileInfo(p).absoluteFilePath()); }

QStringList loadRecent(const QString& root) {
    QFile f(recentFile(root));
    if (!f.open(QIODevice::ReadOnly)) return {};
    QStringList out;
    for (const QJsonValue& v : QJsonDocument::fromJson(f.readAll()).array())
        if (v.isString() && !v.toString().isEmpty()) out << v.toString();
    return out.mid(0, 10);
}

static void saveRecent(const QString& root, const QStringList& l) {
    QDir().mkpath(root + "/cache");
    QSaveFile f(recentFile(root));
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write(QJsonDocument(QJsonArray::fromStringList(l)).toJson());
    f.commit();
}

void addRecent(const QString& root, const QString& path) {
    QStringList l = loadRecent(root);
    const QString p = clean(path);
    l.removeIf([&](const QString& x) { return x.compare(p, Qt::CaseInsensitive) == 0; });   // Windows paths: case-blind
    l.prepend(p);
    saveRecent(root, l.mid(0, 10));
}

void removeRecent(const QString& root, const QString& path) {
    QStringList l = loadRecent(root);
    const QString p = clean(path);
    l.removeIf([&](const QString& x) { return x.compare(p, Qt::CaseInsensitive) == 0; });
    saveRecent(root, l);
}

namespace {
// One recent project: name, folder and date. A missing file is greyed out and offers Remove instead.
class RecentRow : public QFrame {
public:
    std::function<void()> onClick;
    RecentRow(const QFileInfo& fi, std::function<void()> remove) {
        const bool missing = !fi.exists();
        setObjectName("recentRow");
        setProperty("missing", missing);
        setAttribute(Qt::WA_StyledBackground);
        if (!missing) setCursor(Qt::PointingHandCursor);
        auto* h = new QHBoxLayout(this);
        h->setContentsMargins(12, 8, 8, 8);
        auto* v = new QVBoxLayout;
        v->setSpacing(0);
        auto* name = new QLabel(fi.completeBaseName());
        name->setObjectName("rowName");
        auto* path = new QLabel(QDir::toNativeSeparators(fi.absolutePath()));
        path->setObjectName("rowPath");
        path->setToolTip(QDir::toNativeSeparators(fi.absoluteFilePath()));
        path->setMinimumWidth(1);                    // a long folder is cut, it never widens the row
        path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        v->addWidget(name);
        v->addWidget(path);
        h->addLayout(v, 1);
        auto* date = new QLabel(missing ? "File not found" : fi.lastModified().toString("d MMM yyyy, HH:mm"));
        date->setObjectName("rowDate");
        h->addWidget(date);
        if (missing) {
            auto* b = new QPushButton("Remove");
            b->setProperty("flat", true);
            b->setFocusPolicy(Qt::NoFocus);
            connect(b, &QPushButton::clicked, this, [remove] { remove(); });
            h->addWidget(b);
        }
    }
protected:
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (!property("missing").toBool() && onClick && rect().contains(e->position().toPoint())) onClick();
    }
};
}  // namespace

StartScreen::StartScreen(QString r, QWidget* parent) : QWidget(parent), root(std::move(r)) {
    setObjectName("startScreen");
    setAcceptDrops(true);
    setStyleSheet(QString(R"(
QLabel#startTitle { font-size: 26pt; font-weight: 600; }
QLabel#startSub, QLabel#rowPath, QLabel#rowDate, QLabel#startHead { color: %1; }
QLabel#startHint, QLabel#startNone { color: %2; }
QLabel#startHead { font-weight: 600; }
QLabel#rowName { font-weight: 600; }
QLabel#rowPath, QLabel#rowDate { font-size: 8pt; }
QFrame#recentRow { background: %3; border-radius: 8px; }
QFrame#recentRow[missing="false"]:hover { background: %4; }
QFrame#recentRow[missing="true"] QLabel { color: %2; }
QPushButton#startBtn { min-height: 28px; font-weight: 600; border-radius: 8px; }
)").arg(theme::t1.name(), theme::t2.name(), theme::bg1.name(), theme::bg2.name()));

    auto* outer = new QVBoxLayout(this);
    auto* col = new QWidget;
    col->setFixedWidth(560);
    auto* v = new QVBoxLayout(col);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    auto* title = new QLabel("FrameDeck");
    title->setObjectName("startTitle");
    auto* sub = new QLabel("Cut, arrange and export your videos.");
    sub->setObjectName("startSub");
    v->addWidget(title);
    v->addSpacing(4);
    v->addWidget(sub);
    v->addSpacing(28);

    auto* btns = new QHBoxLayout;
    btns->setSpacing(12);
    auto* nb = new QPushButton(theme::icon("new"), " New project");
    nb->setProperty("primary", true);
    auto* ob = new QPushButton(theme::icon("open"), " Open project");
    for (QPushButton* b : {nb, ob}) {
        b->setObjectName("startBtn");
        b->setIconSize({18, 18});
        b->setFocusPolicy(Qt::NoFocus);
        btns->addWidget(b, 1);
    }
    connect(nb, &QPushButton::clicked, this, &StartScreen::newRequested);
    connect(ob, &QPushButton::clicked, this, &StartScreen::openRequested);
    v->addLayout(btns);
    v->addSpacing(32);

    auto* head = new QLabel("Recent projects");
    head->setObjectName("startHead");
    v->addWidget(head);
    v->addSpacing(8);
    list = new QWidget;
    auto* lv = new QVBoxLayout(list);
    lv->setContentsMargins(0, 0, 0, 0);
    lv->setSpacing(4);
    v->addWidget(list);
    v->addSpacing(24);
    auto* hint = new QLabel("Or drag a folder of videos, photos or music onto this window.");
    hint->setObjectName("startHint");
    v->addWidget(hint);

    outer->addStretch(2);
    outer->addWidget(col, 0, Qt::AlignHCenter);
    outer->addStretch(3);
    reload();
}

void StartScreen::reload() {
    auto* lv = static_cast<QVBoxLayout*>(list->layout());
    while (QLayoutItem* it = lv->takeAt(0)) { delete it->widget(); delete it; }
    const QStringList paths = loadRecent(root);
    if (paths.isEmpty()) {
        auto* none = new QLabel("Projects you open or save will show up here.");
        none->setObjectName("startNone");
        lv->addWidget(none);
    }
    for (const QString& p : paths) {
        auto* row = new RecentRow(QFileInfo(p), [this, p] {
            removeRecent(root, p);
            QTimer::singleShot(0, this, [this] { reload(); });   // the Remove button that was clicked is part of the old list
        });
        row->onClick = [this, p] { emit recentRequested(p); };
        lv->addWidget(row);
    }
}

void StartScreen::dragEnterEvent(QDragEnterEvent* e) {
    if (!e->mimeData()->hasUrls()) return;
    dropping = true;
    update();
    e->acceptProposedAction();
}

void StartScreen::dropEvent(QDropEvent* e) {
    dropping = false;
    update();
    QStringList paths;
    for (const QUrl& u : e->mimeData()->urls()) if (u.isLocalFile()) paths << u.toLocalFile();
    e->acceptProposedAction();
    if (!paths.isEmpty()) emit mediaDropped(paths);
}

void StartScreen::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), theme::bg0);
    if (!dropping) return;
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(theme::accent, 2, Qt::DashLine));
    p.setBrush(theme::withAlpha(theme::accent, 18));
    p.drawRoundedRect(QRectF(rect()).adjusted(16, 16, -16, -16), theme::kPanelRadius, theme::kPanelRadius);
}
