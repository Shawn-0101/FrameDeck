#pragma once
#include "model.h"
#include <QCache>
#include <QHash>
#include <QPixmap>
#include <QVariantAnimation>
#include <QWidget>
#include <functional>

class MediaLibrary;
class QPainter;
class QScrollBar;

// Frame (0..kScrubFrames-1) of the library's scrub strip to show for the point u seconds into the clip: the one
// nearest to the source time there (in / out, speed and reversed respected; a still shows the frame at `in`).
// dur = length of the source file.
int filmstripFrame(const Clip& c, double u, double dur);

// Multi-track timeline with a fixed header column. Paints only the clips inside the visible range.
// Every edit command calls commit(before) once and emits edited().
class TimelineView : public QWidget {
    Q_OBJECT
public:
    static constexpr int R = 26;     // ruler height
    static constexpr int H = 56;     // track height
    static constexpr int HDR = 90;   // header column width

    TimelineView(Timeline* tl, MediaLibrary* lib, QWidget* parent = nullptr);

    void setPlayhead(double t, bool follow);
    double playhead() const { return ph; }
    int selected() const { return sel; }                       // primary clip (inspector), -1 = none
    const std::vector<int>& selection() const { return selv; } // sorted clip indexes
    void setSelected(int i) { setSel(i < 0 ? std::vector<int>{} : std::vector<int>{i}); reveal(sel); }
    void zoomToFit();
    void zoomIn() { zoomAt(1.25, HDR + (width() - HDR) / 2.0); }
    void zoomOut() { zoomAt(0.8, HDR + (width() - HDR) / 2.0); }
    static constexpr double kMinZoom = 0.5, kMaxZoom = 400;   // pixels per second
    double zoom() const { return pps; }
    void setZoom(double pixelsPerSecond);                      // keeps the view centre
    void setSnap(bool on) { snapOn = on; }
    bool snapping() const { return snapOn; }
    void setMagnet(bool on);                                   // Main track packing; turning it on packs now (one undo step)
    // Clips glide from where a drag dropped them to their packed place; shownStart is where one is drawn now.
    bool gliding() const { return glideAnim.state() == QAbstractAnimation::Running; }
    double shownStart(int i) const;
    // Everything but the playhead is painted into a cached pixmap; update() (also from outside) redraws it,
    // a playhead move repaints only the playhead's own strip.
    void update() { dirty = true; QWidget::update(); }
    int cacheRebuilds() const { return rebuilds; }   // how often that pixmap was painted

    double tToX(double t) const { return HDR + t * pps - scroll; }
    int rowScroll() const;                                     // pixels the track rows are scrolled up
    double xToT(double x) const { return (x - HDR + scroll) / pps; }
    int rowY(int track) const;
    QRect headerButton(int track, int k) const;   // k: 0 mute, 1 hide, 2 lock

    // Edit commands (one undo step each).
    void toggleTrack(int track, int k);
    void addTrack(TrackKind kind);
    bool deleteTrack(int track);                  // only an empty track other than Main
    void deleteSelected();
    void rippleDeleteSelected();
    void copySelected();
    void paste();
    void duplicateSelected();
    void addMarker(bool newColor = false);        // in the last colour, or in the next one (which also recolours a marker at the playhead)
    bool copyAttributes();                        // of the primary clip
    bool hasAttributes() const { return !attributes.empty(); }
    int pastableAttributes() const;               // Attribute bits that fit a selected clip
    bool pasteAttributes(int what);
    void selectAll();
    void cutSelected();                           // copy + delete
    // Each of these returns false and changes nothing when there is nothing it can do (the caller says why).
    bool splitAllAtPlayhead();                    // every clip on an unlocked track under the playhead
    bool trimToPlayhead(bool left);               // selected clips (else the Main clip under the playhead): drop the part left / right of it; Main closes the gap when the magnet is on
    bool tooClose() const { return refusedClose; }   // after a false from the two above: the playhead was on a clip, less than a frame from its edge
    bool toggleSelected();                        // selected clips off, or all on when none of them is on
    bool canGroup() const;                        // two or more clips that are not one group yet
    bool canUngroup() const;
    bool compoundSelected();                      // into one compound clip; false without a picture among them
    bool breakSelected();                         // the selected compound clip into its clips again; false when its speed was changed
    int addAdjustment();                          // at the playhead, selected; returns its index
    bool groupSelected();                         // into one group
    bool ungroupSelected();
    bool nudgeSelected(int frames);
    bool moveSelectedTracks(int up);              // +1 = one row up, -1 = one row down; kinds, locks and overlaps respected
    bool volumeStep(double db);                   // selected video / audio clips, keyframes included
    bool rotateSelected();                        // +90 degrees on selected visual clips
    bool slowZoom();                              // selected videos and photos: a slow zoom in over the clip, then out, then none; not when they have other keyframes
    bool resetTransform();                        // position, scale, rotation, opacity of selected visual clips
    bool selectNeighbor(int dir);                 // -1 / +1: the unlocked clip left / right on the same track (nothing selected: the clip under the playhead, Main first, audio last; none if that one is locked)
    void selectUnderPlayhead();
    void deselect() { setSel({}); }
    // Blade mode: a click on a clip splits it at the mouse; the cursor is a blade.
    void setBlade(bool on);
    bool blade() const { return bladeOn; }
    void setPreviewAxis(bool on);                 // the mouse over the tracks shows the picture there (hovered), without moving the playhead
    // In / out range, drawn on the ruler. A missing in is 0, a missing out is the timeline end.
    bool setRangeIn(double t);                    // false: not inside the timeline, or not before the out point; the same value again is a no-op (true)
    bool setRangeOut(double t);                   // false: not after the in point; the same value again is a no-op (true)
    void clearRange();
    bool editing() const { return drag == Move || drag == TrimL || drag == TrimR; }   // a clip drag or trim is in progress
    bool hasRange() const { return tl->rangeIn >= 0 || tl->rangeOut >= 0; }
    std::pair<double, double> range() const;      // lo <= hi, inside 0..duration
    // Adds a clip at c.start on c.track when the kind fits and the track is unlocked; a taken slot
    // moves it to the track end, a grouped clip to a free track instead (it stays in sync with its group). No commit: the caller owns the undo step.
    bool addClip(Clip c);

