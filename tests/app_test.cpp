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
    static void seek(MainWindow& w, double t) { w.seekTo(t); }
    static double head(MainWindow& w) { return w.playhead; }
    static double rate(MainWindow& w) { return w.shuttleRate; }
    static Keymap& keys(MainWindow& w) { return w.keys; }
};

static QString keysDir() {                     // a MainWindow never reads or writes the real keys.json
    const QString d = dataDir() + "/tmp/keys_app_test";
    QDir(d).removeRecursively();
    return d;
}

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

    // export targets set the other boxes and the file ending
    {
        ExportDialog e(tl, out, nullptr);
        auto* target = e.findChild<QComboBox*>("target");
        target->setCurrentIndex(6);
        CHECK(e.settings().path.endsWith(".gif") && e.settings().height == 480 && e.settings().fps == 15);
        target->setCurrentIndex(7);
        CHECK(e.settings().path.endsWith(".mp3") && !e.findChild<QComboBox*>("preset")->isEnabled());
        target->setCurrentIndex(3);
        CHECK(e.settings().path.endsWith(".mp4") && e.settings().height == 1080 && e.settings().fps == 30 && e.findChild<QComboBox*>("preset")->isEnabled());
        e.findChild<QLineEdit*>("path")->setText("x.gif");
        CHECK(e.settings().path == "x.gif.mp4");
    }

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
        "lock", "unlock", "media", "transition", "effects", "keyboard", "select", "blade", "link"};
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
        MainWindow mw(keysDir());
        struct A { const char* id; const char* text; QKeySequence ks; };
        const A acts[] = {
            {"new", "New", QKeySequence("Ctrl+N")}, {"open", "Open", QKeySequence("Ctrl+O")}, {"save", "Save", QKeySequence("Ctrl+S")},
            {"saveAs", "Save As", QKeySequence("Ctrl+Alt+S")}, {"import", "Import", QKeySequence("Ctrl+I")},
            {"play", "Play / Pause", QKeySequence("Space")}, {"split", "Split", QKeySequence("Ctrl+B")}, {"text", "Text", QKeySequence("Ctrl+T")},
            {"freeze", "Freeze", {}}, {"detach", "Detach audio", QKeySequence("Ctrl+Shift+S")}, {"delete", "Delete", QKeySequence(QKeySequence::Delete)},
            {"rippleDelete", "Ripple Delete", QKeySequence("Shift+Delete")}, {"undo", "Undo", QKeySequence(QKeySequence::Undo)},
            {"redo", "Redo", QKeySequence("Ctrl+Shift+Z")}, {"fit", "Fit", QKeySequence("Shift+Z")}, {"export", "Export", QKeySequence("Ctrl+E")},
            {"marker", "Marker", QKeySequence("M")}, {"snap", "Snap", QKeySequence("N")}, {"magnet", "Magnetic Main track", QKeySequence("P")},
            {"selectMode", "Select", QKeySequence("A")}, {"bladeMode", "Blade", QKeySequence("B")}, {"keys", "Keyboard shortcuts", QKeySequence("Ctrl+Alt+K")}};
        for (const A& a : acts) {
            auto* q = mw.findChild<QAction*>(a.id);
            CHECK(q && q->text() == a.text && q->shortcut() == a.ks);
            if (q && !a.ks.isEmpty()) CHECK(q->toolTip().contains(a.ks.toString(QKeySequence::NativeText)));
            if (q) CHECK(!q->icon().isNull());
        }
        // every command has an action with exactly the keymap's keys
        for (const KeyCmd& c : Keymap::commands()) {
            auto* q = mw.findChild<QAction*>(c.id);
            CHECK(q && q->shortcuts() == AppTestAccess::keys(mw).keys(c.id));
        }
        CHECK(mw.findChild<QAction*>("snap")->isChecked());
    }

    // left panel: tabs, filter, tiles
    {
        MainWindow mw(keysDir());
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

    // keys: real key presses reach the editing commands
    {
        const QString kd = keysDir();
        MainWindow mw(kd);
        mw.resize(1400, 860);
        mw.show();
        mw.activateWindow();
        CHECK(QTest::qWaitForWindowActive(&mw));
        Timeline& tl = AppTestAccess::tl(mw);
        TimelineView* tv = AppTestAccess::timeline(mw);
        tv->setFocus();
        auto press = [&](Qt::Key k, Qt::KeyboardModifiers m = {}) { QTest::keyClick(tv, k, m); };
        auto setup = [&] { tl = clips3(); tv->setSelected(-1); tv->clearRange(); AppTestAccess::seek(mw, 0); };
        auto undos = [&] { return AppTestAccess::undos(mw); };
        const double f = 1.0 / 30;

        // Q / W trim at the playhead; Main closes the gap (magnet on)
        setup();
        tv->setSelected(1);
        AppTestAccess::seek(mw, 3.0);
        size_t u = undos();
        press(Qt::Key_Q);
        CHECK(undos() == u + 1 && tl.clips.size() == 3);
        NEAR(tl.clips[1].start, 2.5); NEAR(tl.clips[1].length(), 2.0); NEAR(tl.clips[1].in, 0.5); NEAR(tl.clips[2].start, 4.5);
        press(Qt::Key_Z, Qt::ControlModifier);
        NEAR(tl.clips[1].in, 0.0); NEAR(tl.clips[2].start, 5.0);
        setup();                                                // nothing selected: the Main clip under the playhead
        AppTestAccess::seek(mw, 3.0);
        press(Qt::Key_Q);
        NEAR(tl.clips[1].in, 0.5); NEAR(tl.clips[1].start, 2.5);
        setup();
        AppTestAccess::seek(mw, 3.0);
        press(Qt::Key_W);
        NEAR(tl.clips[1].out, 0.5); NEAR(tl.clips[1].length(), 0.5); NEAR(tl.clips[2].start, 3.0);
        setup();                                                // playhead on no clip: nothing happens, no undo step
        AppTestAccess::seek(mw, 7.5);
        u = undos();
        press(Qt::Key_W);
        CHECK(undos() == u && tl.clips.size() == 3);

        // Ctrl+Shift+B: every unlocked track, one undo step
        setup();
        tl.clips.push_back(Clip::media(ClipKind::Video, tl.clips[0].path, 2.5, 1.0, 1));
        tl.clips.push_back(Clip::media(ClipKind::Video, tl.clips[0].path, 2.5, 1.5, 2));
        tl.tracks[2].locked = true;
        AppTestAccess::seek(mw, 2.0);
        u = undos();
        press(Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier);
        CHECK(tl.clips.size() == 7 && undos() == u + 1);        // Main clip and track 1 split, the locked track not
        press(Qt::Key_Z, Qt::ControlModifier);
        CHECK(tl.clips.size() == 5);

        // blade mode: B, click cuts at the mouse, Esc / A leave it
        setup();
        press(Qt::Key_B);
        CHECK(tv->blade());
        const int bx = 130, by = tv->rowY(0) + TimelineView::H / 2;
        u = undos();
        QTest::mouseClick(tv, Qt::LeftButton, {}, QPoint(bx, by));
        CHECK(tl.clips.size() == 4 && undos() == u + 1);
        NEAR(tl.clips[0].end(), tv->xToT(bx)); NEAR(tl.clips[3].start, tv->xToT(bx));
        press(Qt::Key_Escape);
        CHECK(!tv->blade());
        press(Qt::Key_B);
        press(Qt::Key_A);
        CHECK(!tv->blade());
        QTest::mouseClick(tv, Qt::LeftButton, {}, QPoint(tv->tToX(4.0), by));   // a plain click now selects, it does not cut
        CHECK(tl.clips.size() == 4);

        // Alt+arrows nudge by a frame; Main stays packed
        setup();
        tl.clips.push_back(Clip::media(ClipKind::Video, tl.clips[0].path, 2.5, 1.0, 1));
        tv->setSelected(3);
        press(Qt::Key_Right, Qt::AltModifier);
        NEAR(tl.clips[3].start, 1.0 + f);
        press(Qt::Key_Left, Qt::AltModifier); press(Qt::Key_Left, Qt::AltModifier);
        NEAR(tl.clips[3].start, 1.0 - f);
        tv->setSelected(1);
        u = undos();
        press(Qt::Key_Right, Qt::AltModifier);
        CHECK(undos() == u);

        // Ctrl+Up / Ctrl+Down move between tracks; wrong kind, no row and locked tracks refuse
        tv->setSelected(3);
        press(Qt::Key_Up, Qt::ControlModifier);
        CHECK(tl.clips[3].track == 2);
        u = undos();
        press(Qt::Key_Up, Qt::ControlModifier);
        CHECK(tl.clips[3].track == 2 && undos() == u);
        press(Qt::Key_Down, Qt::ControlModifier);
        CHECK(tl.clips[3].track == 1);
        tl.tracks[2].locked = true;
        press(Qt::Key_Up, Qt::ControlModifier);
        CHECK(tl.clips[3].track == 1);
        tl.tracks[2].locked = false;
        tl.clips.push_back(Clip::media(ClipKind::Audio, "a.wav", 2, 0, 3));
        tv->setSelected(4);
        press(Qt::Key_Up, Qt::ControlModifier);
        CHECK(tl.clips[4].track == 3);                          // Main is a video row
        press(Qt::Key_Down, Qt::ControlModifier);
        CHECK(tl.clips[4].track == 4);

        // [ ] select the neighbour on the same track; Alt+X, Ctrl+A, Shift+X
        setup();
        tv->setSelected(1);
        press(Qt::Key_BracketRight);
        CHECK(tv->selection() == std::vector<int>{2});
        press(Qt::Key_BracketRight);
        CHECK(tv->selection() == std::vector<int>{2});
        press(Qt::Key_BracketLeft); press(Qt::Key_BracketLeft);
        CHECK(tv->selection() == std::vector<int>{0});
        press(Qt::Key_A, Qt::ControlModifier);
        CHECK(tv->selection().size() == 3);
        press(Qt::Key_X, Qt::AltModifier);
        CHECK(tv->selection().empty());
        AppTestAccess::seek(mw, 3.0);
        press(Qt::Key_X, Qt::ShiftModifier);
        CHECK(tv->selection() == std::vector<int>{1});

        // I / O range, drawn on the ruler, offered by the export dialog
        setup();
        AppTestAccess::seek(mw, 1.0);
        press(Qt::Key_I);
        AppTestAccess::seek(mw, 3.0);
        press(Qt::Key_O);
        CHECK(tv->hasRange() && tv->range() == std::make_pair(1.0, 3.0));
        AppTestAccess::seek(mw, 0.5);
        press(Qt::Key_O);                                       // before the start: refused
        CHECK(tv->range() == std::make_pair(1.0, 3.0));
        const Timeline cut = cropToRange(tl, 1.0, 3.0);
        CHECK(cut.clips.size() == 2);
        NEAR(cut.duration(), 2.0); NEAR(cut.clips[0].start, 0); NEAR(cut.clips[0].in, 1.0); NEAR(cut.clips[1].start, 1.5);
        {
            ExportDialog d(tl, dataDir() + "/tmp/range.mp4", nullptr, tv->range());
            auto* box = d.findChild<QCheckBox*>("rangeOnly");
            CHECK(box && d.rangeOnly());
            box->setChecked(false);
            CHECK(!d.rangeOnly());
            CHECK(!ExportDialog(tl, "x.mp4").rangeOnly());
        }

        // P magnet and N snap, from the keys
        press(Qt::Key_P);
        CHECK(!tl.magnetMain && !mw.findChild<QAction*>("magnet")->isChecked());
        press(Qt::Key_P);
        CHECK(tl.magnetMain);
        press(Qt::Key_N);
        CHECK(!tv->snapping());
        press(Qt::Key_N);
        CHECK(tv->snapping());

        // clip tweaks: volume, rotate, reset, cut and paste
        setup();
        tv->setSelected(0);
        press(Qt::Key_Period, Qt::ControlModifier);
        NEAR(tl.clips[0].volume, std::pow(10, 0.1 / 20.0));
        press(Qt::Key_Comma, Qt::ControlModifier);
        NEAR(tl.clips[0].volume, 1.0);
        press(Qt::Key_R);
        press(Qt::Key_R);
        NEAR(tl.clips[0].tf.rotation, 180);
        press(Qt::Key_R);
        NEAR(tl.clips[0].tf.rotation, -90);
        tl.clips[0].tf.scale = 2;
        press(Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier);
        NEAR(tl.clips[0].tf.rotation, 0); NEAR(tl.clips[0].tf.scale, 1);
        tv->setSelected(1);
        press(Qt::Key_X, Qt::ControlModifier);
        CHECK(tl.clips.size() == 2);
        AppTestAccess::seek(mw, 0);
        press(Qt::Key_V, Qt::ControlModifier);
        CHECK(tl.clips.size() == 3);

        // Shift+Right = 5 frames; J steps backward in real time, again = 2x, K stops
        setup();
        AppTestAccess::seek(mw, 1.0);
        press(Qt::Key_Right, Qt::ShiftModifier);
        NEAR(AppTestAccess::head(mw), 1.0 + 5 * f);
        AppTestAccess::seek(mw, 3.0);
        press(Qt::Key_J);
        CHECK(AppTestAccess::rate(mw) == -1);
        QTest::qWait(250);
        CHECK(AppTestAccess::head(mw) < 2.95);
        press(Qt::Key_J);
        CHECK(AppTestAccess::rate(mw) == -2);
        press(Qt::Key_K);
        CHECK(AppTestAccess::rate(mw) == 0);
        const double stopped = AppTestAccess::head(mw);
        QTest::qWait(150);
        NEAR(AppTestAccess::head(mw), stopped);

        // `?` opens the cheat sheet, Esc closes it
        press(Qt::Key_Question, Qt::ShiftModifier);
        CHECK(mw.findChild<QWidget*>("cheatSheet"));
        press(Qt::Key_Escape);
        CHECK(!mw.findChild<QWidget*>("cheatSheet"));

        // rebinding: Split moves to Alt+G, the old key stops, the change is saved
        setup();
        tv->setSelected(1);
        AppTestAccess::seek(mw, 1.0);
        AppTestAccess::keys(mw).setKeys("split", {QKeySequence("Alt+Q")});
        CHECK(mw.findChild<QAction*>("split")->toolTip().contains("Alt+Q"));
        press(Qt::Key_B, Qt::ControlModifier);
        CHECK(tl.clips.size() == 3);
        press(Qt::Key_Q, Qt::AltModifier);
        CHECK(tl.clips.size() == 4);
        CHECK(Keymap(kd).keys("split") == QList<QKeySequence>{QKeySequence("Alt+Q")});
        AppTestAccess::keys(mw).reset("split");
        AppTestAccess::seek(mw, 2.0);
        press(Qt::Key_B, Qt::ControlModifier);
        CHECK(tl.clips.size() == 5);
    }

    // shortcut dialog and cheat sheet
    {
        const QString kd = keysDir();
        Keymap km(kd);
        KeysDialog d(&km);
        d.setAttribute(Qt::WA_DontShowOnScreen);
        d.show();
        auto chip = [&](const char* id, int slot) -> QPushButton* {
            for (auto* b : d.findChildren<QPushButton*>("chip"))
                if (b->property("cmd").toString() == id && b->property("slot").toInt() == slot) return b;
            return nullptr;
        };
        auto rebind = [&](const char* id, int slot, Qt::Key k, Qt::KeyboardModifiers m) {
            QPushButton* c = chip(id, slot);
            CHECK(c);
            if (!c) return;
            QTest::mouseClick(c, Qt::LeftButton);
            QTest::keyClick(c, k, m);
        };
        CHECK(chip("split", 0) && chip("split", 0)->text() == "Ctrl+B" && chip("split", 1)->text() == "+");
        rebind("split", 0, Qt::Key_Q, Qt::AltModifier);
        CHECK(km.keys("split") == QList<QKeySequence>{QKeySequence("Alt+Q")});
        rebind("split", 0, Qt::Key_Q, {});                       // taken by "Delete left of playhead"
        CHECK(km.keys("split") == QList<QKeySequence>{QKeySequence("Alt+Q")});
        auto* msg = d.findChild<QLabel*>("conflict");
        CHECK(msg && msg->text().contains("Delete left of playhead") && msg->text().contains("Replace?"));
        QTest::mouseClick(d.findChild<QPushButton*>("replace"), Qt::LeftButton);
        CHECK(km.keys("split") == QList<QKeySequence>{QKeySequence("Q")} && km.keys("trimLeft").isEmpty());
        rebind("play", 0, Qt::Key_Backspace, {});                // Backspace clears
        CHECK(km.keys("play").isEmpty());
        rebind("stepBack", 0, Qt::Key_Escape, {});               // Esc cancels
        CHECK(km.keys("stepBack") == QList<QKeySequence>{QKeySequence("Left")});
        rebind("freeze", 0, Qt::Key_Colon, Qt::ShiftModifier);   // a new key on a command that had none
        CHECK(km.keys("freeze") == QList<QKeySequence>{QKeySequence("Shift+:")});
        CHECK(Keymap(kd).keys("freeze") == QList<QKeySequence>{QKeySequence("Shift+:")});
        d.findChild<QLineEdit*>("search")->setText("blade");
        CHECK(d.findChildren<QWidget*>(QRegularExpression("^row:")).size() == 1);
        d.findChild<QLineEdit*>("search")->clear();
        QTest::mouseClick(d.findChild<QPushButton*>("resetAll"), Qt::LeftButton);
        CHECK(km.keys("split") == QList<QKeySequence>{QKeySequence("Ctrl+B")} && km.keys("play").size() == 1 && km.keys("freeze").isEmpty());
        km.setPreset(Keymap::kClassic);
        CHECK(chip("split", 0)->text() == "S");

        QWidget host;
        host.resize(1300, 800);
        host.show();
        CHECK(QTest::qWaitForWindowExposed(&host));
        toggleCheatSheet(&host, km);
        auto* sheet = host.findChild<QWidget*>("cheatSheet");
        CHECK(sheet && sheet->isVisible());
        QTest::qWait(250);
        CHECK(closeCheatSheet(&host) && !closeCheatSheet(&host));
    }

    // sound meter: up at once, down slowly, clip lamp until a click
    {
        AudioMeter m;
        m.feed(0.5f, 0.0f, 0.03);
        NEAR(m.level(0), -6.0206); NEAR(m.level(1), -60);
        m.feed(0, 0, 0.1);
        NEAR(m.level(0), -10.0206);
        CHECK(!m.clipped());
        m.feed(1, 0, 0.03);
        CHECK(m.clipped());
        m.grab();
        QTest::mouseClick(&m, Qt::LeftButton);
        CHECK(!m.clipped());
    }

    // scopes: where flat colours end up
    {
        const auto lit = [](const QImage& i, int x, int y) { const QRgb c = i.pixel(x, y); return std::max({qRed(c), qGreen(c), qBlue(c)}) > 90; };
        QImage grey(320, 180, QImage::Format_ARGB32_Premultiplied);
        grey.fill(QColor(128, 128, 128));
        const QSize s(256, 129);
        const QImage w = renderScope(grey, Scope::Waveform, s);
        CHECK(lit(w, 40, 63) && lit(w, 200, 63) && !lit(w, 40, 20) && !lit(w, 40, 110));
        const QImage v = renderScope(grey, Scope::Vectorscope, s);
        CHECK(lit(v, 128, 64) && !lit(v, 160, 40));
        QImage red(320, 180, QImage::Format_RGB32);
        red.fill(QColor(255, 0, 0));
        const QImage p = renderScope(red, Scope::Parade, s);
        CHECK(lit(p, 30, 0) && lit(p, 128, 128) && !lit(p, 128, 5));
        const QImage h = renderScope(grey, Scope::Histogram, s);
        CHECK(lit(h, 128, 100) && !lit(h, 60, 100));
        CHECK(renderScope(QImage(), Scope::Waveform, s).size() == s && renderScope(grey, Scope::Parade, {3, 3}).size() == QSize(3, 3));
    }

    // preferences: round trip, wrong values, the window
    {
        const QString d = dataDir() + "/tmp/prefs_test";
        QDir(d).removeRecursively();
        Prefs p = Prefs::load(d);
        CHECK(p.photoSeconds == 5 && p.proxies && p.stepFrames == 5);
        p.photoSeconds = 3; p.previewQuality = 1; p.scopes = true;
        CHECK(p.save(d) && Prefs::load(d).photoSeconds == 3 && Prefs::load(d).previewQuality == 1 && Prefs::load(d).scopes);
        QFile f(d + "/cache/prefs.json");
        CHECK(f.open(QIODevice::WriteOnly)); f.write(R"({"photoSeconds":-4,"stepFrames":"x","previewQuality":9,"proxies":3})"); f.close();
        p = Prefs::load(d);
        CHECK(p.photoSeconds == 0.1 && p.stepFrames == 5 && p.previewQuality == 2 && p.proxies);
        PrefsDialog dlg(Prefs{}, d + "/cache", [] { return 0; });
        dlg.findChild<QDoubleSpinBox*>("photoSeconds")->setValue(8);
        dlg.findChild<QCheckBox*>("proxies")->setChecked(false);
        CHECK(dlg.prefs().photoSeconds == 8 && !dlg.prefs().proxies && dlg.prefs().stepFrames == 5);
        QDir(d).removeRecursively();
    }

    // the picture: zoom keeps the point under the mouse, never moves off the picture, asks for more pixels up to the canvas
    {
        PreviewWidget p;
        p.resize(960, 540);
        p.grab();
        p.setCanvas({1920, 1080});
        int asked = 0;
        p.onResize = [&] { ++asked; };
        CHECK(p.renderSize() == QSize(960, 540) * p.devicePixelRatioF() && p.picture() == QRectF(0, 0, 960, 540));
        const auto spot = [&](QPointF w) { const QRectF r = p.picture(); return QPointF((w.x() - r.left()) / r.width(), (w.y() - r.top()) / r.height()); };
        const QPointF m(700, 200), was = spot(m);
        p.setZoom(2, m);
        CHECK(asked == 1 && QLineF(spot(m), was).length() < 1e-9 && p.renderSize() == QSize(1920, 1080));
        p.setZoom(5, m);
        CHECK(p.renderSize() == QSize(1920, 1080));         // never above the canvas
        QTest::mousePress(&p, Qt::LeftButton, {}, QPoint(100, 100));
        QTest::mouseMove(&p, QPoint(900, 500));
        QTest::mouseMove(&p, QPoint(5000, 5000));
        QTest::mouseRelease(&p, Qt::LeftButton, {}, QPoint(900, 500));
        CHECK(p.picture().left() <= 1e-9 && p.picture().top() <= 1e-9 && p.picture().right() >= 960 - 1e-9);
        p.setZoom(0.1);
        CHECK(p.zoom() == 1 && p.picture() == QRectF(0, 0, 960, 540));
        QWheelEvent wheel(QPointF(10, 10), QPointF(10, 10), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&p, &wheel);
        CHECK(p.zoom() > 1.1);
        p.setZoom(1);
        // a guide out of the left ruler, moved, and thrown away again
        bool on = false;
        p.onGuides = [&] { on = true; };
        p.setRulers(true);
        QTest::mousePress(&p, Qt::LeftButton, {}, QPoint(5, 300));
        QTest::mouseMove(&p, QPoint(480, 300));
        QTest::mouseRelease(&p, Qt::LeftButton, {}, QPoint(480, 300));
        CHECK(on && p.xLines.size() == 1 && std::abs(p.xLines[0] - 0.5) < 1e-9 && p.yLines.empty());
        p.setImage(QImage(960, 540, QImage::Format_RGB32));
        CHECK(!p.grab().isNull());
        QTest::mousePress(&p, Qt::LeftButton, {}, QPoint(481, 100));
        QTest::mouseMove(&p, QPoint(4, 100));
        QTest::mouseRelease(&p, Qt::LeftButton, {}, QPoint(4, 100));
        CHECK(p.xLines.empty());
    }

    // keyframe panel: add, drag, remove; one undo step each
    {
        Timeline t;
        t.clips = {Clip::media(ClipKind::Video, "a.mp4", 10, 2, 0)};
        KeyPanel k(&t);
        k.resize(1152, 132);                                // 1000 px of curve = 10 s
        int commits = 0;
        k.commit = [&](Timeline) { ++commits; };
        double sought = -1;
        k.seek = [&](double s) { sought = s; };
        k.showClip(0);
        CHECK(!k.grab().isNull());
        QTest::mouseDClick(&k, Qt::LeftButton, {}, QPoint(140 + 200, 60));
        QTest::mouseDClick(&k, Qt::LeftButton, {}, QPoint(140 + 700, 60));
        CHECK(commits == 2 && t.clips[0].keys.size() == 2);
        NEAR(t.clips[0].keys[0].t, 2); NEAR(t.clips[0].keys[1].t, 7); NEAR(t.clips[0].keys[1].tf.scale, 1);
        const QPoint a = k.at(t.clips[0].keys[1]).toPoint();
        QTest::mousePress(&k, Qt::LeftButton, {}, a);
        QTest::mouseMove(&k, a + QPoint(100, -20));
        CHECK(commits == 2);
        QTest::mouseMove(&k, QPoint(150, a.y() - 20));       // not past the other one
        CHECK(t.clips[0].keys[1].t > 2 && t.clips[0].keys[1].tf.scale > 1.02);
        QTest::mouseRelease(&k, Qt::LeftButton, {}, QPoint(150, a.y() - 20));
        CHECK(commits == 3);
        k.grab();
        QTest::mouseDClick(&k, Qt::LeftButton, {}, k.at(t.clips[0].keys[0]).toPoint());
        CHECK(commits == 4 && t.clips[0].keys.size() == 1);
        QTest::mouseClick(&k, Qt::LeftButton, {}, QPoint(140 + 900, 100));
        NEAR(sought, 11);
        Keyframe late; late.t = 30;                          // beyond the end of the clip (after a trim)
        t.clips[0].keys.push_back(late);
        const QPoint b = k.at(t.clips[0].keys[0]).toPoint();
        QTest::mousePress(&k, Qt::LeftButton, {}, b);
        QTest::mouseMove(&k, QPoint(1150, b.y()));
        QTest::mouseRelease(&k, Qt::LeftButton, {}, QPoint(1150, b.y()));
        CHECK(t.clips[0].keys[0].t <= 10 && commits == 5);
        commits = 4;
        t.tracks[0].locked = true;
        QTest::mouseDClick(&k, Qt::LeftButton, {}, QPoint(140 + 500, 60));
        CHECK(commits == 4 && !k.grab().isNull());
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
