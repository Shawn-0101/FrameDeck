#include "library.h"
#include "media.h"
#include "theme.h"
#include "timeline.h"
#include <QApplication>
#include <QMimeData>
#include <QSignalSpy>
#include <QtTest>
#include <cstdio>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

static MediaLibrary* lib;

// A timeline with a view; commit() records how often it ran and with which "before".
struct F {
    Timeline tl;
    TimelineView v;
    int n = 0;
    Timeline last;
    F() : v(&tl, lib) {
        v.resize(1000, 420);
        v.setSnap(false);
        tl.magnetMain = false;                           // the older tests place Main clips freely
        v.commit = [this](Timeline b) { ++n; last = std::move(b); };
    }
    int add(ClipKind k, double start, double dur, int track) {
        tl.clips.push_back(Clip::media(k, "fake.mp4", dur, start, track));
        return int(tl.clips.size()) - 1;
    }
    QPoint at(double t, int track, int dy = 0) { return QPoint(int(v.tToX(t)), v.rowY(track) + TimelineView::H / 2 + dy); }
    void click(QPoint p, Qt::KeyboardModifiers m = {}) { QTest::mouseClick(&v, Qt::LeftButton, m, p); }
    void drag(QPoint a, QPoint b) {
        QTest::mousePress(&v, Qt::LeftButton, {}, a);
        QTest::mouseMove(&v, (a + b) / 2);
        QTest::mouseMove(&v, b);
        QTest::mouseRelease(&v, Qt::LeftButton, {}, b);
    }
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    useDataTemp();
    MediaLibrary library;
    lib = &library;