    QSize sizeHint() const override { return {900, rowsHeight()}; }
    std::function<void(Timeline before)> commit;   // undo snapshot after an edit

signals:
    void seekRequested(double t, bool exact);
    void edited();
    void clipMenuRequested(QPoint globalPos);   // right click on a clip, which is selected now
    void hovered(double t);                     // preview axis: the time under the mouse, -1 = the mouse left
    void compoundOpened(int index);             // double click on a compound clip
    void selectionChanged(int index);   // click, delete, undo; -1 = nothing
    void zoomChanged(double pixelsPerSecond);   // any zoom: wheel, keys, fit, setZoom
    void filesDropped(const QStringList& paths);   // files/folders from Explorer
    // A panel tile ("text", "transition", "effect" or "anim"; id = tile index) dropped on the clip under the cursor
    // (-1 = none, also on a locked track: the receiver refuses). t = time under the cursor.
    void presetDropped(const QString& type, int id, int clip, double t);

protected:
    void leaveEvent(QEvent*) override;
    void dragLeaveEvent(QDragLeaveEvent*) override { dropHot = -1; update(); }
    void paintEvent(QPaintEvent*) override;
    void changeEvent(QEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void resizeEvent(QResizeEvent*) override { fitRows(); }
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragMoveEvent(QDragMoveEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    std::vector<int> order() const;               // track indexes, top row first
    QString trackName(int track) const;
    QRect addButton(int k) const;                 // 0 video, 1 audio
    int rowsHeight() const { return R + H * tl->trackCount() + 56; }   // of everything, scrolled or not
    void fitRows();                               // the scroll bar's place and range after a new size or track count
    void reveal(int clip);                        // scroll the rows until this clip's track is in view
    std::vector<int> withRiders(std::vector<int> ids, const std::vector<int>& ride) const;   // plus the clips that ride on them
    int trackAtY(int y) const;                    // -1 = not on a track row
    int markerAt(double x) const;
    QPoint keyPos(double start, const Keyframe& k, int track) const;   // diamond centre, widget pixels
    double keyTimeAt(QPoint pos) const;           // timeline time of the selected clip's keyframe diamond at pos, -1 = none
    int clipAtPos(int track, double x) const;     // topmost clip of that track under x, -1 = none
    int dropHot = -1;                             // clip lit while a transition / effect tile is dragged over it
    double snap(double t) const;
    void scrubTo(double x, bool exact);
    void zoomAt(double factor, double x);
    void setSel(std::vector<int> v, int primary = -1);
    std::vector<int> editable() const;            // selection without stale or locked clips
    std::vector<int> withGroups(std::vector<int> v) const;   // v plus the unlocked members of its groups, sorted
    bool oneGroup() const;                        // the selection is a single group
    bool onClip(const Clip& c) const;
    void finish(Timeline& before);                // commit + notify
    void headerClick(QPointF pos);
    void headerMenu(QMouseEvent* e);
    QPixmap thumbFor(const QString& path, int h);
    QPixmap stripFor(const QString& path, int tileW, int h);   // the scrub frames side by side, null until made
    void paintStatic(QPainter& p);
    void updatePlayhead(int oldX);
    void packAndGlide(const std::vector<double>& from, bool keepOrder = false, const std::vector<int>* ride = nullptr);   // pack Main, then glide clips from these starts
    void scrollTo(double target);                 // smooth, for playback follow
    void setHover(int clip, int trackBtn, int btn);

    Timeline* tl;
    MediaLibrary* lib;
    double pps = 40;      // pixels per second
    double scroll = 0;    // pixels
    double ph = 0;        // playhead, seconds
    int sel = -1;
    std::vector<int> selv;
    bool snapOn = true;
    bool bladeOn = false, axisOn = false;
    double axis = -1;              // time of the preview axis line, -1 = none
    void setAxis(double t);
    enum Drag { None, Scrub, Move, TrimL, TrimR, Band } drag = None;
    std::vector<int> dragIds;      // clips being moved / trimmed: the selected ones, then the clips that ride on them
    size_t picked = 0;             // how many of them are selected
    std::vector<int> ride;         // Timeline::riders at the press
    std::vector<Clip> origs;       // their state at the press
    int prim = -1;                 // the pressed clip
    Clip orig;
    Timeline before;
    double grabOff = 0;
    bool changed = false;
    bool refusedClose = false;
    QRect band;                    // rubber band, widget pixels
    QPoint bandFrom;
    std::vector<int> bandBase;     // selection kept by Ctrl+drag
    std::vector<Clip> attributes;  // the clip of copyAttributes(), or none
    int markerColor = 0;
    QScrollBar* rows;
    std::vector<Clip> clipboard;   // starts relative to the earliest copied clip
    QCache<QString, QPixmap> thumbs{16 * 1024}, filmstrips{48 * 1024};   // cost in KB
    QPixmap cache;                                // paintStatic() result, device pixels
    bool dirty = true;
    int rebuilds = 0;
    QVariantAnimation glideAnim, scrollAnim;
    std::vector<double> glideOff;                 // seconds each clip is still behind its place, times glideK
    double glideK = 0;
    int hoverClip = -1, hoverTrack = -1, hoverBtn = -1;
};
