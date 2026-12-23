#include "theme.h"
#include "media.h"
#include <QtWidgets>
#include <QIconEngine>
#include <algorithm>
#include <cmath>
#define NOMINMAX
#include <windows.h>

namespace theme {

// ---- motion ----

bool reducedMotion() {
    BOOL on = TRUE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0) && !on;
}

static QEasingCurve bezier(double x1, double y1, double x2, double y2) {
    QEasingCurve c(QEasingCurve::BezierSpline);
    c.addCubicBezierSegment(QPointF(x1, y1), QPointF(x2, y2), QPointF(1, 1));
    return c;
}
QEasingCurve easeOut() { return bezier(0.23, 1, 0.32, 1); }
QEasingCurve easeInOut() { return bezier(0.77, 0, 0.175, 1); }

// ---- icons: 24x24 grid, strokes only ----

static QPainterPath shape(const QString& n) {
    QPainterPath p;
    auto line = [&](double a, double b, double c, double d) { p.moveTo(a, b); p.lineTo(c, d); };
    auto poly = [&](std::initializer_list<QPointF> pts, bool close = false) {
        bool first = true;
        for (const QPointF& q : pts) { first ? p.moveTo(q) : p.lineTo(q); first = false; }
        if (close) p.closeSubpath();
    };
    auto corners = [&] {
        poly({{4, 9}, {4, 4}, {9, 4}}); poly({{15, 4}, {20, 4}, {20, 9}});
        poly({{20, 15}, {20, 20}, {15, 20}}); poly({{9, 20}, {4, 20}, {4, 15}});
    };
    auto tray = [&] { poly({{5, 15}, {5, 19}, {19, 19}, {19, 15}}); };
    auto eye = [&] { p.moveTo(2, 12); p.quadTo(12, 3, 22, 12); p.quadTo(12, 21, 2, 12); p.addEllipse(QPointF(12, 12), 3, 3); };
    auto lens = [&] { p.addEllipse(QPointF(11, 11), 6, 6); line(15.5, 15.5, 20, 20); line(8.5, 11, 13.5, 11); };
    auto lockBody = [&] { p.addRoundedRect(QRectF(6, 11, 12, 9), 2, 2); };

    if (n == "play") poly({{8, 5}, {19, 12}, {8, 19}}, true);
    else if (n == "pause") { line(9, 6, 9, 18); line(15, 6, 15, 18); }
    else if (n == "split") { line(12, 3, 12, 21); p.addRoundedRect(QRectF(4, 8, 5, 8), 1, 1); p.addRoundedRect(QRectF(15, 8, 5, 8), 1, 1); }
    else if (n == "delete") { line(5, 7, 19, 7); poly({{10, 7}, {10, 4}, {14, 4}, {14, 7}}); poly({{7, 7}, {8, 20}, {16, 20}, {17, 7}}); }
    else if (n == "ripple") { line(4, 6, 4, 18); line(20, 6, 20, 18); line(8, 12, 16, 12); poly({{13, 9}, {16, 12}, {13, 15}}); }
    else if (n == "undo" || n == "redo") {
        poly({{9, 6}, {5, 10}, {9, 14}});
        p.moveTo(5, 10); p.lineTo(14, 10); p.cubicTo(17.5, 10, 19.5, 12, 19.5, 14.5); p.cubicTo(19.5, 17, 17.5, 19, 14, 19); p.lineTo(9, 19);
        if (n == "redo") p = QTransform(-1, 0, 0, 1, 24, 0).map(p);
    }
    else if (n == "text") { line(5, 6, 19, 6); line(12, 6, 12, 19); line(9, 19, 15, 19); }
    else if (n == "freeze") for (int k = 0; k < 3; ++k) {
        const double a = k * 3.14159265358979 / 3;
        line(12 - 9 * std::cos(a), 12 - 9 * std::sin(a), 12 + 9 * std::cos(a), 12 + 9 * std::sin(a));
    }
    else if (n == "detach") { const double h[] = {3, 8, 12, 7, 4}; for (int k = 0; k < 5; ++k) line(5 + 3.5 * k, 12 - h[k] / 2 * 1.2, 5 + 3.5 * k, 12 + h[k] / 2 * 1.2); line(3, 20, 21, 20); }
    else if (n == "import") { line(12, 4, 12, 15); poly({{8, 11}, {12, 15}, {16, 11}}); tray(); }
    else if (n == "export") { line(12, 15, 12, 4); poly({{8, 8}, {12, 4}, {16, 8}}); tray(); }
    else if (n == "save") { p.addRoundedRect(QRectF(5, 4, 14, 16), 2, 2); p.addRect(QRectF(8, 4, 7, 5)); p.addRect(QRectF(8, 14, 8, 6)); }
    else if (n == "open") { poly({{3, 18}, {3, 6}, {9, 6}, {11, 8}, {19, 8}, {19, 10}}); poly({{3, 18}, {6, 10}, {22, 10}, {19, 18}}, true); }
    else if (n == "new") { poly({{6, 3}, {14, 3}, {19, 8}, {19, 21}, {6, 21}}, true); poly({{14, 3}, {14, 8}, {19, 8}}); line(9.5, 15, 15.5, 15); line(12.5, 12, 12.5, 18); }
    else if (n == "snap") { p.moveTo(7, 4); p.lineTo(7, 12); p.arcTo(QRectF(7, 7, 10, 10), 180, 180); p.lineTo(17, 4); line(4.5, 4, 9.5, 4); line(14.5, 4, 19.5, 4); }
    else if (n == "magnet") { p.addRoundedRect(QRectF(6, 8, 6, 8), 1, 1); p.addRoundedRect(QRectF(13, 8, 7, 8), 1, 1); line(3, 5, 3, 19); }
    else if (n == "menu") { line(5, 7, 19, 7); line(5, 12, 19, 12); line(5, 17, 19, 17); }
    else if (n == "link") {
        poly({{10, 8}, {7, 8}}); p.moveTo(7, 8); p.arcTo(QRectF(3, 8, 8, 8), 90, 180); p.lineTo(10, 16);
        poly({{14, 8}, {17, 8}}); p.moveTo(17, 8); p.arcTo(QRectF(13, 8, 8, 8), 90, -180); p.lineTo(14, 16);
        line(8.5, 12, 15.5, 12);
    }
    else if (n == "marker") { line(6, 21, 6, 4); poly({{6, 5}, {18, 5}, {15, 9}, {18, 13}, {6, 13}}); }
    else if (n == "zoom-in") { lens(); line(11, 8.5, 11, 13.5); }
    else if (n == "zoom-out") lens();
    else if (n == "fit") { line(4, 5, 4, 19); line(20, 5, 20, 19); line(8, 12, 16, 12); poly({{11, 9}, {8, 12}, {11, 15}}); poly({{13, 9}, {16, 12}, {13, 15}}); }
    else if (n == "fullscreen") corners();
    else if (n == "volume") { poly({{4, 10}, {8, 10}, {13, 6}, {13, 18}, {8, 14}, {4, 14}}, true); p.arcMoveTo(QRectF(10, 7, 10, 10), -45); p.arcTo(QRectF(10, 7, 10, 10), -45, 90); }
    else if (n == "media") { p.addRoundedRect(QRectF(3, 5, 18, 14), 2.5, 2.5); poly({{10, 9}, {15, 12}, {10, 15}}, true); }
    else if (n == "transition") { p.addRoundedRect(QRectF(3, 6, 11, 12), 2, 2); p.addRoundedRect(QRectF(10, 6, 11, 12), 2, 2); }
    else if (n == "effects") poly({{12, 3}, {14, 10}, {21, 12}, {14, 14}, {12, 21}, {10, 14}, {3, 12}, {10, 10}}, true);
    else if (n == "select") poly({{6, 4}, {6, 18}, {10, 14.5}, {13, 20}, {15.5, 18.8}, {12.5, 13.5}, {17.5, 13}}, true);
    else if (n == "blade") { poly({{4, 21}, {4, 16}, {16, 4}, {20, 8}, {8, 21}}, true); line(7.5, 13, 11, 16.5); }
    else if (n == "keyboard") {
        p.addRoundedRect(QRectF(2.5, 6, 19, 12), 2.5, 2.5);
        for (double x : {6.5, 10.5, 14.5, 18.0}) line(x, 10, x + 0.2, 10);
        line(8, 14, 16, 14);
    }
    else if (n == "eye") eye();
    else if (n == "eye-off") { eye(); line(4, 4, 20, 20); }
    else if (n == "lock") { lockBody(); p.moveTo(8, 11); p.lineTo(8, 8); p.arcTo(QRectF(8, 4, 8, 8), 180, -180); p.lineTo(16, 11); }
    else if (n == "unlock") { lockBody(); p.moveTo(8, 11); p.lineTo(8, 8); p.arcTo(QRectF(8, 4, 8, 8), 180, -180); }
    return p;
}

