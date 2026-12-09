#pragma once
#include "model.h"
#include <QWidget>
#include <functional>
#include <optional>

class QGridLayout;
class QScrollArea;
class QVBoxLayout;

// Right-hand panel: edits the selected clip, or the project/canvas when index is -1.
class Inspector : public QWidget {
    Q_OBJECT
public:
    explicit Inspector(Timeline* tl, QWidget* parent = nullptr);
    void showClip(int index);                      // -1 = project settings; also refreshes after undo/redo
    std::function<void(Timeline before)> commit;   // once per finished edit gesture, with the state before it

signals:
    void changed();                                // model changed (also live while dragging)

private:
    using Ref = std::function<double&()>;
    Clip& clip();
    void edit(const std::function<void()>& f);     // one undoable edit
    bool setSpeed(double v);                       // false = refused, would overlap the next clip
    QGridLayout* section(QVBoxLayout* v, const QString& title, std::function<void()> reset);
    void slider(QGridLayout* g, const QString& label, const QString& name, Ref ref,
                double lo, double hi, double step, double k, const QString& unit);
    void colorButton(QGridLayout* g, const QString& label, const QString& name,
                     std::function<QColor&()> ref, bool alpha);

    Timeline* tl;
    int idx = -1;
    QScrollArea* scroll;
    std::optional<Timeline> pending;               // state before a slider drag / text typing in progress
};
