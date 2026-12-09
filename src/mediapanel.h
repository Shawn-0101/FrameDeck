#pragma once
#include "library.h"
#include "model.h"
#include <QListWidget>
#include <QPixmap>
#include <QString>
#include <QWidget>
#include <functional>
#include <memory>
#include <vector>

class QButtonGroup;
class QPushButton;
class QStackedWidget;
class QToolButton;
class ScrubCache;

// Media bin. Drags carry library indexes to the timeline.
class MediaList : public QListWidget {
public:
    using QListWidget::QListWidget;
protected:
    QStringList mimeTypes() const override { return {"application/x-framedeck-media"}; }
    QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override;
};

// ---- hover scrub ----
constexpr int kScrubFrames = 12;                 // frames kept per clip, evenly spread over its length
constexpr int kScrubW = 160, kScrubH = 90;       // size of one cached frame

// Frame number for mouse position x inside a thumbnail `width` pixels wide (x outside = first / last frame).
inline int scrubFrame(int x, int width, int n = kScrubFrames) {
    if (width <= 0 || x <= 0) return 0;
    return x >= width ? n - 1 : x * n / width;
}

// ---- presets: what the Text / Transitions / Effects tiles do to the timeline ----
struct TextPreset { const char* name; TextStyle style; double x, y; };   // x, y = Transform offset
struct EffectPreset { const char* name; void (*apply)(Clip&); };
struct AnimPreset { const char* name; Anim anim; bool out; };   // sets the clip's in (or out) animation
const std::vector<TextPreset>& textPresets();
const std::vector<EffectPreset>& effectPresets();
const std::vector<AnimPreset>& animPresets();        // 0..3: the Text tab's row, 4..9: Effects > Animations
const std::vector<const char*>& transitionNames();   // index = tile id: Crossfade, Fade to black, Wipe, Slide

enum class Apply { Ok, Locked, NoClip, NoPrev, WrongKind, TextOnly };
QString applyMessage(Apply a);                       // toast text for a refusal
// Each changes the timeline only when it returns Ok / a valid index; the caller owns the undo step.
int addTextPreset(Timeline& tl, double t, int preset);                  // new clip index, -1 = the track is locked
Apply applyEffect(Timeline& tl, int clip, int effect);
Apply applyAnim(Timeline& tl, int clip, int preset);                    // keeps the clip's animation durations
Apply applyTransition(Timeline& tl, int clip, int transition);          // needs a clip ending where this one starts

// Left panel: Media, Audio, Text, Transitions, Effects.
class MediaPanel : public QWidget {
    Q_OBJECT
public:
    enum Tab { MediaTab, AudioTab, TextTab, TransitionsTab, EffectsTab };
    enum Filter { All, VideoOnly, ImagesOnly, AudioOnly };

    explicit MediaPanel(MediaLibrary* lib, QWidget* parent = nullptr);
    ~MediaPanel() override;

    MediaList* bin;
    QListWidgetItem* add(int libIndex);              // new bin item for that library entry
    static QPixmap binIcon(const Media& m);          // thumbnail with the proxy state as a badge
    void setTab(int tab);
    int tab() const { return tabIndex; }
    void setFilter(int filter);
    QSize sizeHint() const override { return {352, 400}; }

signals:
    void importRequested();                          // the empty state's Import button
    void activated(const QString& type, int id);     // tile double-clicked: "text", "transition", "effect" or "anim"

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    QWidget* tilePage(const QString& type, const QString& hint, const QStringList& names,
                      const std::function<QPixmap(int)>& idle, const std::function<QPixmap(int, double)>& anim = {});
    void animGroup(QWidget* page, const QString& title, const QString& name, int first, int last, int height);
    void updateEmpty();
    bool shown(const Media& m) const;
    void scrubAt(const QPoint& pos, Qt::MouseButtons buttons);
    void showScrub();
    void endScrub();

    MediaLibrary* lib;
    QButtonGroup* tabs;
    QStackedWidget* pages;
    QStackedWidget* libStack;
    QWidget* chips;
    QWidget* empty;
    class QLabel* emptyText;
    QPushButton* importBtn;
    int tabIndex = MediaTab, chipFilter = All;
    QListWidgetItem* hot = nullptr;                  // thumbnail under the mouse
    int hotFrame = 0;
    std::unique_ptr<ScrubCache> scrub;
};