// Draws at any size and pixel ratio, so icons stay sharp on HiDPI screens.
class LineIcon : public QIconEngine {
public:
    explicit LineIcon(QString n) : name(std::move(n)) {}
    QIconEngine* clone() const override { return new LineIcon(name); }
    void paint(QPainter* p, const QRect& r, QIcon::Mode mode, QIcon::State state) override {
        const QColor c = mode == QIcon::Disabled ? t2 : state == QIcon::On ? accent : mode == QIcon::Active ? t0 : t1;
        const double side = std::min(r.width(), r.height());
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->translate(r.center().x() - side / 2.0 + 0.5, r.center().y() - side / 2.0 + 0.5);
        p->scale(side / 24, side / 24);
        QPen pen(c, 1.5 * 24 / side);                       // 1.5 px at any icon size
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p->setPen(pen);
        p->setBrush(Qt::NoBrush);
        p->drawPath(shape(name));
        p->restore();
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override { return scaledPixmap(size, mode, state, 1); }
    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        QPixmap pm(size * scale);
        pm.setDevicePixelRatio(scale);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(), size), mode, state);
        return pm;
    }
private:
    QString name;
};

QIcon icon(const QString& name) { return QIcon(new LineIcon(name)); }

// ---- style ----

// Small chevrons and a check mark for the stylesheet (it can only load images from files).
static void writeGlyphs(const QString& dir) {
    QDir().mkpath(dir);
    for (int scale : {1, 2}) {
        for (const char* n : {"down", "up", "check"}) {
            QImage im(10 * scale, 10 * scale, QImage::Format_ARGB32_Premultiplied);
            im.fill(Qt::transparent);
            QPainter p(&im);
            p.setRenderHint(QPainter::Antialiasing);
            p.scale(scale, scale);
            const bool check = QByteArray(n) == "check";
            QPen pen(check ? QColor(Qt::white) : t1, check ? 1.6 : 1.5);
            pen.setCapStyle(Qt::RoundCap);
            pen.setJoinStyle(Qt::RoundJoin);
            p.setPen(pen);
            if (check) p.drawPolyline(QPolygonF({{2.2, 5.2}, {4.2, 7.2}, {7.8, 2.8}}));
            else if (QByteArray(n) == "down") p.drawPolyline(QPolygonF({{2, 3.5}, {5, 6.5}, {8, 3.5}}));
            else p.drawPolyline(QPolygonF({{2, 6.5}, {5, 3.5}, {8, 6.5}}));
            p.end();
            im.save(QString("%1/%2%3.png").arg(dir, n, scale == 2 ? "@2x" : ""));
        }
    }
}

