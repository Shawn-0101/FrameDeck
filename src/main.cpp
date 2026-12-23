#include "audio.h"
#include "dialogs.h"
#include "library.h"
#include "media.h"
#include "mediapanel.h"
#include "model.h"
#include "playback.h"
#include "preview.h"
#include "keypanel.h"
#include "inspector.h"
#include "keymap.h"
#include "keysdialog.h"
#include "meters.h"
#include "prefs.h"
#include "project.h"
#include "startscreen.h"
#include "subtitles.h"
#include "compositor.h"
#include "theme.h"
#include "timeline.h"
#include <QtWidgets>
#include <algorithm>
#include <cmath>
#include <deque>
#define NOMINMAX
#include <windows.h>
#include <timeapi.h>

// 1 ms Windows timer resolution while playback runs; the default 15.6 ms cannot tick twice per 60 fps frame.
struct FineTimer {
    bool on = false;
    void set(bool v) {
        if (v == on) return;
        on = v;
        if (v) timeBeginPeriod(1); else timeEndPeriod(1);
    }
    ~FineTimer() { set(false); }
};

// Video, image and audio files among the given paths; folders are searched recursively.
static QStringList collectMedia(const QStringList& paths) {
    QStringList out;
    for (const QString& p : paths) {
        QFileInfo fi(p);
        if (fi.isDir()) {
            QStringList found;
            QDirIterator it(p, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) if (QString f = it.next(); mediaKindOf(f)) found << f;
            found.sort(Qt::CaseInsensitive);
            out << found;
        } else if (mediaKindOf(fi.fileName())) {
            out << fi.absoluteFilePath();
        }
    }
    return out;
}

static const QString kProjectFilter = "FrameDeck project (*.fdproj)";

