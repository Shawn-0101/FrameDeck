#include <QtWidgets>
#include <QTest>
#include <cmath>
#include <cstdio>
#define main fd_main            // the real MainWindow lives in main.cpp
#include "main.cpp"
#undef main

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
#define NEAR(a, b) CHECK(std::abs((a) - (b)) < 1e-6)

struct AppTestAccess {   // MainWindow's friend: the tests look at the document
    static Timeline& tl(MainWindow& w) { return w.tl; }
    static size_t undos(MainWindow& w) { return w.undo.size(); }
    static TimelineView* timeline(MainWindow& w) { return w.timeline; }
    static MediaPanel* panel(MainWindow& w) { return w.panel; }
};

static int visibleItems(MediaPanel* p) {
    int n = 0;
    for (int i = 0; i < p->bin->count(); ++i) n += !p->bin->item(i)->isHidden();
    return n;
}

static Timeline clips3() {
    Timeline tl;
    for (int i = 0; i < 3; ++i)
        tl.clips.push_back(Clip::media(ClipKind::Video, dataDir() + QString("/testmedia/clips/clip0%1.mp4").arg(i + 1), 2.5, i * 2.5, 0));
    return tl;
}

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    useDataTemp();

    // sizes: keep aspect, even
    for (int w : {1920, 1280, 1081, 720}) for (int h : {1080, 607, 1920}) {
        Timeline tl; tl.width = w; tl.height = h;
        for (int p = 0; p < 6; ++p) {
            const QSize s = exportSize(tl, p);
            CHECK(s.width() % 2 == 0 && s.height() % 2 == 0);
            CHECK(std::abs(double(s.width()) / s.height() - double(w) / h) < 1.5 * std::max(w, h) / double(std::min(w, h)) / std::min(s.width(), s.height()));
            if (p) CHECK(std::min(s.width(), s.height()) == (std::vector<int>{0, 2160, 1440, 1080, 720, 480})[p]);
        }
    }
    Timeline hd;
    CHECK(exportSize(hd, 0) == QSize(1920, 1080));
    CHECK(exportSize(hd, 4) == QSize(1280, 720));
    CHECK(exportSize(hd, 5) == QSize(854, 480));

    // bitrate grows with size, fps and quality
    CHECK(exportKbps({1920, 1080}, 30, 1) == 8000);
    CHECK(exportKbps({3840, 2160}, 30, 1) > exportKbps({1920, 1080}, 30, 1));
    CHECK(exportKbps({1920, 1080}, 60, 1) > exportKbps({1920, 1080}, 30, 1));
    for (int q = 0; q < 3; ++q) CHECK(exportKbps({1280, 720}, 30, q + 1) > exportKbps({1280, 720}, 30, q));
    CHECK(exportKbps({2, 2}, 1, 0) >= 200);

    // title
    CHECK(windowTitle("", false) == "Untitled - FrameDeck");
    CHECK(windowTitle("E:/x/My Film.fdproj", false) == "My Film - FrameDeck");
    CHECK(windowTitle("E:/x/My Film.fdproj", true) == "My Film* - FrameDeck");

    // cuts: starts and ends on any track
    Timeline c;
    c.clips.push_back(Clip::media(ClipKind::Video, "a.mp4", 4, 1, 0));    // 1..5
    c.clips.push_back(Clip::media(ClipKind::Audio, "s.wav", 2, 3, 3));    // 3..5
    c.clips.push_back(Clip::media(ClipKind::Video, "b.mp4", 2, 7, 1));    // 7..9
    NEAR(nextCut(c, 0), 1); NEAR(nextCut(c, 1), 3); NEAR(nextCut(c, 3), 5); NEAR(nextCut(c, 5), 7);
    NEAR(nextCut(c, 8), 9); NEAR(nextCut(c, 9), 9); NEAR(nextCut(c, 20), 20);
    NEAR(prevCut(c, 20), 9); NEAR(prevCut(c, 9), 7); NEAR(prevCut(c, 7), 5); NEAR(prevCut(c, 1), 0);
    NEAR(prevCut(c, 0.5), 0); NEAR(prevCut(c, 0), 0);
    NEAR(nextCut(Timeline(), 0), 0);

    // dialog widget: read settings without exec()
    const Timeline tl = clips3();
    const QString out = dataDir() + "/tmp/app_test.mp4";
    QFile::remove(out);
    ExportDialog d(tl, out);
    ExportSettings s = d.settings();
    CHECK(s.path == out && s.width == 1920 && s.height == 1080 && s.fps == 30 && s.videoKbps == 16000);   // Canvas, High
    d.findChild<QComboBox*>("preset")->setCurrentIndex(5);
    d.findChild<QComboBox*>("quality")->setCurrentIndex(0);
    d.findChild<QComboBox*>("fps")->setCurrentIndex(1);
    s = d.settings();
    CHECK(s.width == 854 && s.height == 480 && s.fps == 24 && s.videoKbps == exportKbps({854, 480}, 24, 0));
    CHECK(d.findChild<QLabel*>("info")->text().contains("854x480") && d.findChild<QLabel*>("info")->text().contains("MB"));
    d.findChild<QComboBox*>("fps")->setCurrentIndex(0);
    s = d.settings();

    // real export through the progress dialog
    {
        ExportProgress p(tl, s, nullptr);
        p.exec();
        CHECK(!p.cancelled() && p.error().isEmpty());
        CHECK(QFileInfo(out).size() > 10000);
    }
    QFile::remove(out);

    // cancel: partial file removed
    {
        ExportProgress p(tl, s, nullptr);
        QTimer::singleShot(700, &p, [&p] { p.reject(); });
        p.exec();
        CHECK(p.cancelled());
        CHECK(!QFile::exists(out));
    }

    // project round trip (the helpers the main window's Save / Open use)
    Timeline t2 = clips3();
    t2.clips[1].tf.scale = 1.5;
    const QString proj = dataDir() + "/tmp/app_test.fdproj";
    QString err;
    CHECK(saveProject(t2, proj, &err));
    Timeline back;
    CHECK(loadProject(proj, back, &err));
    CHECK(back.clips.size() == 3 && back.clips[1].path == t2.clips[1].path);
    NEAR(back.clips[1].tf.scale, 1.5);
    QFile::remove(proj);

    // main.cpp binds arrows/Home/End as application-wide shortcuts (playhead). A focused number box or
    // text field must still get those keys (inspector editing), and the shortcut must fire elsewhere.
    {
        installEditKeysGuard(qApp);
        QWidget w;
        auto* spin = new QSpinBox(&w);
        auto* line = new QLineEdit("abc", &w);
        auto* other = new QPushButton("x", &w);
        auto* lay = new QVBoxLayout(&w);
        lay->addWidget(spin); lay->addWidget(line); lay->addWidget(other);
        int hits = 0;
        for (Qt::Key k : {Qt::Key_Up, Qt::Key_Left, Qt::Key_Home})
            new QShortcut(QKeySequence(k), &w, [&hits] { ++hits; }, Qt::ApplicationShortcut);
        w.show();
        w.activateWindow();
        CHECK(QTest::qWaitForWindowActive(&w));
        spin->setFocus();
        QTest::keyClick(spin, Qt::Key_Up);
        if (spin->value() != 1 || hits) std::printf("  spin=%d hits=%d\n", spin->value(), hits);
        CHECK(spin->value() == 1 && hits == 0);
        line->setFocus();
        line->setCursorPosition(3);
        QTest::keyClick(line, Qt::Key_Left);
        QTest::keyClick(line, Qt::Key_Home);
        if (line->cursorPosition() || hits) std::printf("  cursor=%d hits=%d\n", line->cursorPosition(), hits);
        CHECK(line->cursorPosition() == 0 && hits == 0);
        other->setFocus();
        QTest::keyClick(other, Qt::Key_Left);
        CHECK(hits == 1);
    }

    // theme: icons
    theme::apply();
    (void)theme::reducedMotion();
    const QStringList names = {"play", "pause", "split", "delete", "ripple", "undo", "redo", "text", "freeze", "detach", "import",
        "export", "save", "open", "new", "snap", "marker", "zoom-in", "zoom-out", "fit", "fullscreen", "volume", "eye", "eye-off",
        "lock", "unlock", "media", "transition", "effects"};
    QList<QImage> imgs;
    for (const QString& n : names) {
        const QIcon ic = theme::icon(n);
        CHECK(!ic.isNull());
        const QImage im = ic.pixmap(32, 32).toImage();
        bool ink = false;
        for (int y = 0; y < im.height() && !ink; ++y) for (int x = 0; x < im.width(); ++x) if (qAlpha(im.pixel(x, y))) { ink = true; break; }
        CHECK(ink);
        for (const QImage& o : imgs) CHECK(o != im);
        imgs << im;
    }
    CHECK(theme::icon("play").pixmap(32, 32, QIcon::Disabled).toImage() != imgs[0]);

    // theme: toasts
    {
        QWidget w;
        w.resize(800, 600);
        w.show();
        CHECK(QTest::qWaitForWindowExposed(&w));
        theme::toast(&w, "First notice");
        theme::toast(&w, "Second notice");
        QTest::qWait(500);
        const auto ts = w.findChildren<QWidget*>("toast");
        CHECK(ts.size() == 2);
        if (ts.size() == 2) {
            CHECK(ts[0]->isVisible() && ts[1]->isVisible());
            CHECK(!ts[0]->geometry().intersects(ts[1]->geometry()));
        }
        QTest::qWait(2400);                                    // 2 s life + 140 ms fade
        CHECK(w.findChildren<QWidget*>("toast").isEmpty());
        theme::toast(&w, "Click me");
        QTest::qWait(300);
        const auto one = w.findChildren<QWidget*>("toast");
        CHECK(one.size() == 1);
        if (one.size() == 1) QTest::mouseClick(one[0], Qt::LeftButton);
        QTest::qWait(400);
        CHECK(w.findChildren<QWidget*>("toast").isEmpty());
    }

    // main window: every action is still there with its shortcut
    {
        MainWindow mw;
        struct A { const char* id; const char* text; QKeySequence ks; };
        const A acts[] = {
            {"new", "New", QKeySequence("Ctrl+N")}, {"open", "Open", QKeySequence("Ctrl+O")}, {"save", "Save", QKeySequence("Ctrl+S")},
            {"saveAs", "Save As", QKeySequence("Ctrl+Shift+S")}, {"import", "Import", QKeySequence("Ctrl+I")},
            {"play", "Play / Pause", QKeySequence("Space")}, {"split", "Split", QKeySequence("S")}, {"text", "Text", QKeySequence("T")},
            {"freeze", "Freeze", {}}, {"detach", "Detach audio", {}}, {"delete", "Delete", QKeySequence(QKeySequence::Delete)},
            {"rippleDelete", "Ripple Delete", QKeySequence("Shift+Delete")}, {"undo", "Undo", QKeySequence(QKeySequence::Undo)},
            {"redo", "Redo", QKeySequence("Ctrl+Y")}, {"fit", "Fit", QKeySequence("Shift+Z")}, {"export", "Export", QKeySequence("Ctrl+E")},
            {"marker", "Marker", QKeySequence("M")}, {"snap", "Snap", QKeySequence("N")}};
        for (const A& a : acts) {
            auto* q = mw.findChild<QAction*>(a.id);
            CHECK(q && q->text() == a.text && q->shortcut() == a.ks);
            if (q && !a.ks.isEmpty()) CHECK(q->toolTip().contains(a.ks.toString(QKeySequence::NativeText)));
            if (q) CHECK(!q->icon().isNull());
        }
        QSet<QKeySequence> keys;
        for (auto* s : mw.findChildren<QShortcut*>()) keys.insert(s->key());
        for (const char* k : {"Ctrl+C", "Ctrl+V", "Ctrl+D", "Ctrl+A", "+", "=", "-", "Left", "Right", "Shift+Left", "Shift+Right", "Home", "End", "Up", "Down", "F11"})
            CHECK(keys.contains(QKeySequence(k)));
        CHECK(mw.findChild<QAction*>("snap")->isChecked());
    }

    // left panel: tabs, filter, tiles
    {
        MainWindow mw;
        mw.resize(1400, 860);
        mw.show();
        CHECK(QTest::qWaitForWindowExposed(&mw));
        MediaPanel* panel = AppTestAccess::panel(mw);
        QStringList names;
        for (auto* b : panel->findChildren<QToolButton*>("panelTab")) { names << b->text(); CHECK(!b->icon().isNull()); }
        CHECK(names == QStringList({"Media", "Audio", "Text", "Transitions", "Effects"}));

        const QString png = dataDir() + "/tmp/panel_a.png", wav = dataDir() + "/tmp/panel_a.wav";
        QImage(8, 8, QImage::Format_RGB32).save(png);
        CHECK(QFile(wav).open(QIODevice::WriteOnly));
        mw.importFiles({dataDir() + "/testmedia/clips/clip01.mp4", png, wav});
        CHECK(visibleItems(panel) == 3);
        for (auto [f, n] : std::initializer_list<std::pair<int, int>>{{MediaPanel::VideoOnly, 1}, {MediaPanel::ImagesOnly, 1}, {MediaPanel::AudioOnly, 1}, {MediaPanel::All, 3}}) {
            panel->setFilter(f);
            CHECK(visibleItems(panel) == n);
        }
        panel->setFilter(MediaPanel::VideoOnly);
        panel->setTab(MediaPanel::AudioTab);                    // the Audio tab = the bin filtered to audio
        CHECK(visibleItems(panel) == 1);
        panel->setTab(MediaPanel::MediaTab);
        CHECK(visibleItems(panel) == 1);                        // the chip filter is still Video
        panel->setFilter(MediaPanel::All);
        QFile::remove(png); QFile::remove(wav);

        // text preset: double-click adds a Text clip in that style, one undo step
        Timeline& tl = AppTestAccess::tl(mw);
        auto* textTiles = panel->findChild<QListWidget*>("textTiles");
        CHECK(textTiles && textTiles->count() == 6);
        size_t u = AppTestAccess::undos(mw);
        emit textTiles->itemDoubleClicked(textTiles->item(2));
        const TextPreset& lt = textPresets()[2];
        CHECK(tl.clips.size() == 1 && tl.clips[0].kind == ClipKind::Text);
        CHECK(tl.clips[0].style.size == lt.style.size && tl.clips[0].style.box == lt.style.box && tl.clips[0].tf.x == lt.x);
        CHECK(AppTestAccess::undos(mw) == u + 1);

        // effect: double-click applies to the selected clip only; nothing selected = refused
        tl = clips3();
        AppTestAccess::timeline(mw)->setSelected(1);
        auto* fxTiles = panel->findChild<QListWidget*>("effectTiles");
        CHECK(fxTiles && fxTiles->count() == 8);
        u = AppTestAccess::undos(mw);
        emit fxTiles->itemDoubleClicked(fxTiles->item(5));      // Warm
        CHECK(std::string(effectPresets()[5].name) == "Warm");
        NEAR(tl.clips[1].color.temperature, 0.4);
        CHECK(tl.clips[0].color.isIdentity() && tl.clips[2].color.isIdentity());
        CHECK(AppTestAccess::undos(mw) == u + 1);
        emit fxTiles->itemDoubleClicked(fxTiles->item(0));      // Blur
        NEAR(tl.clips[1].fx.blur, 0.5);
        AppTestAccess::timeline(mw)->setSelected(-1);
        u = AppTestAccess::undos(mw);
        emit fxTiles->itemDoubleClicked(fxTiles->item(1));
        CHECK(AppTestAccess::undos(mw) == u && tl.clips[1].fx.sharpen == 0);

        // animations: Text tab row (4 tiles) and Effects > Animations (6); double-click applies to the selected clip, one undo step
        auto* textAnim = panel->findChild<QListWidget*>("textAnimTiles");
        auto* fxAnim = panel->findChild<QListWidget*>("effectAnimTiles");
        CHECK(textAnim && textAnim->count() == 4 && fxAnim && fxAnim->count() == 6);
        CHECK(textAnim->item(0)->text() == "Typewriter" && fxAnim->item(0)->text() == "Fade in" && fxAnim->item(5)->text() == "Wipe in");
        CHECK(!textAnim->item(1)->icon().isNull() && textAnim->item(1)->icon().pixmap(72, 40).toImage() != textAnim->item(2)->icon().pixmap(72, 40).toImage());
        AppTestAccess::timeline(mw)->setSelected(1);
        u = AppTestAccess::undos(mw);
        emit fxAnim->itemDoubleClicked(fxAnim->item(2));        // Zoom in
        CHECK(tl.clips[1].anim.in == Anim::Zoom && tl.clips[1].anim.out == Anim::None && AppTestAccess::undos(mw) == u + 1);
        CHECK(tl.clips[0].anim.in == Anim::None && tl.clips[2].anim.in == Anim::None);
        emit fxAnim->itemDoubleClicked(fxAnim->item(1));        // Fade out
        CHECK(tl.clips[1].anim.in == Anim::Zoom && tl.clips[1].anim.out == Anim::Fade && AppTestAccess::undos(mw) == u + 2);
        emit textAnim->itemDoubleClicked(textAnim->item(0));    // Typewriter: text clips only, refused on video
        CHECK(tl.clips[1].anim.in == Anim::Zoom && AppTestAccess::undos(mw) == u + 2);
        emit textAnim->itemDoubleClicked(textAnim->item(1));    // Pop works on any visual clip
        CHECK(tl.clips[1].anim.in == Anim::Pop && AppTestAccess::undos(mw) == u + 3);
        AppTestAccess::timeline(mw)->setSelected(-1);
        emit textAnim->itemDoubleClicked(textAnim->item(1));
        CHECK(AppTestAccess::undos(mw) == u + 3);
        tl.clips.push_back(Clip());                             // a text clip takes Typewriter
        tl.clips.back().kind = ClipKind::Text; tl.clips.back().still = true; tl.clips.back().out = 2; tl.clips.back().track = 1;
        AppTestAccess::timeline(mw)->setSelected(3);
        emit textAnim->itemDoubleClicked(textAnim->item(0));
        CHECK(tl.clips[3].anim.in == Anim::Typewriter);
        tl.clips.pop_back();
        AppTestAccess::timeline(mw)->setSelected(-1);

        // transition drop: refused on the first clip (nothing before it), applied on a later one
        TimelineView* tv = AppTestAccess::timeline(mw);
        auto drop = [&](const char* type, double t, const char* id = "0") {
            QMimeData md;
            md.setData(QString("application/x-framedeck-") + type, id);
            const QPointF pos(tv->tToX(t), tv->rowY(0) + TimelineView::H / 2);
            QDragEnterEvent enter(pos.toPoint(), Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier);   // Qt only routes a drop after an accepted enter
            QApplication::sendEvent(tv, &enter);
            CHECK(enter.isAccepted());
            QDropEvent ev(pos, Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(tv, &ev);
        };
        u = AppTestAccess::undos(mw);
        drop("transition", 1.0);
        CHECK(tl.clips[0].transition == Transition::None && AppTestAccess::undos(mw) == u);
        QTest::qWait(300);
        CHECK(!mw.findChildren<QWidget*>("toast").isEmpty());   // "Drop on a clip that follows another clip"
        drop("transition", 3.0);
        CHECK(tl.clips[1].transition == Transition::Crossfade && AppTestAccess::undos(mw) == u + 1);
        tl.clips[1].anim = ClipAnim{};
        drop("anim", 3.0);                                      // id 0 = Typewriter: refused on a video clip
        CHECK(tl.clips[1].anim.in == Anim::None && AppTestAccess::undos(mw) == u + 1);
        drop("anim", 3.0, "1");                                 // Pop
        CHECK(tl.clips[1].anim.in == Anim::Pop && AppTestAccess::undos(mw) == u + 2);
        tl.tracks[0].locked = true;                             // a locked track refuses
        drop("effect", 3.0);
        drop("anim", 3.0, "1");
        CHECK(AppTestAccess::undos(mw) == u + 2);
        CHECK(applyEffect(tl, 1, 2) == Apply::Locked && applyTransition(tl, 1, 2) == Apply::Locked);
        CHECK(addTextPreset(tl, 0, 0) >= 0);                    // text goes to a free track above Main
    }

    // hover scrub: x over the thumbnail picks a cached frame; the edges clamp
    CHECK(scrubFrame(-5, 128) == 0 && scrubFrame(0, 128) == 0 && scrubFrame(127, 128) == kScrubFrames - 1);
    CHECK(scrubFrame(128, 128) == kScrubFrames - 1 && scrubFrame(500, 128) == kScrubFrames - 1);
    CHECK(scrubFrame(64, 128) == 6 && scrubFrame(10, 128) == 0 && scrubFrame(11, 128) == 1 && scrubFrame(5, 0) == 0);

    // recent projects: add moves to the top, at most 10, remove, file survives a reload
    {
        const QString root = dataDir() + "/tmp/recent_test";
        QDir(root).removeRecursively();
        CHECK(loadRecent(root).isEmpty());
        addRecent(root, "E:/x/a.fdproj");
        addRecent(root, "E:/x/b.fdproj");
        addRecent(root, "E:\\x\\A.fdproj");                     // same file again (other case and slashes): moves up
        CHECK(loadRecent(root) == QStringList({"E:/x/A.fdproj", "E:/x/b.fdproj"}));
        removeRecent(root, "E:/x/b.fdproj");
        CHECK(loadRecent(root) == QStringList({"E:/x/A.fdproj"}));
        for (int i = 0; i < 12; ++i) addRecent(root, QString("E:/x/p%1.fdproj").arg(i));
        const QStringList l = loadRecent(root);
        CHECK(l.size() == 10 && l[0] == "E:/x/p11.fdproj" && l[9] == "E:/x/p2.fdproj");
        StartScreen ss(root);                                   // rows for missing files offer Remove
        CHECK(ss.findChildren<QPushButton*>().size() == 12);
        QDir(root).removeRecursively();
    }

    if (fails) return 1;
    std::printf("app_test OK\n");
    return 0;
}