static QString css(const QString& dir) {
    QString s = R"(
QToolTip { background: @bg3; color: @t0; border: 1px solid @hover; padding: 4px 8px; }
QMainWindow { background: @bg0; }
QDialog, QMessageBox { background: @bg1; }
QWidget { color: @t0; }
QWidget:disabled { color: @t2; }
QLabel { background: transparent; }
QWidget#topBar, QWidget#toolRow { background: @bg1; border-radius: 10px; }
QFrame#sep { background: @bg3; max-width: 1px; min-width: 1px; }
QLabel#title { color: @t1; font-weight: 600; }
QLabel#timecode { color: @t0; }
QStatusBar { background: @bg0; color: @t1; }
QStatusBar::item { border: none; }
QLabel#perf { color: @t2; font-size: 8pt; }

QPushButton { background: @bg3; border: 1px solid transparent; border-radius: 6px; padding: 4px 12px; min-height: 20px; }
QPushButton:hover { background: @hover; }
QPushButton:pressed { background: @bg2; }
QPushButton:disabled { background: @bg2; color: @t2; }
QPushButton[primary="true"] { background: @acc; color: #ffffff; }
QPushButton[primary="true"]:hover { background: @accH; }
QPushButton[primary="true"]:pressed { background: @accP; }
QPushButton[flat="true"] { background: transparent; padding: 2px 8px; min-height: 18px; color: @t1; }
QPushButton[flat="true"]:hover { background: @bg3; color: @t0; }
QPushButton[flat="true"]:pressed { background: @bg2; }
QPushButton#sectionHead { text-align: left; font-weight: 600; color: @t0; padding: 2px 4px; }

QToolButton { background: transparent; border: none; border-radius: 6px; padding: 5px 8px; }
QToolButton::menu-indicator { image: none; width: 0; }
QToolButton:hover { background: @bg3; }
QToolButton:pressed { background: @bg2; }
QToolButton:checked { background: rgba(61,139,253,45); }
QToolButton[primary="true"] { background: rgba(61,139,253,40); color: @accH; font-weight: 600; }
QToolButton[primary="true"]:hover { background: rgba(61,139,253,70); }
QToolButton[primary="true"]:pressed { background: rgba(61,139,253,25); }
QToolButton:disabled { background: transparent; color: @t2; }

QLineEdit, QPlainTextEdit, QSpinBox, QDoubleSpinBox, QComboBox {
  background: @bg1; border: 1px solid @bg3; border-radius: 6px; padding: 3px 8px; min-height: 20px;
  selection-background-color: @acc; selection-color: #ffffff; }
QPlainTextEdit { padding: 4px 8px; }
QLineEdit:hover, QPlainTextEdit:hover, QSpinBox:hover, QDoubleSpinBox:hover, QComboBox:hover { border-color: @hover; }
QLineEdit:focus, QPlainTextEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus, QComboBox:on { border-color: @acc; }
QSpinBox, QDoubleSpinBox { padding-right: 18px; }
QSpinBox::up-button, QDoubleSpinBox::up-button { subcontrol-origin: border; subcontrol-position: top right; width: 16px; border: none; border-top-right-radius: 6px; }
QSpinBox::down-button, QDoubleSpinBox::down-button { subcontrol-origin: border; subcontrol-position: bottom right; width: 16px; border: none; border-bottom-right-radius: 6px; }
QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover, QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover { background: @bg3; }
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: url("@dir/up.png"); width: 10px; height: 10px; }
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: url("@dir/down.png"); width: 10px; height: 10px; }
QComboBox { padding-right: 24px; }
QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: center right; width: 22px; border: none; }
QComboBox::down-arrow { image: url("@dir/down.png"); width: 10px; height: 10px; }
QComboBox QAbstractItemView { background: @bg2; border: 1px solid @bg3; border-radius: 6px; padding: 4px; outline: 0;
  selection-background-color: @acc; selection-color: #ffffff; }
QComboBox QAbstractItemView::item { min-height: 24px; padding-left: 6px; border-radius: 4px; }

QCheckBox { spacing: 8px; background: transparent; }
QCheckBox::indicator { width: 16px; height: 16px; border-radius: 4px; border: 1px solid @t2; background: @bg1; }
QCheckBox::indicator:hover { border-color: @t1; }
QCheckBox::indicator:checked { background: @acc; border-color: @acc; image: url("@dir/check.png"); }

QSlider::groove:horizontal { height: 4px; background: @bg3; border-radius: 2px; }
QSlider::sub-page:horizontal { background: @acc; border-radius: 2px; }
QSlider::handle:horizontal { background: @t0; width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; }
QSlider::handle:horizontal:hover { background: #ffffff; }
QSlider::handle:horizontal:pressed { background: @accH; }

QGroupBox { background: @bg1; border: 1px solid @bg3; border-radius: 10px; margin-top: 0; }
QScrollArea { background: transparent; border: none; }
QScrollArea > QWidget > QWidget { background: transparent; }

QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: @bg3; border-radius: 3px; min-height: 28px; }
QScrollBar::handle:horizontal { background: @bg3; border-radius: 3px; min-width: 28px; }
QScrollBar::handle:hover { background: @hover; }
QScrollBar::handle:pressed { background: @t2; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QSplitter::handle { background: transparent; }
QSplitter::handle:hover { background: rgba(61,139,253,90); }

QMenu { background: @bg2; border: 1px solid @bg3; border-radius: 8px; padding: 4px; }
QMenu::item { padding: 6px 24px 6px 12px; border-radius: 4px; }
QMenu::item:selected { background: @bg3; }
QMenu::item:disabled { color: @t2; }
QMenu::separator { height: 1px; background: @bg3; margin: 4px 8px; }

QProgressBar { background: @bg3; border: none; border-radius: 6px; min-height: 12px; max-height: 12px; text-align: center; color: @t0; }
QProgressBar::chunk { background: @acc; border-radius: 6px; }
QProgressBar#proxyBar { min-height: 6px; max-height: 6px; border-radius: 3px; }
QProgressBar#proxyBar::chunk { border-radius: 3px; }

QListView, QListWidget { background: @bg1; border: 1px solid @bg3; border-radius: 10px; padding: 8px; outline: 0; }
QListView::item { border-radius: 8px; padding: 4px; color: @t1; }
QListView::item:hover { background: @bg2; color: @t0; }
QListView::item:selected { background: rgba(61,139,253,55); color: @t0; }
)";
    const std::pair<const char*, QColor> tokens[] = {
        {"@accH", accentHover}, {"@accP", accentPressed}, {"@acc", accent}, {"@bg0", bg0}, {"@bg1", bg1}, {"@bg2", bg2},
        {"@bg3", bg3}, {"@hover", hover}, {"@t0", t0}, {"@t1", t1}, {"@t2", t2}};
    for (const auto& [k, v] : tokens) s.replace(k, v.name());
    return s.replace("@dir", dir);
}