class MainWindow : public QMainWindow {
public:
    explicit MainWindow(const QString& keysDir = dataDir()) : keys(keysDir), settingsDir(keysDir), prefs(Prefs::load(keysDir)) {   // keys.json and prefs.json live in <keysDir>/cache
        Clip::photoLength = prefs.photoSeconds;
        lib.setMakeProxies(prefs.proxies);
        resize(1400, 860);
        setAcceptDrops(true);

        preview = new PreviewWidget;
        preview->setMinimumSize(480, 270);
        preview->onResize = [this] { if (!playing) requestFrame(true); };   // re-decode at the new size
        fullView = new PreviewWidget;                                        // F11: same frames, whole screen
        fullView->setWindowFlag(Qt::Window);
        fullView->onResize = preview->onResize;

        preview->onGuides = [this] { guidesAct->setChecked(true); };
        fullView->onGuides = preview->onGuides;

        panel = new MediaPanel(&lib);
        bin = panel->bin;

        timeline = new TimelineView(&tl, &lib);
        timeline->commit = [this](Timeline b) { commit(std::move(b)); };

        inspector = new Inspector(&tl);
        inspector->commit = [this](Timeline b) { commit(std::move(b)); };
        connect(inspector, &Inspector::changed, this, [this] { requestFrame(true); timeline->update(); });
        connect(timeline, &TimelineView::selectionChanged, inspector, &Inspector::showClip);
        keyPanel = new KeyPanel(&tl);
        keyPanel->hide();
        keyPanel->commit = [this](Timeline b) { commit(std::move(b)); };
        keyPanel->changed = [this] { inspector->showClip(timeline->selected()); requestFrame(true); timeline->update(); };
        keyPanel->seek = [this](double t) { seekTo(t); };
        connect(timeline, &TimelineView::selectionChanged, this, [this](int i) { keyPanel->showClip(i); });
        connect(inspector, &Inspector::changed, this, [this] { keyPanel->update(); });
        connect(timeline, &TimelineView::hovered, this, [this](double t) {
            axisTime = t;
            if (!playing) sendFrame(t < 0);                          // while hovering the nearest quick frame, then the exact one of the playhead
        });
        connect(inspector, &Inspector::seekRequested, this, [this](double t) { seekTo(t); });

        timeLabel = new QLabel("00:00.00 / 00:00.00");
        timeLabel->setObjectName("timecode");
        QFont tf = timeLabel->font();
        tf.setPointSize(10);
        tf.setFeature(QFont::Tag("tnum"), 1);          // tabular digits: the timecode does not jitter
        timeLabel->setFont(tf);
        perfLabel = new QLabel;
        perfLabel->setObjectName("perf");
        proxyBox = new QWidget;
        auto* pl = new QHBoxLayout(proxyBox);
        pl->setContentsMargins(0, 0, 0, 0);
        proxyBar = new QProgressBar;
        proxyBar->setObjectName("proxyBar");
        proxyBar->setRange(0, 1000);
        proxyBar->setTextVisible(false);
        proxyBar->setFixedWidth(140);
        proxyText = new QLabel;
        pl->addWidget(proxyBar);
        pl->addWidget(proxyText);
        proxyBox->setToolTip("Large clips are converted to small preview copies so editing stays smooth. "
                             "Export always uses the originals.");
        proxyBox->hide();
        statusBar()->addWidget(proxyBox);
        statusBar()->addPermanentWidget(perfLabel);

        // Every command is a QAction named like its Keymap id; applyKeys() gives it the current keys (and again after a rebind).
        // A focused text field still gets its own keys first.
        auto act = [&](const char* id, const QString& name, const char* icon, std::function<void()> fn = {}) {
            QAction* a = new QAction(name, this);
            a->setObjectName(id);
            if (icon) a->setIcon(theme::icon(icon));
            a->setShortcutContext(Qt::ApplicationShortcut);
            tipBase[id] = name;
            if (fn) connect(a, &QAction::triggered, this, [fn] { fn(); });
            addAction(a);
            return a;
        };
        const auto seekFrames = [this](int n) { seekTo((std::round(playhead * tl.fps) + n) / tl.fps); };

        // file
        QAction* aNew = act("new", "New", "new", [this] { newProject(); });
        QAction* aOpen = act("open", "Open", "open", [this] { openProject(); });
        QAction* aSave = act("save", "Save", "save", [this] { saveProject(); });
        QAction* aSaveAs = act("saveAs", "Save As", "save", [this] { saveProjectAs(); });
        tipBase["save"] = "Save  -  right-click for Save As";
        QAction* aImport = act("import", "Import", "import", [this] {
            importFiles(QFileDialog::getOpenFileNames(this, "Import media", {}, mediaFilter()));
        });
        QAction* aExport = act("export", "Export", "export", [this] { exportVideo(); });
        QAction* aStill = act("still", "Save this frame as a picture...", nullptr, [this] { saveStill(); });
        QAction* aImportSrt = act("importSrt", "Import subtitles (SRT)...", nullptr, [this] { importSubtitles(); });
        QAction* aExportSrt = act("exportSrt", "Export subtitles (SRT)...", nullptr, [this] { exportSubtitles(); });
        QAction* aRelink = act("relink", "Find moved files...", nullptr, [this] { relinkFiles(); });
        act("quit", "Quit", nullptr, [this] { close(); });

        // playback
        playAct = act("play", "Play / Pause", "play", [this] { togglePlay(); });
        act("stepBack", "Back 1 frame", nullptr, [this] { seekTo((std::ceil(playhead * tl.fps - 1e-6) - 1) / tl.fps); });
        act("stepFwd", "Forward 1 frame", nullptr, [this] { seekTo((std::floor(playhead * tl.fps + 1e-6) + 1) / tl.fps); });
        act("back5", "Back 5 frames", nullptr, [=] { seekFrames(-prefs.stepFrames); });
        act("fwd5", "Forward 5 frames", nullptr, [=] { seekFrames(prefs.stepFrames); });
        act("back1s", "Back 1 second", nullptr, [=] { seekFrames(-int(std::lround(tl.fps))); });
        act("fwd1s", "Forward 1 second", nullptr, [=] { seekFrames(int(std::lround(tl.fps))); });
        act("prevCut", "Previous cut", nullptr, [this] { seekTo(prevCut(tl, playhead)); });
        act("nextCut", "Next cut", nullptr, [this] { seekTo(nextCut(tl, playhead)); });
        act("toStart", "Go to start", nullptr, [this] { seekTo(0); });
        act("toEnd", "Go to end", nullptr, [this] { seekTo(tl.duration()); });
        act("shuttleBack", "Play backward", nullptr, [this] { setShuttle(shuttleRate < 0 ? std::max(-8.0, shuttleRate * 2) : -1); });
        act("shuttleStop", "Stop", nullptr, [this] { setShuttle(0); });
        act("shuttleFwd", "Play forward", nullptr, [this] { setShuttle(shuttleRate > 0 ? std::min(8.0, shuttleRate * 2) : playing && shuttleRate == 0 ? 2 : 1); });

        // edit
        QAction* aSplit = act("split", "Split", "split", [this] { splitAtPlayhead(); });
        act("splitAll", "Split all tracks", nullptr, [this] { cut(timeline->splitAllAtPlayhead(), "Nothing to split at the playhead"); });
        act("trimLeft", "Delete left", nullptr, [this] { cut(timeline->trimToPlayhead(true), "Put the playhead inside a clip first"); });
        act("trimRight", "Delete right", nullptr, [this] { cut(timeline->trimToPlayhead(false), "Put the playhead inside a clip first"); });
        QAction* aDelete = act("delete", "Delete", "delete", [this] { timeline->deleteSelected(); });
        QAction* aRipple = act("rippleDelete", "Ripple Delete", "ripple", [this] { timeline->rippleDeleteSelected(); });
        QAction* aUndo = act("undo", "Undo", "undo", [this] { restore(undo, redo); });
        QAction* aRedo = act("redo", "Redo", "redo", [this] { restore(redo, undo); });
        act("cut", "Cut", nullptr, [this] { timeline->cutSelected(); });
        act("copy", "Copy", nullptr, [this] { timeline->copySelected(); });
        act("paste", "Paste", nullptr, [this] { timeline->paste(); });
        QAction* aCopyAttr = act("copyAttr", "Copy attributes", nullptr, [this] { need(timeline->copyAttributes(), "Select a clip first"); });
        QAction* aPasteAttr = act("pasteAttr", "Paste attributes", nullptr, [this] { pasteAttributes(); });
        act("duplicate", "Duplicate", nullptr, [this] { timeline->duplicateSelected(); });
        QAction* aText = act("text", "Text", "text", [this] { addTextAtPlayhead(); });
        QAction* aFreeze = act("freeze", "Freeze", "freeze", [this] { freezeAtPlayhead(); });
        QAction* aDetach = act("detach", "Detach audio", "detach", [this] { detachSelected(); });

        // selection and tools
        act("selectAll", "Select all", nullptr, [this] { timeline->selectAll(); });
        act("deselect", "Deselect all", nullptr, [this] { timeline->deselect(); });
        act("selPrev", "Select left", nullptr, [this] { timeline->selectNeighbor(-1); });
        act("selNext", "Select right", nullptr, [this] { timeline->selectNeighbor(1); });
        act("selUnder", "Select under playhead", nullptr, [this] { timeline->selectUnderPlayhead(); });
        QAction* aSelect = act("selectMode", "Select", "select");
        QAction* aBlade = act("bladeMode", "Blade", "blade");
        tipBase["bladeMode"] = "Split mode: click a clip to cut it there";
        auto* tools_ = new QActionGroup(this);
        for (QAction* a : {aSelect, aBlade}) { a->setCheckable(true); tools_->addAction(a); }
        aSelect->setChecked(true);
        connect(aBlade, &QAction::toggled, this, [this](bool on) { timeline->setBlade(on); });
        act("cancel", "Cancel", nullptr, [this, aSelect] {
            if (closeCheatSheet(this)) return;
            if (fullView->isVisible()) setFullPreview(false); else aSelect->setChecked(true);
        });

        // clip
        QAction* aSlowZoom = act("slowZoom", "Slow zoom (in / out / none)", nullptr,
                                 [this] { need(timeline->slowZoom(), "Select a video or photo without keyframes of its own"); });
        QAction* aToggle = act("toggleClip", "Clip on / off", nullptr, [this] { need(timeline->toggleSelected(), "Select a clip first"); });
        QAction* aGroup = act("group", "Group", nullptr, [this] { need(timeline->groupSelected(), "Select two or more clips that are not one group yet"); });
        tipBase["group"] = "Group: link the selected clips, for example a video and its audio, so they move together";
        QAction* aUngroup = act("ungroup", "Ungroup", nullptr, [this] { need(timeline->ungroupSelected(), "Select a grouped clip first"); });
        QAction* aCompound = act("compound", "Create compound clip", nullptr, [this] { need(timeline->compoundSelected(), "Select at least one video, photo or text clip"); });
        QAction* aBreak = act("breakCompound", "Undo compound clip", nullptr,
                              [this] { need(timeline->breakSelected(), "Select a compound clip with normal speed"); });
        QAction* aAdjust = act("adjustLayer", "Add adjustment layer", nullptr, [this] { timeline->addAdjustment(); });
        connect(timeline, &TimelineView::compoundOpened, this, [this](int i) { enterCompound(i); });
        connect(timeline, &TimelineView::clipMenuRequested, this, [=](QPoint pos) {
            auto* m = new QMenu(this);
            m->setAttribute(Qt::WA_DeleteOnClose);
            const int at = timeline->selected();
            const Clip& c = tl.clips[at];
            if (c.nested) m->addAction("Open compound clip", this, [this, at] { enterCompound(at); });
            m->addActions({aToggle, aGroup, aUngroup, aCompound, aBreak, aDetach, aSlowZoom, aCopyAttr, aPasteAttr});
            aBreak->setEnabled(c.nested != nullptr);
            aGroup->setEnabled(timeline->canGroup());
            aUngroup->setEnabled(timeline->canUngroup());
            aDetach->setEnabled(c.kind == ClipKind::Video && !c.still);
            aPasteAttr->setEnabled(timeline->pastableAttributes());
            connect(m, &QMenu::aboutToHide, this, [=] { for (QAction* a : {aGroup, aUngroup, aBreak, aDetach, aPasteAttr}) a->setEnabled(true); });   // the shortcuts explain what is missing
            m->popup(pos);
        });
        act("nudgeBack", "Nudge back", nullptr, [this] { need(timeline->nudgeSelected(-1), "Cannot nudge: select a clip with room (Main clips stay packed while the magnet is on)"); });
        act("nudgeFwd", "Nudge forward", nullptr, [this] { need(timeline->nudgeSelected(1), "Cannot nudge: select a clip with room (Main clips stay packed while the magnet is on)"); });
        act("trackUp", "Track up", nullptr, [this] { need(timeline->moveSelectedTracks(1), "Cannot move up: no track of that kind, locked, or the space is taken"); });
        act("trackDown", "Track down", nullptr, [this] { need(timeline->moveSelectedTracks(-1), "Cannot move down: no track of that kind, locked, or the space is taken"); });
        act("volUp", "Volume up", nullptr, [this] { need(timeline->volumeStep(0.1), "Select a clip with sound that is below the volume limit"); });
        act("volDown", "Volume down", nullptr, [this] { need(timeline->volumeStep(-0.1), "Select a clip with sound that is not already silent"); });
        act("rotate", "Rotate", nullptr, [this] { need(timeline->rotateSelected(), "Select a video, image or text clip"); });
        act("resetTransform", "Reset transform", nullptr, [this] { need(timeline->resetTransform(), "Nothing to reset: select a clip that was moved, scaled or rotated"); });
        act("speed", "Speed", nullptr, [this] {
            QWidget* s = inspector->openSection("Speed");
            need(s, "Select a video or audio clip first");
            if (auto* sp = s ? s->findChild<QDoubleSpinBox*>("speedSpin") : nullptr) { sp->setFocus(); sp->selectAll(); }
        });
        act("curveSpeed", "Speed curve", nullptr, [this] {
            QWidget* s = inspector->openSection("Speed");
            need(s, "Select a video, audio or compound clip first");
            if (auto* b = s ? s->findChild<QComboBox*>("curvePreset") : nullptr) { b->setFocus(); b->showPopup(); }
        });
        act("keyframe", "Keyframe", nullptr, [this] { need(inspector->toggleKeyframe(), "Select a clip on an unlocked track and put the playhead on it"); });
        act("prevKey", "Previous keyframe", nullptr, [this] { need(inspector->jumpKey(-1), "No earlier keyframe"); });
        act("nextKey", "Next keyframe", nullptr, [this] { need(inspector->jumpKey(1), "No later keyframe"); });

        // timeline view
        QAction* aFit = act("fit", "Fit", "fit", [this] { timeline->zoomToFit(); });
        QAction* aSnap = act("snap", "Snap", "snap");
        aSnap->setCheckable(true);
        aSnap->setChecked(true);
        tipBase["snap"] = "Snap clips to cuts, markers and the playhead";
        connect(aSnap, &QAction::toggled, this, [this](bool on) { timeline->setSnap(on); });
        magnetAct = act("magnet", "Magnetic Main track", "magnet");
        magnetAct->setCheckable(true);
        magnetAct->setChecked(tl.magnetMain);
        tipBase["magnet"] = "Main track clips stay packed with no gaps: delete, move and trim close them";
        connect(magnetAct, &QAction::toggled, this, [this](bool on) { timeline->setMagnet(on); });
        linkAct = act("linkage", "Linkage", "link");
        linkAct->setCheckable(true);
        linkAct->setChecked(tl.linkMain);
        tipBase["linkage"] = "Linkage: titles, overlays and short sounds move with the Main clip they are on";
        connect(linkAct, &QAction::toggled, this, [this](bool on) { tl.linkMain = on; });
        QAction* aZoomIn = act("zoomIn", "Zoom in", "zoom-in", [this] { timeline->zoomIn(); });
        QAction* aZoomOut = act("zoomOut", "Zoom out", "zoom-out", [this] { timeline->zoomOut(); });

        // markers and range
        QAction* aMarker = act("marker", "Marker", "marker", [this] { timeline->addMarker(); });
        act("markerColor", "Marker with a new colour", nullptr, [this] { timeline->addMarker(true); });
        act("nextMarker", "Next marker", nullptr, [this] { jumpMarker(1); });
        act("prevMarker", "Previous marker", nullptr, [this] { jumpMarker(-1); });
        act("setIn", "Range start", nullptr, [this] { need(timeline->setRangeIn(playhead), "The range start must be before its end"); });
        act("setOut", "Range end", nullptr, [this] { need(timeline->setRangeOut(playhead), "The range end must be after its start"); });
        act("clearRange", "Clear range", nullptr, [this] { timeline->clearRange(); });

        // view
        QAction* aFull = act("fullscreen", "Fullscreen preview", "fullscreen", [this] { setFullPreview(!fullView->isVisible()); });
        QAction* aKeys = act("keys", "Keyboard shortcuts", "keyboard", [this] { KeysDialog(&keys, this).exec(); });
        const auto zoomBy = [this](double k) { view()->setZoom(view()->zoom() * k); };
        act("playerZoomIn", "Zoom in on the picture", nullptr, [=] { zoomBy(1.25); });
        act("playerZoomOut", "Zoom out of the picture", nullptr, [=] { zoomBy(0.8); });
        act("playerFit", "Fit the picture", nullptr, [this] { view()->setZoom(1); });
        QAction* aRulers = act("rulers", "Rulers", nullptr);
        guidesAct = act("guides", "Guides", nullptr);
        QAction* aAxis = act("previewAxis", "Preview under the mouse", "eye");
        QAction* aKeyPanel = act("keyPanel", "Keyframe panel", nullptr);
        for (QAction* a : {aRulers, guidesAct, aAxis, aKeyPanel}) a->setCheckable(true);
        connect(aRulers, &QAction::toggled, this, [this](bool on) { preview->setRulers(on); fullView->setRulers(on); });
        connect(guidesAct, &QAction::toggled, this, [this](bool on) { preview->setGuides(on); fullView->setGuides(on); });
        connect(aAxis, &QAction::toggled, this, [this](bool on) { timeline->setPreviewAxis(on); });
        tipBase["previewAxis"] = "Move the mouse over the timeline to see the picture there; the playhead stays";
        connect(aKeyPanel, &QAction::toggled, this, [this](bool on) { keyPanel->showClip(timeline->selected()); keyPanel->setVisible(on); });
        scopesAct = act("scopes", "Colour scopes", nullptr);
        meterAct = act("meter", "Sound meter", nullptr);
        for (QAction* a : {scopesAct, meterAct}) a->setCheckable(true);
        scopes = new ScopeView;
        meter = new AudioMeter;
        meter->source = [this] { return audio.takePeaks(); };
        const auto panelSwitch = [this](QAction* a, QWidget* w, bool Prefs::*m) {
            a->setChecked(prefs.*m);
            w->setVisible(prefs.*m);
            connect(a, &QAction::toggled, this, [this, w, m](bool on) {
                w->setVisible(on);
                if (prefs.*m != on) { prefs.*m = on; prefs.save(settingsDir); }
            });
        };
        QAction* aPrefs = act("prefs", "Preferences...", nullptr, [this] { showPrefs(); });
        act("cheat", "Show keyboard shortcuts", nullptr, [this] { toggleCheatSheet(this, keys); });
        applyKeys();
        connect(&keys, &Keymap::changed, this, [this] { applyKeys(); });


        // ---- layout ----
        auto button = [&](QAction* a, bool withText) {
            auto* b = new QToolButton;
            b->setDefaultAction(a);
            b->setToolButtonStyle(withText ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
            b->setIconSize({18, 18});
            b->setFocusPolicy(Qt::NoFocus);              // Space and the arrow keys stay with the shortcuts
            return b;
        };
        auto bar = [&](const char* name, int margin) {
            auto* w = new QWidget;
            w->setObjectName(name);
            w->setAttribute(Qt::WA_StyledBackground);
            auto* h = new QHBoxLayout(w);
            h->setContentsMargins(margin, 4, margin, 4);
            h->setSpacing(4);
            return h;
        };
        auto sep = [&](QHBoxLayout* h) {
            auto* f = new QFrame;
            f->setObjectName("sep");
            f->setFixedHeight(18);
            h->addSpacing(4); h->addWidget(f); h->addSpacing(4);
        };

        QHBoxLayout* topRow = bar("topBar", 8);
        titleLabel = new QLabel;
        titleLabel->setObjectName("title");
        for (QAction* a : {aNew, aOpen, aSave, aImport}) topRow->addWidget(button(a, true));
        auto* saveBtn = qobject_cast<QToolButton*>(topRow->itemAt(2)->widget());
        saveBtn->addAction(aSaveAs);
        saveBtn->setContextMenuPolicy(Qt::ActionsContextMenu);
        topRow->addStretch();
        topRow->addWidget(titleLabel);
        topRow->addStretch();
        topRow->addWidget(button(aKeys, false));
        auto* more = new QToolButton;
        more->setObjectName("more");
        more->setIcon(theme::icon("menu"));
        more->setIconSize({18, 18});
        more->setToolTip("More commands");
        more->setFocusPolicy(Qt::NoFocus);
        more->setPopupMode(QToolButton::InstantPopup);
        auto* moreMenu = new QMenu(more);
        moreMenu->addActions({aAdjust, aCompound});
        moreMenu->addSeparator();
        moreMenu->addActions({aImportSrt, aExportSrt, aStill, aRelink});
        moreMenu->addSeparator();
        moreMenu->addActions({aRulers, guidesAct, aKeyPanel, scopesAct, meterAct, aPrefs});
        more->setMenu(moreMenu);
        topRow->addWidget(more);
        QToolButton* exportBtn = button(aExport, true);
        exportBtn->setProperty("primary", true);
        topRow->addWidget(exportBtn);

        auto* q = previewBox = new QComboBox;          // preview only; export is always full quality
        q->addItems({"Preview: Full", "Preview: Half", "Preview: Quarter"});
        q->setFocusPolicy(Qt::NoFocus);
        q->setToolTip("Lower preview quality = smoother playback with many layers. Export is not affected.");
        connect(q, &QComboBox::currentIndexChanged, this, [this](int i) { quality = 1.0 / (1 << i); requestFrame(true); });
        q->setCurrentIndex(prefs.previewQuality);
        auto* pv = new QWidget;
        auto* pvl = new QVBoxLayout(pv);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(8);
        auto* picture = new QHBoxLayout;
        picture->setSpacing(8);
        picture->addWidget(preview, 1);
        picture->addWidget(scopes, 0, Qt::AlignTop);
        picture->addWidget(meter);
        panelSwitch(scopesAct, scopes, &Prefs::scopes);
        panelSwitch(meterAct, meter, &Prefs::meter);
        pvl->addLayout(picture, 1);
        auto* ctl = new QHBoxLayout;
        ctl->setSpacing(12);
        auto* playBtn = button(playAct, false);
        playBtn->setIconSize({22, 22});
        ctl->addStretch();
        ctl->addWidget(playBtn);
        ctl->addWidget(timeLabel);
        ctl->addSpacing(8);
        ctl->addWidget(q);
        ctl->addWidget(button(aFull, false));
        ctl->addStretch();
        pvl->addLayout(ctl);

        auto* top = new QSplitter;
        top->setHandleWidth(8);
        top->addWidget(panel);
        top->addWidget(pv);
        top->addWidget(inspector);
        top->setStretchFactor(1, 2);
        top->setStretchFactor(2, 0);

        QHBoxLayout* tools = bar("toolRow", 8);
        backBtn = new QPushButton("Back to the main timeline");
        backBtn->setObjectName("back");
        backBtn->setFocusPolicy(Qt::NoFocus);
        backBtn->hide();
        connect(backBtn, &QPushButton::clicked, this, [this] { leaveCompound(); });
        tools->addWidget(backBtn);
        for (QAction* a : {aUndo, aRedo}) tools->addWidget(button(a, false));
        sep(tools);
        for (QAction* a : {aSelect, aBlade}) tools->addWidget(button(a, false));
        sep(tools);
        for (QAction* a : {aSplit, aDelete, aRipple, aFreeze, aDetach, aText, aMarker}) tools->addWidget(button(a, false));
        sep(tools);
        tools->addWidget(button(aSnap, false));
        tools->addWidget(button(magnetAct, false));
        tools->addWidget(button(linkAct, false));
        tools->addWidget(button(aAxis, false));
        tools->addStretch();
        zoomSlider = new QSlider(Qt::Horizontal);
        // Log scale over the timeline's zoom range; the timeline owns the value and reports every change.
        zoomSlider->setRange(0, 1000);
        zoomSlider->setFixedWidth(120);
        zoomSlider->setFocusPolicy(Qt::NoFocus);
        zoomSlider->setToolTip("Timeline zoom");
        const double span = std::log(TimelineView::kMaxZoom / TimelineView::kMinZoom);
        connect(zoomSlider, &QSlider::valueChanged, this, [this, span](int v) {
            timeline->setZoom(TimelineView::kMinZoom * std::exp(span * v / 1000.0));
        });
        connect(timeline, &TimelineView::zoomChanged, this, [this, span](double pps) {
            QSignalBlocker b(zoomSlider);
            zoomSlider->setValue(int(std::lround(1000 * std::log(pps / TimelineView::kMinZoom) / span)));
        });
        zoomSlider->setValue(int(std::lround(1000 * std::log(timeline->zoom() / TimelineView::kMinZoom) / span)));
        tools->addWidget(button(aZoomOut, false));
        tools->addWidget(zoomSlider);
        tools->addWidget(button(aZoomIn, false));
        tools->addWidget(button(aFit, false));
        auto* tlBox = new QWidget;
        auto* tlv = new QVBoxLayout(tlBox);
        tlv->setContentsMargins(0, 0, 0, 0);
        tlv->setSpacing(8);
        tlv->addWidget(tools->parentWidget());
        tlv->addWidget(timeline, 1);
        tlv->addWidget(keyPanel);

        auto* split = new QSplitter(Qt::Vertical);
        split->setHandleWidth(8);
        split->addWidget(top);
        split->addWidget(tlBox);
        split->setStretchFactor(0, 1);
        split->setStretchFactor(1, 0);
        split->setSizes({500, tlBox->sizeHint().height()});   // the timeline starts as high as its tracks need
        auto* central = new QWidget;
        auto* cl = new QVBoxLayout(central);
        cl->setContentsMargins(8, 8, 8, 0);
        cl->setSpacing(8);
        cl->addWidget(topRow->parentWidget());
        cl->addWidget(split, 1);
        editorPage = central;
        stack = new QStackedWidget;
        stack->addWidget(central);
        start = new StartScreen(dataDir());
        stack->addWidget(start);
        setCentralWidget(stack);
        connect(start, &StartScreen::newRequested, this, [this] { newProject(); });
        connect(start, &StartScreen::openRequested, this, [this] { openProject(); });
        connect(start, &StartScreen::recentRequested, this, [this](const QString& p) { loadInto(p); });
        connect(start, &StartScreen::mediaDropped, this, [this](const QStringList& p) { startWith(p); });
        connect(panel, &MediaPanel::importRequested, aImport, &QAction::trigger);
        connect(panel, &MediaPanel::activated, this, [this](const QString& type, int id) { usePreset(type, id, -1, playhead); });
        connect(timeline, &TimelineView::presetDropped, this, [this](const QString& type, int id, int clip, double t) {
            usePreset(type, id, clip, t, true);
        });

        connect(&lib, &MediaLibrary::mediaReady, this, [this](int i) {
            const Media& m = lib.at(i);
            items[i]->setIcon(MediaPanel::binIcon(m));
            if (!m.ready) warnOnce("read:" + m.path, "Could not read " + QFileInfo(m.path).fileName());
            const char* kind = m.kind == ClipKind::Image ? "Image" : m.kind == ClipKind::Audio ? "Audio" : "Video";
            items[i]->setToolTip(!m.ready ? m.path + "\n(could not read this file)"
                                 : m.kind == ClipKind::Image ? QString("%1\n%2").arg(m.path, kind)
                                 : QString("%1\n%2 · %3 s").arg(m.path, kind).arg(m.dur, 0, 'f', 2));
            timeline->update();
            drainAppendQueue();
        });
        connect(timeline, &TimelineView::filesDropped, this, [this](const QStringList& paths) { startWith(paths); });
        connect(&lib, &MediaLibrary::waveReady, this, [this](int i) {
            items[i]->setIcon(MediaPanel::binIcon(lib.at(i)));
            timeline->update();
        });
        connect(&lib, &MediaLibrary::proxyProgress, this, [this](int i) { showProxy(i); });
        connect(&lib, &MediaLibrary::reverseProgress, this, [this] {
            visitClips(tl, [this](const Clip& c) {
                if (lib.reverseState(c) == ReverseState::Failed) warnOnce("reverse:" + c.reverseKey(), "Could not reverse " + QFileInfo(c.path).fileName());
            });
            showProxy(-1);
            timeline->update();                      // the "Reversing…" badges
        });
        connect(&lib, &MediaLibrary::proxyReady, this, [this] { requestFrame(true); });   // requestFrame updates the path map
        connect(&lib, &MediaLibrary::reverseReady, this, [this] { requestFrame(true); timeline->update(); });   // the "Reversing…" badge
        connect(bin, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
            appendToMain(it->data(Qt::UserRole).toInt());
        });
        connect(timeline, &TimelineView::seekRequested, this, [this](double t, bool exact) {
            halt();
            playhead = t;
            inspector->setPlayhead(t); keyPanel->setPlayhead(t);
            requestFrame(exact);
        });
        connect(timeline, &TimelineView::edited, this, [this] { inspector->showClip(timeline->selected()); keyPanel->showClip(timeline->selected()); requestFrame(true); });
        connect(&renderer, &PreviewRenderer::frameReady, this, [this](const QImage& img, qint64 ms) {
            view()->setImage(img);
            scopes->setPicture(img);
            decodeMs = decodeMs * 0.9 + ms * 0.1;
            ++shown;
        });

        timer.setTimerType(Qt::PreciseTimer);
        timer.setInterval(16);
        connect(&timer, &QTimer::timeout, this, [this] { tick(); });

        auto* stats = new QTimer(this);
        connect(stats, &QTimer::timeout, this, [this] {
            perfLabel->setText(QString("preview %1 fps · decode %2 ms · files %3 · proxies %4/%5 · clips %6  ")
                .arg(shown).arg(decodeMs, 0, 'f', 1).arg(lib.count()).arg(lib.proxiesDone())
                .arg(lib.proxiesNeeded()).arg(tl.clips.size()));
            shown = 0;
            setProxyFocus();
        });
        stats->start(1000);

        autosave = new QTimer(this);
        connect(autosave, &QTimer::timeout, this, [this] { if (modified) ::saveProject(document(), autosavePath(), nullptr); });
        autosave->start(prefs.autosaveSeconds * 1000);

        updateTitle();
        renderer.start(QThread::LowPriority);
        requestFrame(true);
    }