    {   // header toggles through real clicks
        F f;
        f.click(f.v.headerButton(0, 0).center());
        CHECK(f.tl.tracks[0].muted && f.n == 1 && !f.last.tracks[0].muted);
        f.click(f.v.headerButton(1, 1).center());
        CHECK(f.tl.tracks[1].hidden && f.n == 2);
        f.click(f.v.headerButton(1, 2).center());
        CHECK(f.tl.tracks[1].locked && f.n == 3);
        f.click(f.v.headerButton(3, 1).center());       // audio track has no Hide
        CHECK(!f.tl.tracks[3].hidden && f.n == 3);
        f.click(f.v.headerButton(0, 0).center());
        CHECK(!f.tl.tracks[0].muted);
    }
    {   // row order: overlays on top (highest first), Main, audio below
        F f;
        CHECK(f.v.rowY(2) < f.v.rowY(1) && f.v.rowY(1) < f.v.rowY(0) && f.v.rowY(0) < f.v.rowY(3) && f.v.rowY(3) < f.v.rowY(4));
        f.v.addTrack(TrackKind::Visual);
        CHECK(f.tl.trackCount() == 6 && f.n == 1 && f.last.trackCount() == 5 && f.v.rowY(5) < f.v.rowY(2));
        f.v.addTrack(TrackKind::Audio);
        CHECK(f.tl.trackCount() == 7 && f.v.rowY(6) > f.v.rowY(4) && f.n == 2);
        QPixmap pm = f.v.grab();                         // painting must not crash
        CHECK(!pm.isNull());
    }
    {   // delete track: only when empty, never Main; clip indices above are fixed
        F f;
        int c = f.add(ClipKind::Video, 0, 3, 2), a = f.add(ClipKind::Audio, 0, 3, 4);
        CHECK(!f.v.deleteTrack(2) && !f.v.deleteTrack(0) && !f.v.deleteTrack(9) && f.n == 0);
        CHECK(f.v.deleteTrack(1));
        CHECK(f.tl.trackCount() == 4 && f.tl.clips[c].track == 1 && f.tl.clips[a].track == 3 && f.n == 1 && f.last.trackCount() == 5);
        CHECK(f.tl.tracks[f.tl.clips[a].track].kind == TrackKind::Audio);
        CHECK(f.tl.clips[c].track == 1 && f.tl.tracks[1].kind == TrackKind::Visual);
        // the "+ Track" buttons
        QTest::mouseClick(&f.v, Qt::LeftButton, {}, QPoint(30, TimelineView::R + 4 * TimelineView::H + 14));
        CHECK(f.tl.trackCount() == 5 && f.tl.tracks[4].kind == TrackKind::Visual && f.n == 2);
        QTest::mouseClick(&f.v, Qt::LeftButton, {}, QPoint(30, TimelineView::R + 5 * TimelineView::H + 38));
        CHECK(f.tl.trackCount() == 6 && f.tl.tracks[5].kind == TrackKind::Audio && f.n == 3);
    }
    {   // kind rules for move and add
        F f;
        int v = f.add(ClipKind::Video, 2, 2, 0), a = f.add(ClipKind::Audio, 2, 2, 3);
        CHECK(!f.v.addClip(Clip::media(ClipKind::Audio, "x.mp3", 2, 0, 0)));
        CHECK(!f.v.addClip(Clip::media(ClipKind::Video, "x.mp4", 2, 0, 3)));
        CHECK(!f.v.addClip(Clip::media(ClipKind::Text, "", 2, 0, 4)));
        CHECK(f.v.addClip(Clip::media(ClipKind::Image, "x.png", 2, 0, 1)));
        f.tl.clips.pop_back();
        f.drag(f.at(3, 3), f.at(4, 0));                  // audio clip onto Main: stays on its audio track
        CHECK(f.tl.clips[a].track == 3 && f.n == 1);
        f.drag(f.at(3, 0), f.at(3, 3));                  // video clip onto audio track
        CHECK(f.tl.clips[v].track == 0);
        f.drag(f.at(3, 0), f.at(3, 1));                  // video clip onto an overlay track is fine
        CHECK(f.tl.clips[v].track == 1);
    }
    {   // locked track
        F f;
        int a = f.add(ClipKind::Video, 1, 2, 0), b = f.add(ClipKind::Video, 5, 2, 1);
        f.tl.tracks[0].locked = true;
        f.click(f.at(2, 0));
        CHECK(f.v.selection().empty());
        f.drag(f.at(2, 0), f.at(6, 0));
        CHECK(f.tl.clips[a].start == 1 && f.n == 0);
        f.v.selectAll();
        CHECK(f.v.selection() == std::vector<int>{b});
        f.v.deleteSelected();                            // b is on a free track
        CHECK(f.tl.clips.size() == 1);
        f.v.selectAll();
        CHECK(f.v.selection().empty());
        f.v.deleteSelected(); f.v.rippleDeleteSelected(); f.v.duplicateSelected();
        CHECK(f.tl.clips.size() == 1 && f.n == 1);
        CHECK(!f.v.addClip(Clip::media(ClipKind::Video, "x.mp4", 2, 8, 0)));
        f.tl.tracks[0].locked = false;
        f.click(f.at(2, 0));
        f.v.toggleTrack(0, 2);                           // locking drops its clips from the selection
        CHECK(f.v.selection().empty() && f.tl.tracks[0].locked);
    }
    {   // ctrl-click, rubber band, ruler, empty click
        F f;
        int a = f.add(ClipKind::Video, 2, 2, 0), b = f.add(ClipKind::Video, 3, 2, 1), c = f.add(ClipKind::Video, 8, 2, 0);
        QSignalSpy sel(&f.v, &TimelineView::selectionChanged);
        f.click(f.at(3, 0));
        CHECK(f.v.selection() == std::vector<int>{a} && f.v.selected() == a);
        f.click(f.at(4, 1), Qt::ControlModifier);
        CHECK(f.v.selection() == (std::vector<int>{a, b}) && f.v.selected() == b);
        f.click(f.at(3, 0), Qt::ControlModifier);
        CHECK(f.v.selection() == std::vector<int>{b});
        f.click(f.at(9, 0));
        CHECK(f.v.selection() == std::vector<int>{c} && sel.count() == 4);
        f.drag(f.at(0.5, 2), f.at(4, 0, 10));            // from an empty area across two clips
        CHECK(f.v.selection() == (std::vector<int>{a, b}));
        f.drag(f.at(7, 2), f.at(12, 0));                 // Ctrl not held: replaces
        CHECK(f.v.selection() == std::vector<int>{c});
        QSignalSpy seek(&f.v, &TimelineView::seekRequested);
        f.click(f.at(6, 3));                             // plain click on an empty track area
        CHECK(f.v.selection().empty() && seek.count() >= 1 && std::abs(f.v.playhead() - 6) < 0.05);
        f.click(QPoint(int(f.v.tToX(1)), 5));            // ruler scrubs
        CHECK(std::abs(f.v.playhead() - 1) < 0.05);
        f.v.selectAll();
        CHECK(f.v.selection().size() == 3 && f.n == 0);
    }
    {   // group move keeps offsets; refuses overlaps
        F f;
        int a = f.add(ClipKind::Video, 0, 2, 0), b = f.add(ClipKind::Video, 3, 2, 0), c = f.add(ClipKind::Video, 6, 2, 0);
        f.click(f.at(1, 0));
        f.click(f.at(4, 0), Qt::ControlModifier);
        f.drag(f.at(1, 0), f.at(2, 1));                  // +1 s, and tries a track change: ignored for groups
        CHECK(std::abs(f.tl.clips[a].start - 1) < 0.03 && std::abs(f.tl.clips[b].start - 4) < 0.03);
        CHECK(f.tl.clips[a].track == 0 && f.tl.clips[b].track == 0 && f.n == 1);
        CHECK(f.last.clips[a].start == 0 && f.last.clips[b].start == 3);
        double a1 = f.tl.clips[a].start, b1 = f.tl.clips[b].start;
        f.drag(f.at(2, 0), f.at(4, 0));                  // +2 s: b would hit c (6..8)
        CHECK(f.tl.clips[a].start == a1 && f.tl.clips[b].start == b1 && f.n == 1 && f.tl.clips[c].start == 6);
        f.drag(f.at(2, 0), f.at(-5, 0));                 // far left: clamps at 0, offsets kept
        CHECK(f.tl.clips[a].start == 0 && std::abs(f.tl.clips[b].start - 3) < 1e-9 && f.n == 2);
    }
    {   // delete, ripple delete
        F f;
        int a = f.add(ClipKind::Video, 0, 2, 0), b = f.add(ClipKind::Video, 2, 2, 0), c = f.add(ClipKind::Video, 4, 2, 0);
        f.add(ClipKind::Video, 4, 2, 1);
        f.click(f.at(1, 0));
        f.click(f.at(5, 0), Qt::ControlModifier);
        f.v.deleteSelected();
        CHECK(f.tl.clips.size() == 2 && f.tl.clips[0].start == 2 && f.tl.clips[1].track == 1);
        CHECK(f.n == 1 && f.last.clips.size() == 4 && f.v.selection().empty() && f.v.selected() == -1);
        f.v.deleteSelected();
        CHECK(f.n == 1);                                 // nothing selected: no undo step
        (void)a; (void)b; (void)c;
        F g;
        g.add(ClipKind::Video, 0, 2, 0); g.add(ClipKind::Video, 2, 2, 0); g.add(ClipKind::Video, 4, 2, 0); g.add(ClipKind::Video, 4, 2, 1);
        g.click(g.at(3, 0));
        g.v.rippleDeleteSelected();
        CHECK(g.tl.clips.size() == 3 && g.tl.clips[1].start == 2 && g.tl.clips[2].start == 4 && g.n == 1 && g.last.clips.size() == 4);
        g.click(g.at(1, 0));                              // clip 0 and the one now at 2..4
        g.click(g.at(3, 0), Qt::ControlModifier);
        g.v.rippleDeleteSelected();
        CHECK(g.tl.clips.size() == 1 && g.tl.clips[0].track == 1 && g.tl.clips[0].start == 4 && g.n == 2);
    }
    {   // copy / paste / duplicate
        F f;
        f.add(ClipKind::Video, 1, 2, 0);
        f.add(ClipKind::Video, 2, 2, 1);
        f.v.paste();
        CHECK(f.n == 0);                                 // empty clipboard
        f.v.selectAll();
        f.v.copySelected();
        CHECK(f.n == 0);
        f.v.setPlayhead(10, false);
        f.v.paste();
        CHECK(f.tl.clips.size() == 4 && f.n == 1 && f.last.clips.size() == 2);
        CHECK(f.tl.clips[2].start == 10 && f.tl.clips[2].track == 0 && f.tl.clips[3].start == 11 && f.tl.clips[3].track == 1);
        CHECK(f.v.selection() == (std::vector<int>{2, 3}));
        f.v.setPlayhead(1.5, false);                     // slot taken on both tracks: goes to the track end
        f.v.selectAll();
        f.v.copySelected();
        f.v.paste();
        CHECK(f.tl.clips.size() == 8 && f.n == 2);
        for (size_t i = 0; i < f.tl.clips.size(); ++i) CHECK(!f.tl.overlaps(f.tl.clips[i].track, f.tl.clips[i].start, f.tl.clips[i].end(), int(i)));

        F d;
        d.add(ClipKind::Video, 1, 2, 0);
        d.add(ClipKind::Video, 3, 1, 0);
        d.click(d.at(2, 0));
        d.v.duplicateSelected();                         // 3..5 is taken by clip 1: goes to the track end (4)
        CHECK(d.tl.clips.size() == 3 && d.tl.clips[2].start == 4 && d.n == 1 && d.v.selection() == std::vector<int>{2});
        d.tl.clips.clear();
        d.add(ClipKind::Video, 1, 2, 0);
        d.v.setSelected(0);
        d.v.duplicateSelected();
        CHECK(d.tl.clips.size() == 2 && d.tl.clips[1].start == 3 && d.tl.clips[1].track == 0 && d.n == 2);
    }
    {   // markers
        F f;
        f.v.setPlayhead(5, false);
        f.v.addMarker();
        f.v.addMarker();                                 // same place: ignored
        CHECK(f.tl.markers == std::vector<double>{5} && f.n == 1 && f.last.markers.empty());
        f.v.setPlayhead(0, false);
        QSignalSpy seek(&f.v, &TimelineView::seekRequested);
        f.click(QPoint(int(f.v.tToX(5)), TimelineView::R - 6));
        CHECK(seek.count() == 1 && f.v.playhead() == 5 && seek[0][0].toDouble() == 5 && f.n == 1);
        QPixmap pm = f.v.grab();
        CHECK(!pm.isNull());
        QTest::mouseClick(&f.v, Qt::RightButton, {}, QPoint(int(f.v.tToX(5)), TimelineView::R - 6));
        CHECK(f.tl.markers.empty() && f.n == 2 && f.last.markers.size() == 1);
    }
    {   // snapping
        F f;
        f.add(ClipKind::Video, 0, 2, 0);
        int b = f.add(ClipKind::Video, 5, 2, 1);
        CHECK(!f.v.snapping());
        f.v.setSnap(true);
        CHECK(f.v.snapping());
        f.drag(f.at(6, 1), f.at(3.1, 1));                // start 2.1: within 8 px of the end of clip 0
        CHECK(f.tl.clips[b].start == 2 && f.n == 1);
        f.v.setSnap(false);
        f.drag(f.at(3, 1), f.at(5.1, 1));
        CHECK(std::abs(f.tl.clips[b].start - 4.1) < 0.03 && f.n == 2);
        f.v.setSnap(true);
        f.v.addMarker();                                 // marker at 0 is also a snap point
        CHECK(f.n == 3);
    }
    {   // keyboard zoom, look: all clip kinds, text, transition, lock, selection, band
        F f;
        double w0 = f.v.tToX(1) - f.v.tToX(0);
        f.v.zoomIn();
        double w1 = f.v.tToX(1) - f.v.tToX(0);
        f.v.zoomOut();
        f.v.zoomOut();
        CHECK(w1 > w0 && f.v.tToX(1) - f.v.tToX(0) < w0);
        f.add(ClipKind::Video, 0, 2, 0);
        int t = f.add(ClipKind::Video, 2, 2, 0);
        f.tl.clips[t].transition = Transition::Crossfade;
        f.add(ClipKind::Audio, 0, 4, 3);
        f.add(ClipKind::Image, 0, 2, 1);
        int x = f.add(ClipKind::Text, 1, 2, 2);
        f.tl.clips[x].text = "Hello";
        f.tl.tracks[4].locked = true;
        f.v.selectAll();
        CHECK(!f.v.grab().isNull() && f.n == 0);
    }

