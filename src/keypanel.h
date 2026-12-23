#pragma once
#include "model.h"
#include <QWidget>
#include <functional>

class QComboBox;

// The keyframes of one clip as a curve over the clip's time, for one value at a time (position, scale, volume ...).
// Drag a diamond to change its time and value; double-click adds one, or removes the one under the mouse.
class KeyPanel : public QWidget {
public:
    static constexpr int kValues = 6;                // x, y, scale, rotation, opacity, volume
    explicit KeyPanel(Timeline* tl, QWidget* parent = nullptr);
    void showClip(int index);
    void setPlayhead(double t);
    void setValue(int which);
    std::function<void(Timeline before)> commit;     // one per gesture
    std::function<void()> changed;                   // the clip changed, also while dragging
    std::function<void(double)> seek;                // a click on empty space, timeline seconds
    QPointF at(const Keyframe& k) const;             // place of a diamond
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
private:
    Clip* clip() const;                              // null: nothing to show, or the track is locked
    double& value(Keyframe& k) const;
    double value(const Keyframe& k) const { return value(const_cast<Keyframe&>(k)); }
    std::pair<double, double> span() const;          // lowest and highest value shown
    QRectF area() const;
    int under(QPointF p) const;
    Timeline* tl;
    int idx = -1, which = 2, held = -1;
    double ph = 0;
    Timeline before;
    bool moved = false;
    std::pair<double, double> frozen;                // the scale stays while a diamond is dragged
    QComboBox* box;
};