    bool skipConfirm = false;   // --snapshot quits without asking

    ~MainWindow() override { audio.stop(); renderer.stop(); }

    // Start-up: unsaved work from a crashed session, or delete the leftover.
    bool offerRestore() {                            // true = the work came back
        if (!QFile::exists(autosavePath())) return false;
        if (QMessageBox::question(this, "FrameDeck", "Restore unsaved work?") != QMessageBox::Yes) {
            QFile::remove(autosavePath());
            return false;
        }
        if (!loadInto(autosavePath())) return false;
        projectPath.clear(); modified = true; updateTitle();    // loadInto deletes the autosave: write it back at once
        ::saveProject(tl, autosavePath(), nullptr);
        return true;
    }

    std::vector<int> importFiles(const QStringList& files) {
        showEditor();                                // importing starts a project
        std::vector<int> ids;
        for (const QString& f : files) {
            int i = lib.add(f);
            ids.push_back(i);
            if (i < int(items.size())) continue;      // already imported
            items.push_back(panel->add(i));
        }
        return ids;
    }

    void startPlayback() { if (!playing) togglePlay(); }

    // Imports media files and folders and places them on the main track, in order.
    void startWith(const QStringList& paths, int repeats = 1) {
        const std::vector<int> ids = importFiles(collectMedia(paths));
        for (int r = 0; r < repeats; ++r)
            for (int i : ids) appendQueue.push_back(i);
        drainAppendQueue();
    }

