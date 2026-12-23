#include "preview.h"
#include "theme.h"
#include <QMouseEvent>
#include <QPainter>
#include <algorithm>
#include <cmath>

PreviewWidget::PreviewWidget(QWidget* parent) : QWidget(parent) { setMouseTracking(true); }

QRectF PreviewWidget::picture() const {
    const QSizeF s = QSizeF(canvas).scaled(size(), Qt::KeepAspectRatio) * z;
    return {QPointF(width() / 2.0 + pan.x() - s.width() / 2, height() / 2.0 + pan.y() - s.height() / 2), s};
}

QSize PreviewWidget::renderSize() const {
    const QSize fit = canvas.scaled(pixelBox(), Qt::KeepAspectRatio);
    return (fit * z).boundedTo(canvas.expandedTo(fit));
}

void PreviewWidget::clampPan() {
    const QSizeF s = picture().size();
    const double mx = std::max(0.0, (s.width() - width()) / 2), my = std::max(0.0, (s.height() - height()) / 2);
    pan = {std::clamp(pan.x(), -mx, mx), std::clamp(pan.y(), -my, my)};
}

void PreviewWidget::setZoom(double zoom, QPointF at) {
    zoom = std::clamp(zoom, 1.0, kMaxZoom);
    if (std::abs(zoom - z) < 1e-9) return;
    const QPointF c(width() / 2.0, height() / 2.0);
    pan = at - c - (at - c - pan) * (zoom / z);
    z = zoom;
    clampPan();
    update();
    if (onResize) onResize();
}

void PreviewWidget::resizeEvent(QResizeEvent*) {
    clampPan();
    if (onResize) onResize();
}

void PreviewWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    const QRectF pic = picture();
    if (!img.isNull()) {
        p.setRenderHint(QPainter::SmoothPixmapTransform);   // only matters for a frame from before a resize, or above the canvas size
        p.drawImage(z == 1 ? QRectF(pic.toRect()) : pic, img);
    }
    if (guides) {
        const auto line = [&](double f, bool vertical, QColor c, int w = 1) {
            p.setPen(QPen(c, w));
            if (vertical) { const double x = std::floor(pic.left() + f * pic.width()) + 0.5; p.drawLine(QPointF(x, pic.top()), QPointF(x, pic.bottom())); }
            else { const double y = std::floor(pic.top() + f * pic.height()) + 0.5; p.drawLine(QPointF(pic.left(), y), QPointF(pic.right(), y)); }
        };
        for (bool v : {true, false}) {
            for (double f : {1 / 3.0, 2 / 3.0}) line(f, v, theme::withAlpha(Qt::white, 70));
            line(0.5, v, theme::withAlpha(theme::warn, 130));
            for (double f : v ? xLines : yLines) line(f, v, theme::accent);
        }
    }
    if (rulers) {
        p.fillRect(0, 0, width(), kRuler, theme::bg1);
        p.fillRect(0, 0, kRuler, height(), theme::bg1);
        QFont f = p.font();
        f.setPixelSize(9);
        p.setFont(f);
        const double k = pic.width() / canvas.width();       // widget pixels per canvas pixel
        double step = 1;
        for (double s : {10., 20., 50., 100., 200., 500., 1000., 2000.}) { step = s; if (s * k >= 45) break; }
        for (int v = 0; v < 2; ++v) {
            const double o = v ? pic.top() : pic.left();
            const int n = v ? canvas.height() : canvas.width(), len = v ? height() : width();
            for (int i = 0; i * step / 5 <= n; ++i) {
                const int at = int(o + i * step / 5 * k);
                if (at < kRuler || at > len) continue;
                const int tick = i % 5 ? 4 : 8;
                p.fillRect(v ? QRect(kRuler - tick, at, tick, 1) : QRect(at, kRuler - tick, 1, tick), theme::t2);
                if (i % 5) continue;
                p.setPen(theme::t1);
                const QString t = QString::number(int(std::lround(i * step / 5)));
                if (!v) p.drawText(at + 3, 9, t);
                else { p.save(); p.translate(9, at + 3); p.rotate(90); p.drawText(0, 0, t); p.restore(); }
            }
        }
        p.fillRect(0, 0, kRuler, kRuler, theme::bg2);
    }
    if (z > 1) {
        const QString t = QString::number(int(std::lround(z * 100))) + " %";
        const QRect r(width() - 58, 8, 50, 18);
        p.setPen(Qt::NoPen);
        p.setBrush(theme::withAlpha(theme::bg0, 190));
        p.drawRoundedRect(r, 4, 4);
        p.setPen(theme::t0);
        p.drawText(r, Qt::AlignCenter, t);
    }
}

void PreviewWidget::wheelEvent(QWheelEvent* e) {
    if (e->modifiers() & Qt::ControlModifier) setZoom(z * std::pow(1.0015, e->angleDelta().y()), e->position());
    else e->ignore();
}

int PreviewWidget::lineAt(QPointF p, bool vertical) const {
    if (!guides) return -1;
    const QRectF pic = picture();
    const auto& lines = vertical ? xLines : yLines;
    for (size_t i = 0; i < lines.size(); ++i)
        if (std::abs(vertical ? pic.left() + lines[i] * pic.width() - p.x() : pic.top() + lines[i] * pic.height() - p.y()) < 5) return int(i);
    return -1;
}

void PreviewWidget::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton) return;
    const QPointF p = e->position();
    from = p;
    drag = None;
    if (e->button() == Qt::LeftButton) {
        const bool top = rulers && p.y() < kRuler, side = rulers && p.x() < kRuler;
        if (top != side) {                            // out of the top ruler comes a horizontal line, out of the left one a vertical line
            guides = true;
            if (onGuides) onGuides();
            drag = top ? YLine : XLine;
            auto& l = top ? yLines : xLines;
            l.push_back(0);
            held = int(l.size()) - 1;
            mouseMoveEvent(e);
            return;
        }
        if ((held = lineAt(p, true)) >= 0) drag = XLine;
        else if ((held = lineAt(p, false)) >= 0) drag = YLine;
    }
    if (drag == None && z > 1) { drag = Pan; setCursor(Qt::ClosedHandCursor); }
}

void PreviewWidget::mouseMoveEvent(QMouseEvent* e) {
    const QPointF p = e->position();
    const QRectF pic = picture();
    if (drag == Pan) { pan += p - from; from = p; clampPan(); }
    else if (drag == XLine) xLines[held] = (p.x() - pic.left()) / pic.width();
    else if (drag == YLine) yLines[held] = (p.y() - pic.top()) / pic.height();
    else {
        setCursor(lineAt(p, true) >= 0 ? Qt::SplitHCursor : lineAt(p, false) >= 0 ? Qt::SplitVCursor : z > 1 ? Qt::OpenHandCursor : Qt::ArrowCursor);
        return;
    }
    update();
}

void PreviewWidget::mouseReleaseEvent(QMouseEvent*) {
    if (drag == XLine || drag == YLine) {             // dropped outside the picture or back on the ruler: gone
        auto& l = drag == XLine ? xLines : yLines;
        const QRectF pic = picture();
        const double at = drag == XLine ? pic.left() + l[held] * pic.width() : pic.top() + l[held] * pic.height();
        if (l[held] < 0 || l[held] > 1 || (rulers && at < kRuler)) l.erase(l.begin() + held);
    }
    if (drag == Pan) setCursor(Qt::OpenHandCursor);
    drag = None;
    held = -1;
    update();
}
