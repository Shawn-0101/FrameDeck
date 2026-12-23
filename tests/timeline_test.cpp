#include "audio.h"
#include "compositor.h"
#include "library.h"
#include "media.h"
#include "theme.h"
#include "timeline.h"
#include <QApplication>
#include <QMimeData>
#include <QSignalSpy>
#include <QtTest>
#include <cstdio>
#include <random>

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
        tl.linkMain = false;                             // and one at a time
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
        CHECK(f.tl.markers == std::vector<Marker>{5} && f.n == 1 && f.last.markers.empty());
        f.v.setPlayhead(0, false);
        QSignalSpy seek(&f.v, &TimelineView::seekRequested);
        f.click(QPoint(int(f.v.tToX(5)), TimelineView::R - 6));
        CHECK(seek.count() == 1 && f.v.playhead() == 5 && seek[0][0].toDouble() == 5 && f.n == 1);
        QPixmap pm = f.v.grab();
        CHECK(!pm.isNull());
        QTest::mouseClick(&f.v, Qt::RightButton, {}, QPoint(int(f.v.tToX(5)), TimelineView::R - 6));
        CHECK(f.tl.markers.empty() && f.n == 2 && f.last.markers.size() == 1);
    }
    {   // marker colours: a new one takes the next colour, later ones keep it; on a marker it recolours
        F f;
        f.v.addMarker();
        f.v.setPlayhead(1, false); f.v.addMarker(true);
        f.v.setPlayhead(2, false); f.v.addMarker();
        CHECK(f.tl.markers == (std::vector<Marker>{{0, 0}, {1, 1}, {2, 1}}) && f.n == 3);
        f.v.addMarker(true);
        CHECK(f.tl.markers[2].color == 2 && f.tl.markers.size() == 3 && f.n == 4);
        for (int i = 0; i < 4; ++i) f.v.addMarker(true);
        CHECK(f.tl.markers[2].color == 0);               // around
        const QImage im = f.v.grab().toImage();
        const qreal d = im.devicePixelRatio();
        CHECK(im.pixelColor(int((int(f.v.tToX(1)) + 4) * d), int((TimelineView::R - 13) * d)) == theme::markerColors[1]);
    }
    {   // linkage: a dragged Main clip takes along what is on it
        F f;
        f.tl.linkMain = true;
        const int a = f.add(ClipKind::Video, 0, 4, 0), o = f.add(ClipKind::Video, 1, 2, 1), s = f.add(ClipKind::Audio, 2, 1, 3),
                  m = f.add(ClipKind::Audio, 0, 20, 4), x = f.add(ClipKind::Video, 7.5, 1, 1);
        f.drag(f.at(2, 0), f.at(5, 0));
        CHECK(std::abs(f.tl.clips[a].start - 3) < 0.05 && f.v.selection() == std::vector<int>{a});
        CHECK(std::abs(f.tl.clips[o].start - f.tl.clips[a].start - 1) < 1e-9 && std::abs(f.tl.clips[s].start - f.tl.clips[a].start - 2) < 1e-9);
        CHECK(f.tl.clips[m].start == 0 && f.tl.clips[x].start == 7.5 && f.n == 1);
        f.drag(f.at(5, 0), f.at(7, 0));                  // the overlay (now 6..8) would lie on x: it gets another track
        CHECK(!f.tl.overlaps(f.tl.clips[o].track, f.tl.clips[o].start, f.tl.clips[o].end(), o) && f.tl.clips[o].track != 1);
        const double os = f.tl.clips[o].start;
        f.v.setSelected(a);
        CHECK(f.v.nudgeSelected(1) && std::abs(f.tl.clips[o].start - os - 1 / f.tl.fps) < 1e-9);
        CHECK(f.v.nudgeSelected(-1));
        f.tl.clips[x].start = 30;
        f.drag(f.at(8.5, 0), f.at(9, 1));                // onto another row: what was on it stays
        CHECK(f.tl.clips[a].track == 1 && std::abs(f.tl.clips[a].start - 5.5) < 0.05 && std::abs(f.tl.clips[o].start - os) < 1e-9);
        // magnet on: B dragged in front of A, both take their overlay along; an overlay dragged alone goes alone
        F g;
        g.tl.linkMain = g.tl.magnetMain = true;
        const int ga = g.add(ClipKind::Video, 0, 4, 0), gb = g.add(ClipKind::Video, 4, 2, 0), oa = g.add(ClipKind::Video, 1, 1, 1), ob = g.add(ClipKind::Video, 4.5, 1, 1);
        g.drag(g.at(5, 0), g.at(1.2, 0));
        CHECK(g.tl.clips[gb].start == 0 && g.tl.clips[ga].start == 2);
        CHECK(std::abs(g.tl.clips[ob].start - 0.5) < 1e-6 && std::abs(g.tl.clips[oa].start - 3) < 1e-6 && g.n == 1);
        g.drag(g.at(3.5, 1), g.at(8.5, 1));
        CHECK(std::abs(g.tl.clips[oa].start - 8) < 0.05 && g.tl.clips[ga].start == 2 && g.n == 2);
        g.v.setSelected(gb);
        g.v.deleteSelected();                            // A closes up; the title of the deleted clip stays
        CHECK(g.tl.clips.size() == 3 && g.tl.clips[0].start == 0 && std::abs(g.tl.clips[2].start - 0.5) < 1e-6);
        CHECK(!g.v.nudgeSelected(1));
    }
    {   // linkage under random edits: no overlap, no clip before 0 or without length, Main packed while the magnet is on
        std::mt19937 rnd(7);
        const auto pick = [&](int n) { return int(rnd() % unsigned(n)); };
        for (int round = 0; round < 60; ++round) {
            F f;
            f.tl.linkMain = true;
            f.tl.magnetMain = round % 2;
            for (int i = 0; i < 4; ++i) f.add(ClipKind::Video, i * 4, 4, 0);
            for (int i = 0; i < 4; ++i) f.add(ClipKind::Video, i * 4 + 1, 2, 1 + i % 2);
            for (int i = 0; i < 3; ++i) f.add(ClipKind::Audio, i * 5, 1.5, 3 + i % 2);
            if (round % 4 == 0) for (int i : {0, 5}) f.tl.clips[i].curve = {{0, 1}, {f.tl.clips[i].out, 1.0001}};
            if (round % 3 == 0) { f.tl.clips[4].group = f.tl.clips[8].group = 1; f.tl.clips[1].group = f.tl.clips[10].group = 2; }
            for (int step = 0; step < 25 && !f.tl.clips.empty(); ++step) {
                const int i = pick(int(f.tl.clips.size())), op = pick(14);
                const Clip c = f.tl.clips[i];
                f.v.setPlayhead(pick(200) / 10.0, false);
                if (op < 5) {
                    const double t = c.start + c.length() * (op == 0 ? 0.01 : op == 1 ? 0.99 : 0.5);
                    f.drag(f.at(t, c.track), QPoint(f.at(t + (pick(160) - 80) / 10.0, c.track).x(), f.at(0, op == 4 ? pick(f.tl.trackCount()) : c.track).y()));
                } else {
                    f.v.setSelected(i);
                    if (op == 5) f.v.deleteSelected();
                    else if (op == 6) f.v.rippleDeleteSelected();
                    else if (op == 7) { f.v.copySelected(); f.v.paste(); }
                    else if (op == 8) f.v.duplicateSelected();
                    else if (op == 9) f.v.trimToPlayhead(pick(2));
                    else if (op == 10) f.v.nudgeSelected(pick(9) - 4);
                    else if (op == 11) f.v.moveSelectedTracks(pick(2) ? 1 : -1);
                    else if (op == 12) {
                        std::vector<int> two{i, pick(int(f.tl.clips.size()))};
                        f.click(f.at(c.start + c.length() / 2, c.track));
                        const Clip& o = f.tl.clips[two[1]];
                        f.click(f.at(o.start + o.length() / 2, o.track), Qt::ControlModifier);
                        f.v.compoundSelected();
                    } else if (f.tl.clips[i].nested) f.v.breakSelected();
                    else f.v.addAdjustment();
                }
                double end = 0;
                std::vector<const Clip*> main;
                bool ok = true;
                for (size_t k = 0; k < f.tl.clips.size(); ++k) {
                    const Clip& q = f.tl.clips[k];
                    ok &= q.start >= 0 && q.length() > 0 && (f.tl.tracks[q.track].kind == TrackKind::Visual) == q.visual();
                    for (size_t j = 0; j < k; ++j) {
                        const Clip& o = f.tl.clips[j];
                        ok &= o.track != q.track || std::min(o.end(), q.end()) - std::max(o.start, q.start) < 1e-6;
                    }
                    if (q.track == 0) main.push_back(&q);
                }
                std::sort(main.begin(), main.end(), [](const Clip* x, const Clip* y) { return x->start < y->start; });
                for (const Clip* q : main) { ok &= !f.tl.magnetMain || std::abs(q->start - end) < 1e-6; end = q->end(); }
                if (!ok) std::printf("round %d, step %d, operation %d, clip %d\n", round, step, op, i);
                CHECK(ok);
            }
        }
    }
    {   // more tracks than fit: the rows scroll, the ruler stays
        F f;
        CHECK(f.v.minimumHeight() == TimelineView::R + 3 * TimelineView::H && f.v.rowScroll() == 0);
        const auto wheel = [&](int dy, Qt::KeyboardModifiers m = {}) {
            QWheelEvent e(QPointF(300, 100), QPointF(300, 100), QPoint(), QPoint(0, dy), Qt::NoButton, m, Qt::NoScrollPhase, false);
            QApplication::sendEvent(&f.v, &e);
        };
        f.v.resize(1000, TimelineView::R + 4 * TimelineView::H);     // 5 tracks and the two buttons need more
        f.v.grab();                                      // a hidden widget gets its resize event here
        const int hidden = TimelineView::H + 56, y0 = f.v.rowY(0);
        wheel(-120);
        CHECK(f.v.rowScroll() == TimelineView::H && f.v.rowY(0) == y0 - TimelineView::H && f.v.xToT(TimelineView::HDR) == 0);
        wheel(-1200);
        CHECK(f.v.rowScroll() == hidden);                // the end
        wheel(-120, Qt::AltModifier);
        CHECK(f.v.rowScroll() == hidden && f.v.xToT(TimelineView::HDR) > 0);   // Alt: left and right
        wheel(1200, Qt::AltModifier);
        const int a = f.add(ClipKind::Audio, 0, 3, 4), top = f.add(ClipKind::Video, 0, 3, 2);
        f.click(f.at(1, 4));                             // a click hits the scrolled row
        CHECK(f.v.selected() == a);
        f.click(QPoint(int(f.v.tToX(2)), 5));            // the ruler is still the ruler
        CHECK(std::abs(f.v.playhead() - 2) < 0.05);
        const QImage im = f.v.grab().toImage();
        CHECK(im.pixelColor(im.width() - 30, int(2 * im.devicePixelRatio())) == theme::bg1);
        f.v.setSelected(top);                            // selected by a command: its row comes into view
        CHECK(f.v.rowY(2) >= TimelineView::R);
        f.v.resize(1000, 420);
        f.v.grab();
        CHECK(f.v.rowScroll() == 0);                     // all fits again
    }
    {   // copy / paste attributes
        F f;
        const int a = f.add(ClipKind::Video, 0, 3, 0), b = f.add(ClipKind::Video, 3, 3, 0), s = f.add(ClipKind::Audio, 0, 3, 3);
        CHECK(!f.v.copyAttributes() && !f.v.pasteAttributes(~0));
        f.tl.clips[a].fx.blur = 0.5; f.tl.clips[a].volume = 0.3;
        f.v.setSelected(a);
        CHECK(f.v.copyAttributes() && f.v.hasAttributes());
        f.v.setSelected(s);
        CHECK(f.v.pastableAttributes() == AttrAudio && !f.v.pasteAttributes(AttrEffects) && f.n == 0);
        f.v.selectAll();
        CHECK(f.v.pasteAttributes(AttrEffects | AttrAudio) && f.n == 1);
        CHECK(f.tl.clips[b].fx.blur == 0.5 && f.tl.clips[b].volume == 0.3 && f.tl.clips[s].volume == 0.3 && f.last.clips[b].volume == 1);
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

    // two linked pairs: videos 0 and 2 on Main, their audio 1 and 3 on track 3
    const auto link = [](F& f) {
        for (int i = 0; i < 2; ++i) {
            const int v = f.add(ClipKind::Video, i * 4, 4, 0), a = f.add(ClipKind::Audio, i * 4, 4, 3);
            f.tl.clips[v].group = f.tl.clips[a].group = i + 1;
        }
    };
    using V = std::vector<int>;
    {   // clip on / off
        F f;
        f.add(ClipKind::Video, 0, 2, 0); f.add(ClipKind::Video, 0, 2, 1);
        CHECK(!f.v.toggleSelected() && f.n == 0);
        f.v.setSelected(0);
        const QImage on = f.v.grab().toImage();
        CHECK(f.v.toggleSelected() && !f.tl.clips[0].enabled && f.tl.clips[1].enabled && f.n == 1 && f.last.clips[0].enabled);
        CHECK(f.v.grab().toImage() != on);               // dimmed
        f.v.selectAll();                                 // mixed: all off, then all on
        CHECK(f.v.toggleSelected() && !f.tl.clips[0].enabled && !f.tl.clips[1].enabled);
        CHECK(f.v.toggleSelected() && f.tl.clips[0].enabled && f.tl.clips[1].enabled && f.n == 3);
        f.tl.tracks[0].locked = f.tl.tracks[1].locked = true;
        CHECK(!f.v.toggleSelected() && f.n == 3);
    }
    {   // group and ungroup commands
        F f;
        f.add(ClipKind::Video, 0, 2, 0); f.add(ClipKind::Audio, 0, 2, 3); f.add(ClipKind::Video, 5, 2, 0);
        f.v.setSelected(0);
        CHECK(!f.v.groupSelected() && !f.v.ungroupSelected() && f.n == 0);
        f.click(f.at(1, 0)); f.click(f.at(1, 3), Qt::ControlModifier);
        CHECK(f.v.groupSelected() && f.tl.clips[0].group == 1 && f.tl.clips[1].group == 1 && f.tl.clips[2].group == 0);
        CHECK(f.n == 1 && f.last.clips[0].group == 0 && !f.v.groupSelected() && f.n == 1);
        f.v.selectAll();
        CHECK(f.v.groupSelected() && f.tl.clips[0].group == f.tl.clips[2].group && f.n == 2);   // a bigger group takes the smaller one in
        CHECK(f.v.ungroupSelected() && f.tl.clips[0].group == 0 && f.tl.clips[2].group == 0 && f.n == 3);
    }
    {   // the pressed clip is the primary one, so the inspector edits that clip; its group is selected with it
        F f;
        link(f);
        QSignalSpy sel(&f.v, &TimelineView::selectionChanged);
        f.click(f.at(1, 0));
        CHECK(f.v.selected() == 0 && f.v.selection() == (V{0, 1}) && sel.last()[0].toInt() == 0);
        f.click(f.at(1, 3));
        CHECK(f.v.selected() == 1 && f.v.selection() == (V{0, 1}) && sel.last()[0].toInt() == 1);
        f.click(f.at(5, 0));
        CHECK(f.v.selected() == 2 && f.v.selection() == (V{2, 3}));
        f.v.setSelected(0);
        CHECK(f.v.selected() == 0);
        CHECK(f.v.selectNeighbor(1) && f.v.selected() == 2);
        f.click(f.at(1, 3), Qt::ControlModifier);        // Ctrl+click adds and removes whole groups
        CHECK(f.v.selected() == 1 && f.v.selection() == (V{0, 1, 2, 3}));
        f.click(f.at(1, 0), Qt::ControlModifier);
        CHECK(f.v.selection() == (V{2, 3}));
        f.tl.tracks[3].locked = true;
        f.click(f.at(1, 0));
        CHECK(f.v.selection() == V{0});
        f.tl.tracks[3].locked = false;
        QSignalSpy menu(&f.v, &TimelineView::clipMenuRequested);
        QTest::mouseClick(&f.v, Qt::RightButton, {}, f.at(5, 3));
        CHECK(menu.count() == 1 && f.v.selected() == 3 && f.v.selection() == (V{2, 3}));
        QTest::mouseClick(&f.v, Qt::RightButton, {}, f.at(5, 1));
        CHECK(menu.count() == 1 && f.n == 0);
    }
    {   // drag, nudge, track change
        F f;
        link(f);
        f.drag(f.at(6, 3), f.at(8, 3));
        CHECK(f.n == 1 && f.tl.clips[2].start == f.tl.clips[3].start && std::abs(f.tl.clips[2].start - 6) < 0.03);
        CHECK(f.v.nudgeSelected(1) && f.tl.clips[2].start == f.tl.clips[3].start && f.n == 2);
        f.drag(f.at(8, 0), f.at(8, 1));                  // the pressed clip changes track, the audio cannot
        CHECK(f.tl.clips[2].track == 1 && f.tl.clips[3].track == 3 && f.n == 3);
        CHECK(f.v.moveSelectedTracks(1) && f.tl.clips[2].track == 2 && f.tl.clips[3].track == 3);
    }
    {   // edge trim: a partner from the same file that shares the edge follows, a title does not
        F f;
        link(f);
        const int t = f.add(ClipKind::Text, 4, 4, 1);
        f.tl.clips[t].path.clear(); f.tl.clips[t].group = 2;
        f.drag(f.at(8, 0) - QPoint(3, 0), f.at(7, 0));
        CHECK(f.n == 1 && f.tl.clips[2].out < 3.2 && f.tl.clips[3].out == f.tl.clips[2].out && f.tl.clips[t].length() == 4);
        f.drag(f.at(4, 3) + QPoint(3, 0), f.at(5, 3));
        CHECK(f.n == 2 && f.tl.clips[3].in > 0.8 && f.tl.clips[2].in == f.tl.clips[3].in && f.tl.clips[2].start == f.tl.clips[3].start);
        f.drag(f.at(8, 1) - QPoint(3, 0), f.at(6.5, 1)); // a clip without a file is still trimmed itself
        CHECK(f.n == 3 && f.tl.clips[t].length() < 2.7);
    }
    {   // magnet: a clip that is made longer keeps its place in the row, at both edges; a drag of nothing is no undo step
        F f;
        f.tl.magnetMain = true;
        f.add(ClipKind::Image, 0, 0, 0);
        const int b = f.add(ClipKind::Video, 5, 1, 0), c = f.add(ClipKind::Image, 6, 0, 0);
        f.drag(f.at(5, 0) - QPoint(3, 0), f.at(12, 0));
        CHECK(f.n == 1 && f.tl.clips[0].start == 0 && std::abs(f.tl.clips[0].end() - 12) < 0.05 && f.tl.clips[b].start == f.tl.clips[0].end());
        const double at = f.tl.clips[c].start, len = f.tl.clips[c].length();
        f.drag(f.at(at, 0) + QPoint(3, 0), f.at(at - 9, 0));
        CHECK(f.n == 2 && std::abs(f.tl.clips[c].start - at) < 1e-6 && std::abs(f.tl.clips[c].length() - len - 9) < 0.1);
        CHECK(f.tl.clips[b].start < f.tl.clips[c].start);
        const QPoint p = f.at(1, 0);
        f.drag(p, p + QPoint(0, 1));
        CHECK(f.n == 2);
    }
    {   // a grouped title that is dragged along with its Main clip onto another title goes to a free track
        F f;
        f.tl.magnetMain = true;
        f.add(ClipKind::Video, 0, 3, 0);
        const int v = f.add(ClipKind::Video, 3, 2, 0), t = f.add(ClipKind::Text, 6, 1, 1);
        f.add(ClipKind::Text, 3, 1, 1);
        f.tl.clips[v].group = f.tl.clips[t].group = 1;
        f.drag(f.at(4, 0), f.at(0.4, 0));
        CHECK(f.n == 1 && f.tl.clips[v].start == 0);
        CHECK(!f.tl.overlaps(f.tl.clips[t].track, f.tl.clips[t].start, f.tl.clips[t].end(), t) && f.tl.clips[t].track == 2);
    }
    {   // the edge follows the mouse: a title gets longer, and a 2x clip keeps its other edge
        F f;
        const int t = f.add(ClipKind::Text, 2, 3, 1), v = f.add(ClipKind::Video, 1, 8, 0);
        f.tl.clips[t].still = true; f.tl.clips[t].srcDur = 0; f.tl.clips[v].speed = 2;
        f.drag(f.at(5, 1) - QPoint(3, 0), f.at(9, 1));
        CHECK(f.n == 1 && std::abs(f.tl.clips[t].end() - 9) < 0.05 && f.tl.clips[t].start == 2);
        f.drag(f.at(1, 0) + QPoint(3, 0), f.at(2, 0));
        CHECK(f.n == 2 && std::abs(f.tl.clips[v].start - 2) < 0.05 && std::abs(f.tl.clips[v].end() - 5) < 1e-6);
    }
    {   // split with the blade and at the playhead
        F f;
        link(f);
        f.v.setBlade(true);
        f.click(f.at(2, 0));
        CHECK(f.n == 1 && f.tl.clips.size() == 6 && f.last.clips.size() == 4);
        CHECK(f.tl.clips[0].group == 1 && f.tl.clips[1].group == 1 && f.tl.clips[4].group == 3 && f.tl.clips[5].group == 3);
        f.v.setPlayhead(6, false);
        CHECK(f.v.splitAllAtPlayhead() && f.tl.clips.size() == 8 && f.n == 2);
        CHECK(f.tl.clips[6].group == 4 && f.tl.clips[7].group == 4 && f.tl.clips[2].group == 2);
    }
    {   // paste and duplicate: copies are a group of their own and stay in sync
        F f;
        f.tl.magnetMain = true;
        link(f);
        f.v.setSelected(0);
        f.v.duplicateSelected();
        CHECK(f.n == 1 && f.tl.clips.size() == 6 && f.tl.clips[4].group == 3 && f.tl.clips[5].group == 3);
        CHECK(f.tl.clips[4].start == f.tl.clips[5].start && f.tl.clips[2].start == f.tl.clips[3].start && f.tl.duration() == 12);
        for (size_t i = 0; i < f.tl.clips.size(); ++i) CHECK(!f.tl.overlaps(f.tl.clips[i].track, f.tl.clips[i].start, f.tl.clips[i].end(), int(i)));
        f.v.copySelected();
        f.v.setPlayhead(12, false);
        f.v.paste();
        CHECK(f.tl.clips.size() == 8 && f.tl.clips[6].group == 4 && f.tl.clips[7].group == 4 && f.tl.clips[6].start == f.tl.clips[7].start);
    }
    // syncGroups through the commands; every command is one undo step whose snapshot has the old places
    const auto undoOk = [](const F& f) { return f.n == 1 && f.last.clips[2].start == 4 && f.last.clips[3].start == 4 && f.last.trackCount() == 5; };
    for (const bool magnet : {true, false}) {            // ripple delete of a pair: the later pair closes up once
        F f;
        f.tl.magnetMain = magnet;
        link(f);
        f.v.setSelected(0);
        f.v.rippleDeleteSelected();
        CHECK(f.tl.clips.size() == 2 && f.tl.clips[0].start == 0 && f.tl.clips[1].start == 0 && undoOk(f));
        F g;                                             // only the video is deleted: the later audio follows, to a free track
        g.tl.magnetMain = magnet;
        link(g);
        g.tl.clips[0].group = g.tl.clips[1].group = 0;
        g.v.setSelected(0);
        g.v.rippleDeleteSelected();
        CHECK(g.tl.clips[1].start == 0 && g.tl.clips[2].start == 0 && g.tl.clips[2].track == 4 && undoOk(g));
        F h;                                             // a locked partner stays
        h.tl.magnetMain = magnet;
        link(h);
        h.tl.tracks[3].locked = true;
        h.v.setSelected(0);
        h.v.rippleDeleteSelected();
        CHECK(h.tl.clips.size() == 3 && h.tl.clips[1].start == 0 && h.tl.clips[0].start == 0 && h.tl.clips[2].start == 4 && undoOk(h));
    }
    {   // delete and trim with the magnet
        F f;
        f.tl.magnetMain = true;
        link(f);
        f.v.setSelected(0);
        f.v.deleteSelected();
        CHECK(f.tl.clips[0].start == 0 && f.tl.clips[1].start == 0 && undoOk(f));
        F g;
        g.tl.magnetMain = true;
        link(g);
        g.v.setPlayhead(1, false);
        CHECK(g.v.trimToPlayhead(true) && undoOk(g));    // nothing selected: the Main clip and its partner
        CHECK(g.tl.clips[0].start == 0 && g.tl.clips[1].start == 0 && g.tl.clips[0].in == 1 && g.tl.clips[1].in == 1);
        CHECK(g.tl.clips[2].start == 3 && g.tl.clips[3].start == 3);
        F h;                                             // reorder by dragging
        h.tl.magnetMain = true;
        link(h);
        h.drag(h.at(2, 0), h.at(7.5, 0));
        CHECK(h.tl.clips[2].start == 0 && h.tl.clips[3].start == 0 && h.tl.clips[0].start == 4 && h.tl.clips[1].start == 4 && undoOk(h));
        CHECK(h.tl.clips[1].track == 3 && h.tl.clips[3].track == 3);
        F k;                                             // the sound lands on an ungrouped sound: it goes to a free track
        k.tl.magnetMain = true;
        link(k);
        k.tl.clips[2].group = k.tl.clips[3].group = 0;
        k.drag(k.at(2, 0), k.at(7.5, 0));
        CHECK(k.tl.clips[0].start == 4 && k.tl.clips[1].start == 4 && k.tl.clips[1].track == 4 && k.tl.clips[3].start == 4 && undoOk(k));
    }
    {   // a file dropped into Main pushes the later pair, sound included
        F f;
        f.tl.magnetMain = true;
        link(f);
        const int m = library.add(dataDir() + "/testmedia/clips/clip01.mp4");
        CHECK(QTest::qWaitFor([&] { return library.at(m).ready; }, 20000));
        QMimeData md;
        md.setData("application/x-framedeck-media", QByteArray::number(m));
        QDragEnterEvent enter(f.at(4.2, 0), Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&f.v, &enter);
        QDropEvent drop(QPointF(f.at(4.2, 0)), Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&f.v, &drop);
        CHECK(f.tl.clips.size() == 5 && f.tl.clips[4].start == 4 && f.tl.clips[0].start == 0 && f.tl.clips[1].start == 0);
        CHECK(f.tl.clips[2].start > 5 && f.tl.clips[2].start == f.tl.clips[3].start && undoOk(f));

        // a disabled clip is silent, and does not show in a transition with its neighbour
        auto t = std::make_shared<Timeline>();
        t->clips = {Clip::media(ClipKind::Video, library.at(m).path, library.at(m).dur, 0, 0)};
        std::vector<float> o(4800 * 2);
        const auto loud = [&] {
            AudioMixer mix;
            mix.setTimeline(t);
            mix.mix(1, o.data(), 4800);
            return std::any_of(o.begin(), o.end(), [](float x) { return std::abs(x) > 0.01f; });
        };
        CHECK(loud());
        t->clips[0].enabled = false;
        CHECK(!loud());
        Timeline x;
        x.addText(0); x.addText(3);
        x.clips[1].track = x.clips[0].track;
        x.clips[0].style.box = Qt::red; x.clips[1].style.box = Qt::blue;
        x.clips[1].transition = Transition::Crossfade; x.clips[1].transitionDur = 1;
        x.clips[0].enabled = false;
        ReaderPool pool(2, false);
        const QImage img = renderFrame(x, 3.1, {320, 180}, pool, true);
        bool red = false;
        for (int py = 0; py < 180; ++py) for (int px = 0; px < 320; ++px) { const QRgb c = img.pixel(px, py); red |= qRed(c) > 60 && qGreen(c) < 40 && qBlue(c) < 40; }
        CHECK(!red);
    }

    std::puts("timeline_test OK");
    return 0;
}