    bool openFile(const QString& path) { return loadInto(QFileInfo(path).absoluteFilePath()); }   // a project given on the command line
    void showStart() { start->reload(); stack->setCurrentWidget(start); setEditorKeys(false); }

    // Editor actions and shortcuts only work while the editor is shown (New and Open work everywhere).
    void setEditorKeys(bool on) {
        // direct children only: widgets' own actions (text field context menus, ...) are not ours to switch
        for (QAction* a : findChildren<QAction*>(Qt::FindDirectChildrenOnly))
            if (a->objectName() != "new" && a->objectName() != "open" && a->objectName() != "keys" && a->objectName() != "quit") a->setEnabled(on);
        statusBar()->setVisible(on);                 // preview/proxy numbers mean nothing on the start screen
    }
    void showTab(int tab) { panel->setTab(tab); }   // --tab <0..4>, for snapshots
    KeysDialog* keysDialog() { return new KeysDialog(&keys, this); }   // --keys, for snapshots

    // --demo <folder> [repeats]
    void startDemo(const QString& dir, int repeats) { startWith({dir}, repeats); }

protected:
    void closeEvent(QCloseEvent* e) override {
        if (skipConfirm) { e->accept(); return; }
        if (!confirmDiscard()) { e->ignore(); return; }
        QFile::remove(autosavePath());
        e->accept();
    }
    void dragEnterEvent(QDragEnterEvent* e) override { if (e->mimeData()->hasUrls()) e->acceptProposedAction(); }
    void dropEvent(QDropEvent* e) override {
        QStringList paths;
        for (const QUrl& u : e->mimeData()->urls()) if (u.isLocalFile()) paths << u.toLocalFile();
        importFiles(collectMedia(paths));            // dropped outside the timeline: media bin only
        e->acceptProposedAction();
    }

private:
    friend struct AppTestAccess;                     // tests read the document