    {   // header icon buttons are the same toggles as the Track flags
        F f;
        f.v.show();
        QTest::mouseMove(&f.v, f.v.headerButton(1, 2).center());   // hover state paints
        CHECK(!f.v.grab().isNull());
        f.click(f.v.headerButton(1, 2).center());
        CHECK(f.tl.tracks[1].locked && f.n == 1);
        f.v.toggleTrack(1, 2);
        CHECK(!f.tl.tracks[1].locked && f.n == 2);
        f.click(f.v.headerButton(3, 0).center());
        CHECK(f.tl.tracks[3].muted && !f.tl.tracks[3].hidden);
        CHECK(!f.v.grab().isNull());
    }
    {   // magnet: Main stays packed
        F f;
        f.tl.magnetMain = true;
        f.add(ClipKind::Video, 0, 4, 0);
        int b = f.add(ClipKind::Video, 4, 4, 0), c = f.add(ClipKind::Video, 8, 4, 0);
        f.add(ClipKind::Video, 9, 2, 1);
        f.click(f.at(5, 0));
        f.v.deleteSelected();                            // delete closes the gap, one undo step
        CHECK(f.tl.clips.size() == 3 && f.tl.clips[1].start == 4 && f.tl.clips[2].start == 9 && f.n == 1);
        (void)b; (void)c;
        // move the last Main clip between the two: reorder, no refusal
        f.tl.clips.clear();
        f.add(ClipKind::Video, 0, 4, 0); f.add(ClipKind::Video, 4, 4, 0); c = f.add(ClipKind::Video, 8, 4, 0);
        f.n = 0;
        f.drag(f.at(10, 0), f.at(5.5, 0));               // start 3.5, middle 5.5: between the two
        CHECK(f.n == 1 && f.tl.clips[c].start == 4 && f.tl.clips[1].start == 8 && f.tl.clips[0].start == 0);
        CHECK(f.last.clips[c].start == 8);               // undo snapshot is the state before
        // the glide: drawn from the drop position to the final one, then exactly there
        if (theme::reducedMotion()) CHECK(!f.v.gliding() && f.v.shownStart(c) == 4);
        else {
            CHECK(f.v.gliding() && std::abs(f.v.shownStart(c) - 4) > 0.1 && std::abs(f.v.shownStart(1) - 8) > 0.1);
            QTest::qWait(400);
            CHECK(!f.v.gliding() && f.v.shownStart(c) == 4 && f.v.shownStart(1) == 8);
        }
        // trim: clip 0 is 0..4, its right edge is at 4; the next clip follows
        f.drag(QPoint(int(f.v.tToX(4)) - 2, f.v.rowY(0) + 28), QPoint(int(f.v.tToX(3)), f.v.rowY(0) + 28));
        CHECK(std::abs(f.tl.clips[0].length() - 3) < 0.05 && std::abs(f.tl.clips[c].start - 3) < 0.05);
        // off: the old behaviour (overlap refused, gaps stay)
        f.tl.magnetMain = false;
        const double s1 = f.tl.clips[1].start;
        f.drag(f.at(f.tl.clips[1].start + 1, 0), f.at(f.tl.clips[c].start + 1, 0));
        CHECK(f.tl.clips[1].start == s1);
        f.click(f.at(f.tl.clips[c].start + 1, 0));
        f.v.deleteSelected();
        CHECK(f.tl.clips[1].start == s1);
        // the toggle: turning it on packs once
        const int n = f.n;
        f.v.setMagnet(true);
        CHECK(f.tl.magnetMain && f.n == n + 1 && f.tl.clips[1].start == f.tl.clips[0].length());
        f.v.setMagnet(false);
        f.v.setMagnet(true);
        CHECK(f.n == n + 1);                             // already packed: no extra undo step
    }
    {   // dropping a library clip on Main between two clips inserts and shifts; with magnet off it goes to the end
        const QString path = dataDir() + "/testmedia/clips/clip01.mp4";
        const int mi = lib->add(path);
        for (int i = 0; i < 400 && !lib->at(mi).ready; ++i) QTest::qWait(50);
        CHECK(lib->at(mi).ready);
        const double d = lib->at(mi).dur;
        for (bool magnet : {true, false}) {
            F f;
            f.tl.magnetMain = magnet;
            f.add(ClipKind::Video, 0, 4, 0);
            f.add(ClipKind::Video, 4, 4, 0);
            QMimeData md;
            md.setData("application/x-framedeck-media", QByteArray::number(mi));
            QDragEnterEvent enter(f.at(3, 0), Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier);   // Qt only routes a drop after an accepted enter
            QApplication::sendEvent(&f.v, &enter);
            QDropEvent ev(QPointF(f.at(3, 0)), Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(&f.v, &ev);
            CHECK(f.tl.clips.size() == 3 && f.n == 1);
            if (magnet) CHECK(f.tl.clips[2].start == 4 && std::abs(f.tl.clips[1].start - (4 + d)) < 1e-9 && f.tl.clips[0].start == 0);
            else CHECK(f.tl.clips[2].start == 8 && f.tl.clips[1].start == 4);
        }
    }
    {   // empty state and a clip look with badges, text, locked track
        F f;
        CHECK(!f.v.grab().isNull());
        int a = f.add(ClipKind::Video, 0, 4, 0);
        f.tl.clips[a].speed = 2;
        f.tl.clips[a].fx.blur = 0.5;
        f.tl.tracks[1].locked = true;
        f.add(ClipKind::Video, 1, 2, 1);
        f.v.setSelected(a);
        QTest::mouseMove(&f.v, f.at(1, 0));
        CHECK(!f.v.grab().isNull());
    }

    {   // keyframe diamonds on the selected clip: painted, a click moves the playhead there
        F f;
        int a = f.add(ClipKind::Video, 2, 6, 0);
        Keyframe k0, k1;
        k0.t = 1; k1.t = 4;
        f.tl.clips[a].keys = {k0, k1};
        f.v.setSelected(a);
        CHECK(!f.v.grab().isNull());
        QSignalSpy seek(&f.v, &TimelineView::seekRequested);
        f.click(f.at(6, 0));                             // second key: 2 + 4
        CHECK(seek.count() == 1 && seek[0][0].toDouble() == 6 && seek[0][1].toBool() && std::abs(f.v.playhead() - 6) < 1e-9);
        CHECK(f.v.selection() == std::vector<int>{a} && f.n == 0);   // the click did not start a drag or a deselect
        f.click(f.at(3, 0));
        CHECK(seek.count() == 2 && std::abs(f.v.playhead() - 3) < 1e-9);
        f.click(f.at(4.5, 0));                           // between the diamonds: plain clip click, no seek
        CHECK(seek.count() == 2);
        f.v.setSelected(-1);                             // diamonds are only for the selected clip
        f.click(f.at(6, 0));
        CHECK(seek.count() == 2 && f.v.selection() == std::vector<int>{a});
    }

    {   // the static layer is painted once and reused for playhead moves; edit, zoom, scroll, selection, hover and size rebuild it
        F f;
        const int a = f.add(ClipKind::Video, 0, 4, 0);
        f.add(ClipKind::Video, 5, 4, 0);
        f.v.grab();
        int n = f.v.cacheRebuilds();
        CHECK(n >= 1);
        for (int i = 0; i < 10; ++i) { f.v.setPlayhead(1 + i * 0.1, false); f.v.grab(); }
        QTest::mouseMove(&f.v, QPoint(5, 5));            // not over a clip: nothing changes
        f.v.grab();
        CHECK(f.v.cacheRebuilds() == n);
        const auto rebuilt = [&] { f.v.grab(); const bool yes = f.v.cacheRebuilds() == n + 1; n = f.v.cacheRebuilds(); return yes; };
        QMouseEvent move(QEvent::MouseMove, QPointF(f.at(2, 0)), QPointF(f.at(2, 0)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);   // hover lights the clip
        QApplication::sendEvent(&f.v, &move);
        CHECK(rebuilt());
        f.v.addMarker();
        CHECK(rebuilt());
        f.v.setZoom(f.v.zoom() * 2);
        CHECK(rebuilt());
        QWheelEvent wheel(QPointF(300, 100), QPointF(300, 100), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&f.v, &wheel);
        CHECK(rebuilt());
        f.v.setSelected(a);
        CHECK(rebuilt());
        f.v.resize(900, 420);
        CHECK(rebuilt());
        f.tl.clips[a].speed = 2;
        f.v.update();                                    // what the inspector does after an edit
        CHECK(rebuilt());
    }
    {   // filmstrip tile -> frame: the strip frame nearest to the source time at that point of the clip (12 s source: one frame per second)
        Clip c = Clip::media(ClipKind::Video, "x.mp4", 12, 0, 0);
        CHECK(filmstripFrame(c, 0.5, 12) == 0 && filmstripFrame(c, 5.5, 12) == 5 && filmstripFrame(c, 11.9, 12) == 11);
        CHECK(filmstripFrame(c, -3, 12) == 0 && filmstripFrame(c, 50, 12) == 11 && filmstripFrame(c, 5, 0) == 0);
        c.in = 3; c.out = 9;                             // trimmed: the tile at the left edge is source second 3
        CHECK(filmstripFrame(c, 0, 12) == 3 && filmstripFrame(c, 2.5, 12) == 5 && filmstripFrame(c, 5.9, 12) == 8);
        c = Clip::media(ClipKind::Video, "x.mp4", 12, 4, 0);
        c.speed = 2;                                     // 6 s long, two source seconds per second
        CHECK(filmstripFrame(c, 1, 12) == 2 && filmstripFrame(c, 3, 12) == 6 && filmstripFrame(c, 5.9, 12) == 11);
        c.speed = 1;
        c.reversed = true;                               // runs from the end of the range to its start
        CHECK(filmstripFrame(c, 0, 12) == 11 && filmstripFrame(c, 1.5, 12) == 10 && filmstripFrame(c, 11.9, 12) == 0);
        c.speed = 2;
        CHECK(filmstripFrame(c, 1, 12) == 10 && filmstripFrame(c, 5.9, 12) == 0);
        c = Clip::media(ClipKind::Video, "x.mp4", 12, 0, 0);
        c.still = true; c.in = 7; c.out = 10;            // freeze frame: the same frame along the whole clip
        CHECK(filmstripFrame(c, 0, 12) == 7 && filmstripFrame(c, 2.9, 12) == 7);
    }

    std::puts("timeline_test OK");
    return 0;
}