void apply() {
    QApplication::setStyle("Fusion");
    QPalette pal;
    pal.setColor(QPalette::Window, bg1);
    pal.setColor(QPalette::WindowText, t0);
    pal.setColor(QPalette::Base, bg1);
    pal.setColor(QPalette::AlternateBase, bg2);
    pal.setColor(QPalette::Text, t0);
    pal.setColor(QPalette::Button, bg3);
    pal.setColor(QPalette::ButtonText, t0);
    pal.setColor(QPalette::ToolTipBase, bg3);
    pal.setColor(QPalette::ToolTipText, t0);
    pal.setColor(QPalette::PlaceholderText, t2);
    pal.setColor(QPalette::Highlight, accent);
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::Disabled, QPalette::WindowText, t2);
    pal.setColor(QPalette::Disabled, QPalette::Text, t2);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, t2);
    QApplication::setPalette(pal);
    QApplication::setFont(QFont("Segoe UI", 9));
    const QString dir = dataDir() + "/cache/theme";
    writeGlyphs(dir);
    qApp->setStyleSheet(css(dir));
}

// ---- toasts ----

namespace {
constexpr int kRise = 8, kGap = 8, kBottom = 56;

class Toast : public QWidget {
public:
    std::function<void(Toast*)> onGone;
    int baseY = 0;
    bool placed = false;