    // Swaps the start screen for the editor with a short fade (opacity only, so it is also fine with reduced motion).
    void showEditor() {
        if (stack->currentWidget() == editorPage) return;
        stack->setCurrentWidget(editorPage);
        setEditorKeys(true);
        auto* fx = new QGraphicsOpacityEffect(editorPage);
        editorPage->setGraphicsEffect(fx);
        fx->setOpacity(0);
        auto* a = new QVariantAnimation(this);
        a->setStartValue(0.0);
        a->setEndValue(1.0);
        a->setDuration(theme::reducedMotion() ? 120 : 200);
        a->setEasingCurve(theme::easeOut());
        connect(a, &QVariantAnimation::valueChanged, fx, [fx](const QVariant& v) { fx->setOpacity(v.toDouble()); });
        connect(a, &QVariantAnimation::finished, this, [this] { editorPage->setGraphicsEffect(nullptr); });
        a->start(QAbstractAnimation::DeleteWhenStopped);
    }

    // A panel tile used on the timeline: dropped (clip = the clip under the cursor, t = time there) or
    // double-clicked (clip = the selected clip, t = the playhead). One undo step, or a toast saying why not.
    void usePreset(const QString& type, int id, int clip, double t, bool dropped = false) {
        if (!dropped) clip = timeline->selected();
        Timeline before = tl;
        Apply r = Apply::Ok;
        if (type == "text") {
            clip = addTextPreset(tl, t, id);
            if (clip < 0) r = Apply::Locked;
        } else {
            r = type == "effect" ? applyEffect(tl, clip, id) : type == "anim" ? applyAnim(tl, clip, id) : applyTransition(tl, clip, id);
        }
        if (r != Apply::Ok) { theme::toast(this, applyMessage(r)); return; }
        commit(std::move(before));
        timeline->setSelected(clip);
        inspector->showClip(clip);
        timeline->update();
        requestFrame(true);
    }

    // Bin badge and the "Optimizing media" area of the status bar (proxies and reversed copies). idx -1: only a reversal changed.
    void showProxy(int idx) {
        if (idx >= 0) {
            const Media& m = lib.at(idx);
            items[idx]->setIcon(MediaPanel::binIcon(m));
            if (m.proxyState == ProxyState::Failed) warnOnce("proxy:" + m.path, "Preview copy failed for " + QFileInfo(m.path).fileName());
        }
        const MediaLibrary::ReverseStatus rv = lib.reverseStatus();
        double sum = rv.progress;
        int pending = rv.total - rv.done;
        const int total = lib.proxiesNeeded() + rv.total;
        const Media* cur = nullptr;
        for (int i = 0; i < lib.count(); ++i) {
            const Media& x = lib.at(i);
            if (x.proxyState == ProxyState::None) continue;
            const bool busy = x.proxyState == ProxyState::Waiting || x.proxyState == ProxyState::Running;
            pending += busy;
            sum += x.proxyState == ProxyState::Running ? x.proxyProgress : !busy;   // Ready and Failed count as done
            if (x.proxyState == ProxyState::Running && !cur) cur = &x;
        }
        proxyBox->setVisible(pending > 0);
        if (!pending) return;
        proxyBar->setValue(int(1000 * sum / total));
        QString t = QString("Optimizing media %1/%2").arg(lib.proxiesDone() + rv.done).arg(total);
        if (cur) t += QString(" · %1 %2%").arg(QFileInfo(cur->path).fileName()).arg(int(cur->proxyProgress * 100));
        else if (rv.done < rv.total) t += " · reversing";
        if (cur || pending > rv.total - rv.done) {   // proxies still to do: they have a time estimate
            const double left = lib.proxySecondsLeft();
            t += left < 0 ? " · estimating time…" : QString(" · about %1 min left").arg(std::max(1, int(std::ceil(left / 60))));
        }
        proxyText->setText(t);
    }

    // Proxies for clips from the playhead onward come first.
    void setProxyFocus() {
        std::vector<const Clip*> ahead;
        for (const Clip& c : tl.clips) if (c.end() > playhead && (!c.path.isEmpty() || c.nested)) ahead.push_back(&c);
        std::stable_sort(ahead.begin(), ahead.end(), [](const Clip* a, const Clip* b) { return a->start < b->start; });
        QStringList paths;
        const auto add = [&](const Clip& c) { if (!c.path.isEmpty() && !paths.contains(c.path)) paths << c.path; };
        for (const Clip* c : ahead) { add(*c); if (c->nested) visitClips(*c->nested, add); }
        lib.setFocus(paths);
    }

    // Place queued files on the main track in queue order, as soon as each one is probed.
    void drainAppendQueue() {
        Timeline before = tl;
        bool added = false;
        while (!appendQueue.empty() && lib.at(appendQueue.front()).probed) {
            const Media& m = lib.at(appendQueue.front());
            appendQueue.pop_front();
            if (!m.ready) continue;                   // unreadable file: skip
            added |= place(m);
        }
        if (!added) return;
        commit(std::move(before));
        if (appendQueue.empty()) timeline->zoomToFit();
        timeline->update();
        requestFrame(true);
    }

    void commit(Timeline before) {
        feed.invalidate();
        undo.push_back(std::move(before));
        redo.clear();
        modified = true;
        updateTitle();
    }

    static QString autosavePath() { return dataDir() + "/cache/autosave.fdproj"; }
    void updateTitle() {
        const QString t = ::windowTitle(projectPath, modified);
        setWindowTitle(t);
        titleLabel->setText(QString(t).remove(" - FrameDeck"));
    }
    void warnOnce(const QString& key, const QString& text) {
        if (warned.contains(key)) return;
        warned.insert(key);
        theme::toast(this, text);
    }
    void setClean() {
        modified = false;
        QFile::remove(autosavePath());
        updateTitle();
    }

