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
    void setPlayhead(double t);                    // timeline seconds; moves the keyframe buttons and shows animated values, no undo step
    std::function<void(Timeline before)> commit;   // once per finished edit gesture, with the state before it
    bool toggleKeyframe();                         // the diamond button: false when no clip is shown or the playhead is not on it
    bool jumpKey(int dir);                         // previous (-1) / next (+1) keyframe arrow: emits seekRequested; false when there is none
    QWidget* openSection(const QString& title);    // unfolds and scrolls to that section; null when this clip has none

signals:
    void changed();                                // model changed (also live while dragging)
    void seekRequested(double t);                  // previous / next keyframe arrows: move the playhead here (timeline seconds)

private:
    // ref(false) reads, ref(true) is the value to write (with keys: the keyframe at the playhead, created if missing).
    using Ref = std::function<double&(bool write)>;
    Clip& clip();
    void edit(const std::function<void()>& f);     // one undoable edit
    // Speed changes: the clip gets longer or shorter. On a packed Main track the others move; elsewhere false = refused, no room.
    bool setTiming(const std::function<void(Clip&)>& f);
    bool setSpeed(double v) { return setTiming([v](Clip& c) { c.speed = v; }); }
    bool locked();                                 // the shown clip is on a locked track: nothing can be edited
    int keyIndex();                                // keyframe within half a frame of the playhead, -1 = none
    int segmentKey();                              // keyframe at or before the playhead that has a next one, -1 = none
    void setCurve(int preset);                     // kKeyEases index, for the segment of segmentKey()
    Keyframe& ensureKey();
    Transform& tfTarget(bool write);
    double& volTarget(bool write);
    void toggleKey();
    void syncKeys();
    QGridLayout* section(QVBoxLayout* v, const QString& title, std::function<void()> reset, bool animated = false);
    void slider(QGridLayout* g, const QString& label, const QString& name, Ref ref,
                double lo, double hi, double step, double k, const QString& unit);
    void colorButton(QGridLayout* g, const QString& label, const QString& name,
                     std::function<QColor&()> ref, bool alpha);

    Timeline* tl;
    int idx = -1;
    QScrollArea* scroll;
    std::optional<Timeline> pending;               // state before a slider drag / text typing in progress
    double ph = 0;                                 // playhead, timeline seconds
    Transform scratchTf;                           // what tfTarget(false) returns for a keyframed clip
    double scratchVol = 1;
    std::vector<std::function<void()>> keySync, valueSync;   // refresh the keyframe buttons / the animated editors
};
