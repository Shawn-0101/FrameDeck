#pragma once
#include <QImage>
#include <QWidget>
#include <functional>
#include <vector>

// The picture of the timeline. It can be zoomed and moved, with rulers in canvas pixels and guide lines.
// Frames are decoded at this widget's pixel size (pixelBox), so paintEvent draws them 1:1.
// Letting Qt shrink a bigger frame instead aliases thin highlights into white specks.
class PreviewWidget : public QWidget {
public:
    static constexpr double kMaxZoom = 8;
    static constexpr int kRuler = 18;
    explicit PreviewWidget(QWidget* parent = nullptr);
    void setImage(const QImage& i) { img = i; update(); }
    void setCanvas(QSize s) { if (s != canvas) { canvas = s; update(); } }
    std::function<void()> onResize;                  // size or zoom changed: a new picture is needed
    std::function<void()> onGuides;                  // a guide was dragged out of a ruler: guides are on now
    QSize pixelBox() const { return size() * devicePixelRatioF(); }
    // The size to render: the canvas fitted into the widget times the zoom, but never above the canvas itself (or the fitted size).
    QSize renderSize() const;

    double zoom() const { return z; }
    void setZoom(double zoom, QPointF at);           // `at` keeps its place on the screen
    void setZoom(double zoom) { setZoom(zoom, QPointF(width() / 2.0, height() / 2.0)); }
    void setRulers(bool on) { rulers = on; update(); }
    void setGuides(bool on) { guides = on; update(); }   // thirds, the centre and the lines dragged out of the rulers
    // Own guide lines, as fractions of the canvas.
    std::vector<double> xLines, yLines;
    QRectF picture() const;                          // where the canvas lies in the widget
protected:
    void resizeEvent(QResizeEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void wheelEvent(QWheelEvent*) override;          // Ctrl: zoom
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
private:
    void clampPan();
    int lineAt(QPointF p, bool vertical) const;
    QImage img;
    QSize canvas{1920, 1080};
    double z = 1;
    QPointF pan;                                     // of the picture's centre from the widget's centre
    bool rulers = false, guides = false;
    enum Drag { None, Pan, XLine, YLine } drag = None;
    int held = -1;
    QPointF from;
};