    // Save / Discard / Cancel when there is unsaved work; false = the user cancelled.
    bool confirmDiscard() {
        if (!modified) return true;
        const auto r = QMessageBox::question(this, "FrameDeck", "Save changes to this project?",
                                             QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        return r == QMessageBox::Discard || (r == QMessageBox::Save && saveProject());
    }

    // ---- compound clips: the window edits the inner timeline, `outer` keeps what is around it ----

    // Puts an edited inner timeline back into clip i of t. A clip that played all of it still does. An empty one goes away.
    static void putInner(Timeline& t, int i, const Timeline& inner) {
        const double dur = inner.duration();
        const std::vector<int> ride = t.riders(t.starts());
        if (dur <= 0) {
            t.clips.erase(t.clips.begin() + i);
            if (t.magnetMain) t.packMain();
            return;
        }
        Clip& c = t.clips[i];
        const bool whole = c.in < 1e-6 && std::abs(c.out - c.srcDur) < 1e-6;
        c.nested = std::make_shared<const Timeline>(inner);
        c.srcDur = dur;
        c.out = whole ? dur : std::min(c.out, dur);
        if (c.out - c.in < 0.1) c.in = std::max(0.0, c.out - 0.1);
        if (t.magnetMain) t.packMain(true, ride);
        if (!(t.magnetMain && c.track == 0)) t.settle({i});
    }

    // The whole project, also while a compound clip is open.
    Timeline document() const {
        Timeline t = tl;
        bool changed = !undo.empty();
        for (auto o = outer.rbegin(); o != outer.rend(); ++o) {
            Timeline p = o->tl;
            if (changed) putInner(p, o->clip, t);
            t = std::move(p);
            changed |= !o->undo.empty();
        }
        return t;
    }

    void showTimeline(double at) {
        magnetAct->setChecked(tl.magnetMain);
        linkAct->setChecked(tl.linkMain);
        backBtn->setVisible(!outer.empty());
        timeline->setSelected(-1);
        playhead = std::clamp(at, 0.0, tl.duration());
        inspector->setPlayhead(playhead); keyPanel->setPlayhead(playhead);
        timeline->setPlayhead(playhead, false);
        timeline->zoomToFit();
        requestFrame(true);
    }

    void enterCompound(int i) {
        if (i < 0 || i >= int(tl.clips.size()) || !tl.clips[i].nested) return;
        if (tl.tracks[tl.clips[i].track].locked) { theme::toast(this, "This track is locked"); return; }
        halt();
        const Clip c = tl.clips[i];
        const double at = playhead >= c.start && playhead < c.end() ? c.srcAt(playhead) : 0;
        outer.push_back({std::move(tl), i, std::move(undo), std::move(redo)});
        tl = *c.nested;
        undo.clear();
        redo.clear();
        showTimeline(at);
    }

    void leaveCompound() {
        if (outer.empty()) return;
        halt();
        const Timeline inner = std::move(tl);
        const bool changed = !undo.empty();
        const double at = playhead;
        Outer o = std::move(outer.back());
        outer.pop_back();
        tl = std::move(o.tl);
        undo = std::move(o.undo);
        redo = std::move(o.redo);
        const Clip was = tl.clips[o.clip];
        if (changed) {
            const bool unsaved = modified;             // saved while inside: the file already has this change
            Timeline before = tl;
            putInner(tl, o.clip, inner);
            commit(std::move(before));
            if (!unsaved) setClean();
        }
        const Clip& c = changed && inner.duration() <= 0 ? was : tl.clips[o.clip];
        showTimeline(c.start + std::clamp(c.played(c.in, std::max(c.in, at)), 0.0, c.length()));
    }

    void resetDocument(Timeline t, const QString& path) {
        halt();
        outer.clear();
        backBtn->hide();
        tl = std::move(t);
        magnetAct->setChecked(tl.magnetMain);
        linkAct->setChecked(tl.linkMain);
        projectPath = path;
        undo.clear();
        redo.clear();
        playhead = 0;
        inspector->setPlayhead(0); keyPanel->setPlayhead(0);
        timeline->setSelected(-1);
        timeline->setPlayhead(0, false);
        timeline->zoomToFit();
        timeline->update();
        setClean();
        requestFrame(true);
    }

    void newProject() {
        if (!confirmDiscard()) return;
        resetDocument(Timeline(), {});
        showEditor();
    }

    // Loads a project; its media goes into the library. Missing files are listed once.
    bool loadInto(const QString& path) {
        Timeline t;
        QString err;
        if (!loadProject(path, t, &err)) { QMessageBox::warning(this, "Open project", err); return false; }
        QStringList missing;
        visitClips(t, [&](const Clip& c) {
            if (c.path.isEmpty()) return;
            if (QFileInfo::exists(c.path)) importFiles({c.path});
            else if (!missing.contains(c.path)) missing << c.path;
        });
        showEditor();                                // also when the project has no media
        resetDocument(std::move(t), path);
        if (QDir::cleanPath(path) != QDir::cleanPath(autosavePath())) addRecent(dataDir(), path);
        if (!missing.isEmpty() && !skipConfirm) {
            QMessageBox box(QMessageBox::Warning, "Missing files", "These files were not found:\n" + missing.join('\n'), QMessageBox::Close, this);
            QPushButton* find = box.addButton("Find in folder...", QMessageBox::ActionRole);
            box.exec();
            if (box.clickedButton() == find) relinkFiles();
        }
        return true;
    }

    // Clips and colour presets whose file is gone get the file of the same name from a folder the user chooses. One undo step.
    void relinkFiles() {
        while (!outer.empty()) leaveCompound();
        QStringList missing;
        visitClips(tl, [&](const Clip& c) {
            for (const QString& p : {c.path, c.fx.lut}) if (!p.isEmpty() && !QFileInfo::exists(p) && !missing.contains(p)) missing << p;
        });
        if (missing.isEmpty()) { theme::toast(this, "No file is missing"); return; }
        const QString dir = QFileDialog::getExistingDirectory(this, "Where are the files now?", QFileInfo(projectPath).absolutePath());
        if (!dir.isEmpty()) relinkFrom(missing, dir);
    }

    void relinkFrom(const QStringList& missing, const QString& dir) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const QHash<QString, QString> found = findMoved(missing, dir);
        QApplication::restoreOverrideCursor();
        if (found.isEmpty()) { theme::toast(this, "None of the missing files is in that folder"); return; }
        Timeline before = tl;
        editClips(tl, [&](Clip& c) {
            c.path = found.value(c.path, c.path);
            c.fx.lut = found.value(c.fx.lut, c.fx.lut);
        });
        QStringList media;
        visitClips(tl, [&](const Clip& c) { if (!c.path.isEmpty() && QFileInfo::exists(c.path) && !media.contains(c.path)) media << c.path; });
        importFiles(media);
        commit(std::move(before));
        timeline->update();
        requestFrame(true);
        theme::toast(this, QString("%1 of %2 missing files found").arg(found.size()).arg(missing.size()));
    }

    // A file name next to the project, else next to the first clip; never the process's current folder.
    QString besideProject(const QString& suffix) const {
        QString dir = projectPath.isEmpty() ? QString() : QFileInfo(projectPath).absolutePath();
        for (const Clip& c : tl.clips) if (dir.isEmpty() && !c.path.isEmpty()) dir = QFileInfo(c.path).absolutePath();
        return QDir(dir.isEmpty() ? dataDir() : dir).absoluteFilePath((projectPath.isEmpty() ? "export" : QFileInfo(projectPath).completeBaseName()) + suffix);
    }

    void saveStill() {
        if (tl.clips.empty()) { theme::toast(this, "The timeline is empty"); return; }
        const QString p = QFileDialog::getSaveFileName(this, "Save this frame", besideProject(QString("-%1s.png").arg(playhead, 0, 'f', 2)), "Picture (*.png *.jpg)");
        if (p.isEmpty()) return;
        halt();
        QApplication::setOverrideCursor(Qt::WaitCursor);
        ReaderPool pool(4, true, reversedMap(tl));    // the originals, full size
        const bool ok = renderFrame(tl, playhead, {tl.width, tl.height}, pool, true).save(p);
        QApplication::restoreOverrideCursor();
        theme::toast(this, ok ? "Saved " + QFileInfo(p).fileName() : "Could not write " + p);
    }

    void importSubtitles() {
        const QString p = QFileDialog::getOpenFileName(this, "Import subtitles", {}, "Subtitles (*.srt)");
        if (!p.isEmpty()) importSubtitlesFrom(p);
    }