    Toast(QWidget* win, const QString& t) : QWidget(win) {
        setObjectName("toast");
        setCursor(Qt::PointingHandCursor);
        const QFontMetrics fm(font());
        text = fm.elidedText(t, Qt::ElideRight, std::max(120, win->width() - 96));
        resize(fm.horizontalAdvance(text) + 32, fm.height() + 20);
        connect(&fade, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { e = v.toDouble(); place(); });
        connect(&fade, &QVariantAnimation::finished, this, [this] { if (leaving) { hide(); onGone(this); } });
        connect(&slide, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { baseY = v.toInt(); place(); });
        life.setSingleShot(true);
        connect(&life, &QTimer::timeout, this, [this] { dismiss(); });
    }

    void enter() {
        fade.setStartValue(0.0); fade.setEndValue(1.0);
        fade.setDuration(reducedMotion() ? 100 : 200);
        fade.setEasingCurve(easeOut());
        fade.start();
        life.start(onClick ? 5000 : 2000);   // a toast with an action stays long enough to click
    }
    // Exits are faster than entries. Starts from where the entry is now, so it never jumps.
    void dismiss() {
        if (leaving) return;
        leaving = true;
        life.stop();
        fade.stop();
        fade.setStartValue(e); fade.setEndValue(0.0);
        fade.setDuration(reducedMotion() ? 70 : 140);
        fade.setEasingCurve(easeOut());
        fade.start();
    }
    void moveTo(int y) {    // a running slide is retargeted from its current position
        if (!placed) { baseY = y; placed = true; place(); return; }
        slide.stop();
        if (reducedMotion()) { baseY = y; place(); return; }
        slide.setStartValue(baseY); slide.setEndValue(y);
        slide.setDuration(220);
        slide.setEasingCurve(easeInOut());
        slide.start();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setOpacity(e);
        p.setBrush(bg3);
        p.setPen(QPen(hover, 1));
        p.drawRoundedRect(QRectF(0.5, 0.5, width() - 1, height() - 1), kPanelRadius, kPanelRadius);
        p.setPen(t0);
        p.drawText(rect(), Qt::AlignCenter, text);
    }
    void mousePressEvent(QMouseEvent*) override { if (onClick) onClick(); dismiss(); }

public:
    std::function<void()> onClick;   // optional action ("click to open the folder")

private:
    void place() {
        move((parentWidget()->width() - width()) / 2, baseY + (reducedMotion() ? 0 : int(std::lround(kRise * (1 - e)))));
        update();
    }
    QString text;
    QVariantAnimation fade, slide;
    QTimer life;
    double e = 0;
    bool leaving = false;
};

struct Host : QObject {
    std::vector<Toast*> items;      // oldest first; the newest sits lowest
    void reflow(QWidget* win) {
        int y = win->height() - kBottom;
        for (size_t i = items.size(); i-- > 0;) {
            y -= items[i]->height();
            items[i]->moveTo(y);
            y -= kGap;
        }
    }
};
}  // namespace

void toast(QWidget* window, const QString& text, std::function<void()> onClick) {
    window = window->window();
    auto* host = static_cast<Host*>(window->findChild<QObject*>("toastHost", Qt::FindDirectChildrenOnly));
    if (!host) { host = new Host; host->setObjectName("toastHost"); host->setParent(window); }
    auto* t = new Toast(window, text);
    if (onClick) { t->onClick = std::move(onClick); t->setCursor(Qt::PointingHandCursor); }
    t->onGone = [host, window](Toast* gone) {
        host->items.erase(std::remove(host->items.begin(), host->items.end(), gone), host->items.end());
        gone->deleteLater();
        host->reflow(window);
    };
    host->items.push_back(t);
    host->reflow(window);
    t->show();
    t->raise();
    t->enter();
}

}  // namespace theme