    void importSubtitlesFrom(const QString& path) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) { theme::toast(this, "Could not read " + path); return; }
        const QByteArray raw = f.readAll();
        QStringDecoder decode(QStringConverter::encodingForData(raw).value_or(QStringConverter::Utf8));   // by its byte order mark
        QString text = decode(raw);
        if (decode.hasError()) text = QString::fromLocal8Bit(raw);
        const std::vector<Subtitle> subs = parseSrt(text);
        if (subs.empty()) { theme::toast(this, "No subtitles found in this file"); return; }
        Timeline before = tl;
        const int n = addSubtitles(tl, subs, textPresets()[3].style, textPresets()[3].y);
        commit(std::move(before));
        timeline->setSelected(int(tl.clips.size()) - n);
        requestFrame(true);
        theme::toast(this, QString("%1 subtitles added").arg(n));
    }

    void exportSubtitles() {
        const QString srt = toSrt(tl);
        if (srt.isEmpty()) { theme::toast(this, "There are no text clips to export"); return; }
        const QString p = QFileDialog::getSaveFileName(this, "Export subtitles", besideProject(".srt"), "Subtitles (*.srt)");
        if (p.isEmpty()) return;
        QSaveFile f(p);
        const bool ok = f.open(QIODevice::WriteOnly) && f.write(srt.toUtf8()) >= 0 && f.commit();
        theme::toast(this, ok ? "Saved " + QFileInfo(p).fileName() : "Could not write " + p);
    }

    void openProject() {
        const QString p = QFileDialog::getOpenFileName(this, "Open project", projectPath, kProjectFilter);
        if (!p.isEmpty() && confirmDiscard()) loadInto(p);
    }

    bool saveProject() { return projectPath.isEmpty() ? saveProjectAs() : saveTo(projectPath); }

    bool saveProjectAs() {
        QString p = QFileDialog::getSaveFileName(this, "Save project", projectPath, kProjectFilter);
        if (p.isEmpty()) return false;
        if (QFileInfo(p).suffix().isEmpty()) p += ".fdproj";
        return saveTo(p);
    }

    bool saveTo(const QString& path) {
        QString err;
        if (!::saveProject(document(), path, &err)) { QMessageBox::warning(this, "Save project", err); return false; }
        projectPath = path;
        setClean();
        addRecent(dataDir(), path);
        theme::toast(this, "Project saved");
        return true;
    }

    PreviewWidget* view() { return fullView->isVisible() ? fullView : preview; }

    void setFullPreview(bool on) {
        if (on) fullView->showFullScreen(); else fullView->hide();
        requestFrame(true);
    }

    void applyKeys() {
        for (QAction* a : findChildren<QAction*>(Qt::FindDirectChildrenOnly)) {
            const QString id = a->objectName();
            if (!keys.find(id)) continue;
            a->setShortcuts(keys.keys(id));
            const QString k = keys.text(id);
            a->setToolTip(tipBase.value(id) + (k.isEmpty() ? QString() : "  (" + k + ")"));
        }
    }

    void need(bool ok, const char* why) { if (!ok) theme::toast(this, why); }
    // A cut command that did nothing: say whether the playhead was too close to a clip edge or not on a clip.
    void cut(bool ok, const char* nothing) { if (!ok) theme::toast(this, timeline->tooClose() ? "Too close to the clip edge" : nothing); }

    void pasteAttributes() {
        if (!timeline->hasAttributes()) { theme::toast(this, "Copy the attributes of a clip first"); return; }
        const int available = timeline->pastableAttributes();
        if (!available) { theme::toast(this, "Select a clip that can take the copied attributes"); return; }
        AttributesDialog d(available, this);
        if (d.exec() == QDialog::Accepted) timeline->pasteAttributes(d.chosen());
    }

    void jumpMarker(int dir) {
        const double eps = 0.5 / tl.fps;
        double best = -1;
        for (const auto& [m, color] : tl.markers)
            if (dir > 0 ? m > playhead + eps && (best < 0 || m < best) : m < playhead - eps && (best < 0 || m > best)) best = m;
        need(best >= 0, "No marker that way");
        if (best >= 0) seekTo(best);
    }

    // Stops playback and any J / L shuttle.
    void halt() { if (playing) stopPlay(); }

    // 0 stops, 1 is normal playback, 2..8 faster, negative backwards; always with sound.
    void setShuttle(double r) {
        halt();
        if (r == 0) { requestFrame(true); return; }
        startPlay(r);
        shuttleRate = r;
    }

    void seekTo(double t) {
        halt();
        playhead = std::clamp(t, 0.0, tl.duration());
        inspector->setPlayhead(playhead); keyPanel->setPlayhead(playhead);
        timeline->setPlayhead(playhead, true);
        requestFrame(true);
    }

    void restore(std::vector<Timeline>& from, std::vector<Timeline>& to) {
        if (from.empty()) return;
        modified = true;
        updateTitle();
        to.push_back(tl);
        tl = std::move(from.back());                     // the magnet comes back together with the packing it made
        from.pop_back();
        tl.linkMain = linkAct->isChecked();              // a switch, not an edit
        magnetAct->setChecked(tl.magnetMain);
        timeline->setSelected(-1);
        requestFrame(true);
    }

    void appendToMain(int i) {
        const Media& m = lib.at(i);
        if (!m.ready) { theme::toast(this, "This file is still loading, or it cannot be read."); return; }
        Timeline before = tl;
        if (!place(m)) return;
        commit(std::move(before));
        timeline->update();
        requestFrame(true);
    }

    // Appends to the end of the main track (audio: the first audio track).
    bool place(const Media& m) {
        const int tr = m.kind == ClipKind::Audio ? tl.firstTrack(TrackKind::Audio) : 0;
        if (tr < 0) return false;
        tl.clips.push_back(Clip::media(m.kind, m.path, m.dur, tl.trackEnd(tr), tr));
        return true;
    }

    // Selected clip, else the topmost one under the playhead.
    int clipForEdit() {
        int i = timeline->selected();
        return i >= 0 && playhead >= tl.clips[i].start && playhead < tl.clips[i].end() ? i : tl.topClipAt(playhead);
    }

    void addTextAtPlayhead() {
        Timeline before = tl;
        const int i = tl.addText(playhead);
        commit(std::move(before));
        timeline->setSelected(i);
        timeline->update();
        requestFrame(true);
    }

    void freezeAtPlayhead() {
        const int i = clipForEdit();
        Timeline before = tl;
        if (i < 0 || !tl.freezeFrame(i, playhead)) return;
        commit(std::move(before));
        timeline->update();
        requestFrame(true);
    }

    void detachSelected() {
        const int i = timeline->selected();
        Timeline before = tl;
        const int a = i < 0 ? -1 : tl.detachAudio(i);
        if (a < 0) return;
        commit(std::move(before));
        timeline->setSelected(a);
        timeline->update();
        requestFrame(true);
    }

    void splitAtPlayhead() {
        const int i = clipForEdit();
        if (i < 0) { theme::toast(this, "Nothing to split at the playhead"); return; }
        if (tl.tracks[tl.clips[i].track].locked) { theme::toast(this, "This track is locked"); return; }
        Timeline before = tl;
        if (tl.splitLinked(i, playhead)) { commit(std::move(before)); inspector->showClip(timeline->selected()); timeline->update(); }
        else theme::toast(this, "Too close to the clip edge");
    }

    void togglePlay() { if (playing) stopPlay(); else startPlay(1); }

    void startPlay(double rate) {
        playing = true;
        shuttleRate = 0;
        playRate = rate;
        playAct->setIcon(theme::icon("pause"));
        if (rate == 1 && playhead >= tl.duration()) playhead = 0;
        feed.invalidate();
        syncSnapshot();                                // the audio thread gets the document
        feed.restart();
        audio.play(playhead, rate);
        if (meter->isVisible()) meter->setRunning(true);
        fineTimer.set(true);
        timer.start(std::clamp(int(500 / tl.fps), 4, 16));   // at least two ticks per output frame
    }

    void stopPlay() {
        playing = false;
        shuttleRate = 0;
        playAct->setIcon(theme::icon("play"));
        timer.stop();
        fineTimer.set(false);
        audio.stop();
        meter->setRunning(false);
        requestFrame(true);                            // exact frame where playback stopped
    }

    void showPrefs() {
        PrefsDialog d(prefs, dataDir() + "/cache", [this] {
            QStringList keep;                          // the reversed copies of this project, also those that undo brings back
            const auto collect = [&](const Timeline& t) { visitClips(t, [&](const Clip& c) { if (c.reversed) keep << lib.reversedFile(c); }); };
            const auto stacks = [&](const std::vector<Timeline>& a, const std::vector<Timeline>& b) { for (const auto* s : {&a, &b}) for (const Timeline& t : *s) collect(t); };
            collect(tl);
            stacks(undo, redo);
            for (const Outer& o : outer) { collect(o.tl); stacks(o.undo, o.redo); }
            return lib.deleteUnused(keep);
        }, this);
        if (d.exec() == QDialog::Accepted) applyPrefs(d.prefs());
    }

    void applyPrefs(const Prefs& p) {
        prefs = p;
        if (!prefs.save(settingsDir)) theme::toast(this, "The preferences could not be saved");
        Clip::photoLength = prefs.photoSeconds;
        lib.setMakeProxies(prefs.proxies);
        autosave->start(prefs.autosaveSeconds * 1000);
        previewBox->setCurrentIndex(prefs.previewQuality);
        scopesAct->setChecked(prefs.scopes);
        meterAct->setChecked(prefs.meter);
    }

    void tick() {
        playhead = audio.position();             // the audio clock leads; video follows it
        if (playRate > 0 && playhead >= tl.duration()) { playhead = tl.duration(); stopPlay(); }
        else if (playRate < 0 && playhead <= 0) { playhead = 0; stopPlay(); }
        inspector->setPlayhead(playhead); keyPanel->setPlayhead(playhead);
        timeline->setPlayhead(playhead, true);
        if (timeline->editing()) feed.invalidate();   // a drag changes the document live, before its commit
        syncSnapshot();
        if (feed.newFrame(playhead, tl.fps)) sendFrame(playRate == 1 || !playing);   // 60 ticks a second, one render per output frame
    }

    // Starts the reversed copies the timeline needs and tells the preview thread which proxies and copies exist.
    void syncPathMap() {
        QHash<QString, QString> map;
        for (int i = 0; i < lib.count(); ++i)
            if (!lib.at(i).proxy.isEmpty()) map.insert(lib.at(i).path, lib.at(i).proxy);
        visitClips(tl, [&](const Clip& c) {
            lib.reverse(c);
            if (c.reversed && lib.reverseState(c) == ReverseState::Ready) map.insert(c.reverseKey(), lib.reversedFile(c));
        });
        if (map != pathMap) renderer.setPathMap(pathMap = map);
    }

    // Replaces the snapshot the preview and audio threads read, when the document may have changed.
    void syncSnapshot() {
        if (!feed.refresh(tl)) return;
        syncPathMap();
        if (playing) audio.setTimeline(feed.snapshot());
    }

    void requestFrame(bool exact) {
        feed.invalidate();
        syncSnapshot();
        sendFrame(exact);
    }

    void sendFrame(bool exact) {
        // canvas aspect, fitted into the preview's pixel size, then scaled by the quality setting
        view()->setCanvas({tl.width, tl.height});
        const QSize size = view()->renderSize() * quality;
        renderer.request(feed.snapshot(), axisTime >= 0 && !playing ? axisTime : playhead, size.expandedTo({2, 2}), exact, playing);
        auto fmt = [](double t) { return QString("%1:%2").arg(int(t) / 60, 2, 10, QChar('0')).arg(t - int(t) / 60 * 60, 5, 'f', 2, QChar('0')); };
        timeLabel->setText(fmt(playhead) + " / " + fmt(tl.duration()));
    }

    void exportVideo() {
        const Timeline tl = document();                // the whole film, also when a compound clip is open
        if (tl.clips.empty()) { QMessageBox::information(this, "Export", "The timeline is empty."); return; }
        const auto [rin, rout] = outer.empty() && timeline->hasRange() ? timeline->range() : std::pair<double, double>{0, 0};
        ExportDialog d(tl, besideProject(".mp4"), this, {rin, rout});
        if (d.exec() != QDialog::Accepted) return;
        const Timeline src = d.rangeOnly() ? cropToRange(tl, rin, rout) : tl;
        if (src.clips.empty()) { QMessageBox::information(this, "Export", "There is nothing inside the range."); return; }
        const ExportSettings s = d.settings();
        if (s.path.isEmpty()) { QMessageBox::warning(this, "Export", "Choose where to save the video."); return; }
        if (QFile::exists(s.path) && QMessageBox::question(this, "Export", s.path + " exists. Replace it?") != QMessageBox::Yes) return;
        ExportProgress p(src, s, this);
        p.exec();
        if (p.cancelled()) { theme::toast(this, "Export cancelled"); return; }
        if (!p.error().isEmpty()) { QMessageBox::warning(this, "Export failed", p.error()); return; }
        if (!p.damagedFiles().isEmpty())
            QMessageBox::warning(this, "Export finished", "The film was made, but these files are damaged or cut off, so their picture stops or is missing:\n" + p.damagedFiles().join('\n'));
        theme::toast(this, "Export finished: " + QFileInfo(s.path).fileName() + "  -  click to open the folder",
                     [dir = QFileInfo(s.path).absolutePath()] { QDesktopServices::openUrl(QUrl::fromLocalFile(dir)); });
    }

    Timeline tl;
    MediaLibrary lib;
    PreviewRenderer renderer;
    PlaybackFeed feed;
    AudioPlayer audio;
    PreviewWidget* preview;
    MediaPanel* panel;
    MediaList* bin;
    QStackedWidget* stack;
    QWidget* editorPage;
    StartScreen* start;
    TimelineView* timeline;
    Inspector* inspector;
    QLabel* timeLabel;
    QLabel* titleLabel;
    QAction* playAct;
    QAction *magnetAct, *linkAct;
    QSlider* zoomSlider;
    QSet<QString> warned;
    QLabel* perfLabel;
    QWidget* proxyBox;
    QProgressBar* proxyBar;
    QLabel* proxyText;
    PreviewWidget* fullView;
    KeyPanel* keyPanel;
    QAction* guidesAct;
    double axisTime = -1;                            // preview axis: the time shown instead of the playhead, -1 = none
    QString projectPath;
    bool modified = false;
    std::vector<QListWidgetItem*> items;
    std::deque<int> appendQueue;
    std::vector<Timeline> undo, redo;
    struct Outer { Timeline tl; int clip; std::vector<Timeline> undo, redo; };
    std::vector<Outer> outer;                        // around the open compound clip, outermost first
    QPushButton* backBtn;
    QHash<QString, QString> pathMap;                 // what the preview thread was last told
    QTimer timer;
    FineTimer fineTimer;
    QTimer* autosave;
    Keymap keys;
    QString settingsDir;                             // keys.json and prefs.json
    Prefs prefs;
    double playRate = 1;
    AudioMeter* meter;
    ScopeView* scopes;
    QAction *scopesAct, *meterAct;
    QComboBox* previewBox;
    QHash<QString, QString> tipBase;                 // tool tip text without the key
    double shuttleRate = 0;                          // J / L: -8..8, 0 = not shuttling
    bool playing = false;
    double playhead = 0, decodeMs = 0, quality = 1;
    int shown = 0;
};

int main(int argc, char** argv) {
    // Put this process in a job that kills its children when it ends, so a crash never leaves ffmpeg running.
    if (HANDLE job = CreateJobObjectW(nullptr, nullptr)) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof info);
        AssignProcessToJobObject(job, GetCurrentProcess());   // handle stays open for the process lifetime
    }
    QApplication app(argc, argv);
    installEditKeysGuard(&app);
    useDataTemp();
    QApplication::setApplicationName("FrameDeck");
    theme::apply();

    // Headless tools for tests:  --render <project> <t> <out.png> [width height]   --export <project> <out.mp4>
    const QStringList args = QApplication::arguments();
    if (args.size() >= 5 && args[1] == "--render") {
        Timeline t; QString err;
        if (!loadProject(args[2], t, &err)) { fprintf(stderr, "%s\n", qPrintable(err)); return 2; }
        QSize size(args.size() >= 7 ? args[5].toInt() : t.width, args.size() >= 7 ? args[6].toInt() : t.height);
        bool ok = false;
        const double at = args[3].toDouble(&ok);
        if (!ok || at < 0 || size.width() < 2 || size.height() < 2) { fprintf(stderr, "bad time or size\n"); return 2; }
        ReaderPool pool(4, true, reversedMap(t));
        if (renderFrame(t, at, size, pool, true).save(args[4])) return 0;
        fprintf(stderr, "cannot write %s\n", qPrintable(args[4]));
        return 1;
    }
    if (args.size() >= 4 && args[1] == "--export") {
        Timeline t; QString err;
        if (!loadProject(args[2], t, &err)) { fprintf(stderr, "%s\n", qPrintable(err)); return 2; }
        ExportSettings s; s.path = args[3]; s.width = t.width; s.height = t.height; s.fps = t.fps;
        std::atomic<bool> cancel{false};
        QStringList damaged;
        err = exportTimeline(t, s, [](double) {}, cancel, &damaged);
        if (!err.isEmpty()) fprintf(stderr, "%s\n", qPrintable(err));
        for (const QString& f : damaged) fprintf(stderr, "Damaged or cut off: %s\n", qPrintable(f));
        return !err.isEmpty() ? 1 : damaged.isEmpty() ? 0 : 2;   // 2: made, with damaged sources
    }

    MainWindow w;
    const bool scripted = args.contains("--snapshot") || args.contains("--demo");
    // --snapshot <out.png> <seconds>: start minimized (never takes the user's screen or focus),
    // save a picture of the window after <seconds>, then quit. Used by tests and tester agents.
    if (int i = int(args.indexOf("--snapshot")); i >= 0 && i + 2 < args.size()) {
        w.resize(1600, 900);
        w.showMinimized();
        QWidget* shot = &w;                          // --keys: a picture of the shortcut dialog instead
        if (args.contains("--keys")) {
            shot = w.keysDialog();
            shot->setAttribute(Qt::WA_DontShowOnScreen);
            shot->show();
        }
        QTimer::singleShot(int(args[i + 2].toDouble() * 1000), &w, [&w, shot, out = args[i + 1]] {
            shot->grab().save(out);
            w.skipConfirm = true;
            QApplication::quit();
        });
    } else {
        w.show();
    }
    bool open = !scripted && w.offerRestore();
    if (!open && args.size() > 1 && args[1].endsWith(".fdproj", Qt::CaseInsensitive)) open = w.openFile(args[1]);
    if (args.contains("--start") || (!scripted && !open)) w.showStart();   // --start: for snapshots of this screen
    if (int i = int(args.indexOf("--tab")); i >= 0 && i + 1 < args.size()) w.showTab(std::clamp(args[i + 1].toInt(), 0, 4));
    if (int i = int(args.indexOf("--demo")); i >= 0 && i + 1 < args.size())
        w.startDemo(args[i + 1], i + 2 < args.size() ? args[i + 2].toInt() : 1);
    // --play <seconds>: start playback after <seconds> (tests measure the preview fps shown in the status bar)
    if (int i = int(args.indexOf("--play")); i >= 0 && i + 1 < args.size())
        QTimer::singleShot(int(args[i + 1].toDouble() * 1000), &w, [&w] { w.startPlayback(); });
    return app.exec();
}
