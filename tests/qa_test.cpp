#include <QtWidgets>
#include <QSignalSpy>
#include <QTest>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <set>
#include <vector>
#define private public           // the tests set a multi-clip selection directly
#include "timeline.h"
#include "playback.h"
#undef private
#define main fd_main
#include "main.cpp"
#undef main
#include <windows.h>
#include <tlhelp32.h>
#include <thread>

// QA edge cases for the keymap, the shortcut editor and the edit commands behind the keys.
// Every CHECK states the correct behaviour; a failing line is a bug.

static int fails = 0;
static QString ctx;
static QSet<QString> reported;
#define CK(c) do { if (!(c)) { ++fails; const QString id_ = QString::number(__LINE__) + ctx; if (!reported.contains(id_)) { reported.insert(id_); std::printf("FAIL line %d [%s]: %s\n", __LINE__, qPrintable(ctx), #c); } } } while (0)
#define NR(a, b) CK(std::abs((a) - (b)) < 1e-6)

struct AppTestAccess {
    static Timeline& tl(MainWindow& w) { return w.tl; }
    static std::vector<Timeline>& undo(MainWindow& w) { return w.undo; }
    static std::vector<Timeline>& redo(MainWindow& w) { return w.redo; }
    static TimelineView* timeline(MainWindow& w) { return w.timeline; }
    static void seek(MainWindow& w, double t) { w.seekTo(t); }
    static double head(MainWindow& w) { return w.playhead; }
    static double rate(MainWindow& w) { return w.shuttleRate; }
    static Keymap& keys(MainWindow& w) { return w.keys; }
    static QStackedWidget* stack(MainWindow& w) { return w.stack; }
    static QWidget* editor(MainWindow& w) { return w.editorPage; }
    static QAction* magnet(MainWindow& w) { return w.magnetAct; }
    static PreviewRenderer& renderer(MainWindow& w) { return w.renderer; }
    static PlaybackFeed& feed(MainWindow& w) { return w.feed; }
    static Inspector* inspector(MainWindow& w) { return w.inspector; }
    static MediaLibrary& lib(MainWindow& w) { return w.lib; }
    static QHash<QString, QString>& pathMap(MainWindow& w) { return w.pathMap; }
    static bool playing(MainWindow& w) { return w.playing; }
    static bool timerOn(MainWindow& w) { return w.timer.isActive(); }
    static QTimer& timer(MainWindow& w) { return w.timer; }
    static bool stepOn(MainWindow& w) { return w.timer.isActive() && w.shuttleRate != 0; }
    static void shuttle(MainWindow& w, double r) { w.setShuttle(r); }
    static void split(MainWindow& w) { w.splitAtPlayhead(); }
    static Timeline document(MainWindow& w) { return w.document(); }
    static bool save(MainWindow& w, const QString& p) { return w.saveTo(p); }
    static double axis(MainWindow& w) { return w.axisTime; }
    static void enter(MainWindow& w, int i) { w.enterCompound(i); }
    static void reset(MainWindow& w, const Timeline& t) { w.resetDocument(t, {}); }
    static ScopeView* scopes(MainWindow& w) { return w.scopes; }
    static void prefs(MainWindow& w, const Prefs& p) { w.applyPrefs(p); }
    static void srt(MainWindow& w, const QString& p) { w.importSubtitlesFrom(p); }
    static void relink(MainWindow& w, const QStringList& m, const QString& dir) { w.relinkFrom(m, dir); }
};
using A = AppTestAccess;

static QString mediaPath() { return dataDir() + "/testmedia/clips/clip01.mp4"; }
static QString dirFor(const char* n) {
    const QString d = dataDir() + "/tmp/qa_keys_" + n;
    QDir(d).removeRecursively();
    return d;
}
static void writeKeys(const QString& dir, const QByteArray& bytes) {
    QDir().mkpath(dir + "/cache");
    QFile f(dir + "/cache/keys.json");
    f.open(QIODevice::WriteOnly);
    f.write(bytes);
}
static QKeySequence K(const char* s) { return QKeySequence(QString(s), QKeySequence::PortableText); }
static QByteArray snapshot(const Timeline& t) { return QJsonDocument(toJson(t)).toJson(QJsonDocument::Compact); }

static Clip vid(double dur, double start, int track) { return Clip::media(ClipKind::Video, mediaPath(), dur, start, track); }
static Clip textClip(double start, int track, double len = 3) {
    Clip c;
    c.kind = ClipKind::Text; c.text = "T"; c.still = true; c.out = len; c.start = start; c.track = track;
    return c;
}
// Main: 0, 1, 2 (2.5 s each). Track 1: video 1.0..3.5. Track 2: text 0.5..3.5. Track 3: audio 0..4.
static Timeline fixture() {
    Timeline t;
    for (int i = 0; i < 3; ++i) t.clips.push_back(vid(2.5, i * 2.5, 0));
    t.clips.push_back(vid(2.5, 1.0, 1));
    t.clips.push_back(textClip(0.5, 2));
    t.clips.push_back(Clip::media(ClipKind::Audio, mediaPath(), 4, 0, 3));
    return t;
}
static Timeline locked(Timeline t, int track) { t.tracks[track].locked = true; return t; }

struct Rig {
    MainWindow w;
    TimelineView* tv;
    Timeline& tl;
    Rig() : w(dirFor("rig")), tv(A::timeline(w)), tl(A::tl(w)) {
        w.resize(1400, 860);
        w.show();
        w.activateWindow();
        QTest::qWaitForWindowActive(&w);
    }
    void press(Qt::Key k, Qt::KeyboardModifiers m = {}) { tv->setFocus(); QTest::keyClick(tv, k, m); }
    size_t undos() { return A::undo(w).size(); }
    void load(const Timeline& t, std::vector<int> sel = {}, double ph = 0) {
        tl = t;
        A::magnet(w)->setChecked(t.magnetMain);
        A::undo(w).clear();
        A::redo(w).clear();
        tv->setSnap(true);
        tv->setSel(sel);
        A::seek(w, ph);
    }
    // Runs act on the loaded state. A change must be exactly one undo step that undo and redo restore exactly;
    // a refusal must leave the document and the undo stack untouched.
    bool go(const char* label, const Timeline& t, std::vector<int> sel, double ph, bool expect, const std::function<void()>& act,
            const std::function<void(const Timeline&)>& inspect = {}) {
        ctx = label;
        load(t, sel, ph);
        const QByteArray before = snapshot(tl);
        act();
        const QByteArray after = snapshot(tl);
        const bool changed = before != after;
        CK(changed == expect);
        if (changed) {
            CK(undos() == 1);
            if (inspect) inspect(tl);
            press(Qt::Key_Z, Qt::ControlModifier);
            CK(snapshot(tl) == before);
            press(Qt::Key_Z, Qt::ShiftModifier | Qt::ControlModifier);
            CK(snapshot(tl) == after);
        } else {
            CK(undos() == 0);
        }
        return changed;
    }
};

// Same picture at u: the pieces of an edit show what the original showed there.
static void sameContent(const Clip& o, const Clip& n, double a, double b) {
    for (int k = 0; k < 8; ++k) {
        const double u = a + (b - a) * (k + 0.5) / 8;
        NR(o.origAt(u), n.origAt(u));
        NR(o.tfAt(u).x, n.tfAt(u).x);
        NR(o.tfAt(u).scale, n.tfAt(u).scale);
        NR(o.volumeAt(u), n.volumeAt(u));
    }
}
static void keysSane(const Clip& c) {
    for (size_t i = 0; i < c.keys.size(); ++i) {
        CK(c.keys[i].t >= -1e-9 && c.keys[i].t <= c.length() + 1e-9);
        if (i) CK(c.keys[i].t > c.keys[i - 1].t + 1e-9);
    }
}

static std::vector<std::pair<const char*, Clip>> variants() {
    std::vector<std::pair<const char*, Clip>> v;
    Clip base = vid(4, 1.0, 1);
    v.push_back({"normal", base});
    Clip c = base; c.speed = 2; v.push_back({"speed 2", c});
    c = base; c.speed = 0.5; v.push_back({"speed 0.5", c});
    c = base; c.reversed = true; v.push_back({"reversed", c});
    c = base; c.reversed = true; c.speed = 2; v.push_back({"reversed speed 2", c});
    c = base; c.in = 1; v.push_back({"in offset", c});
    c = Clip::media(ClipKind::Image, "x.png", 0, 1.0, 1); v.push_back({"image", c});
    v.push_back({"text", textClip(1.0, 1, 4)});
    c = base; c.still = true; c.in = 1.5; c.out = 5.5; c.muted = true; v.push_back({"freeze", c});
    for (bool smooth : {false, true}) {
        for (double speed : {1.0, 2.0}) {
            c = base; c.speed = speed;
            for (double f : {0.05, 0.25, 0.6}) {
                Keyframe k; k.t = f * c.length(); k.tf.x = f; k.tf.scale = 1 + f; k.volume = 0.5 + f / 2;
                if (!smooth) { k.ease1 = kKeyEases[0].ease1; k.ease2 = kKeyEases[0].ease2; }
                c.keys.push_back(k);
            }
            v.push_back({smooth ? (speed == 1 ? "keyed smooth" : "keyed smooth speed 2") : (speed == 1 ? "keyed linear" : "keyed linear speed 2"), c});
        }
    }
    return v;
}

static void modelTests() {
    for (auto& [name, clip] : variants()) {
        const double L = clip.length(), s = clip.start;
        for (double f : {0.37, 0.5, 0.9, 0.05, 0.25, 0.6}) {
            if (f >= 1) continue;
            const double t = s + f * L;
            ctx = QString("%1 trim/split at %2").arg(name).arg(t);
            for (bool left : {true, false}) {
                Timeline tl; tl.clips.push_back(clip);
                CK(tl.trim(0, t, left) && tl.clips.size() == 1);
                const Clip& n = tl.clips[0];
                if (left) { NR(n.start, t); NR(n.end(), clip.end()); sameContent(clip, n, t, clip.end()); }
                else { NR(n.start, s); NR(n.end(), t); sameContent(clip, n, s, t); }
                keysSane(n);
            }
            Timeline tl; tl.clips.push_back(clip);
            CK(tl.split(0, t) && tl.clips.size() == 2);
            const Clip &a = tl.clips[0], &b = tl.clips[1];
            NR(a.start, s); NR(a.end(), t); NR(b.start, t); NR(b.end(), clip.end());
            sameContent(clip, a, s, t); sameContent(clip, b, t, clip.end());
            keysSane(a); keysSane(b);
            if (!clip.keys.empty()) CK(a.keys.size() >= 1 && b.keys.size() >= 1);
        }
        ctx = QString("%1 edges").arg(name);
        for (double t : {s, clip.end(), s - 1, clip.end() + 1, s + 0.0005, clip.end() - 0.0005}) {
            for (bool left : {true, false}) {
                Timeline tl; tl.clips.push_back(clip);
                const QByteArray b = snapshot(tl);
                CK(!tl.trim(0, t, left));
                CK(snapshot(tl) == b);
            }
            Timeline tl; tl.clips.push_back(clip);
            CK(!tl.split(0, t));
        }
        Timeline tl; tl.clips.push_back(clip);
        CK(!tl.trim(-1, 1.5, true) && !tl.trim(1, 1.5, true) && !tl.split(5, 1.5));
    }

    ctx = "split and trim one frame from the edge";
    {
        Timeline tl; tl.clips.push_back(vid(4, 0, 0));
        CK(tl.split(0, 1.0 / 30));
        Timeline u; u.clips.push_back(vid(4, 0, 0));
        CK(!u.split(0, 0.5 / 30) && !u.split(0, 4 - 0.5 / 30) && u.split(0, 4 - 1.0 / 30));
        Timeline v; v.fps = 24; v.clips.push_back(vid(4, 0, 0));
        CK(!v.split(0, 1.0 / 30) && v.split(0, 1.0 / 24));
        Timeline w; w.clips.push_back(vid(4, 0, 0));
        CK(!w.trim(0, 0.5 / 30, true) && w.trim(0, 1.0 / 30, true));
    }

    ctx = "audio fades do not replay at a split";
    {
        Timeline tl; Clip c = vid(4, 0, 0); c.fadeIn = 1; c.fadeOut = 1; tl.clips.push_back(c);
        CK(tl.split(0, 2));
        NR(tl.clips[0].fadeIn, 1); NR(tl.clips[0].fadeOut, 0); NR(tl.clips[1].fadeIn, 0); NR(tl.clips[1].fadeOut, 1);
    }

    ctx = "trim keeps transition of the edge that stays";
    {
        Timeline tl;
        tl.clips.push_back(vid(2, 0, 0));
        Clip b = vid(2, 2, 0); b.transition = Transition::Crossfade; b.anim.in = Anim::Fade; b.anim.out = Anim::Zoom;
        tl.clips.push_back(b);
        Timeline l = tl, r = tl;
        CK(l.trim(1, 3.0, true));
        CK(l.clips[1].transition == Transition::Crossfade && l.clips[1].anim.in == Anim::Fade && l.clips[1].anim.out == Anim::Zoom);
        CK(r.trim(1, 3.0, false));
        CK(r.clips[1].transition == Transition::Crossfade && r.clips[1].anim.in == Anim::Fade && r.clips[1].anim.out == Anim::Zoom);
    }
}

static Timeline cropFixture() {
    Timeline t = fixture();
    t.markers = {0.5, 1.0, 2.0, 3.0, 3.5};
    t.clips[1].speed = 2; t.clips[1].out = 2.5;                 // 2.5..3.75
    t.clips[2].start = 3.75;
    return t;
}

static void cropTests() {
    ctx = "crop partial clips";
    const Timeline src = cropFixture();
    const double in = 1.0, out = 3.5;
    const Timeline c = cropToRange(src, in, out);
    NR(c.duration(), out - in);
    for (const Clip& k : c.clips) { CK(k.start >= -1e-9); CK(k.end() <= out - in + 1e-6); }
    for (const Clip& k : src.clips) {                            // each original clip, found again by its path/track/length
        if (k.end() <= in + 1e-6 || k.start >= out - 1e-6) continue;
        const double lo = std::max(k.start, in), hi = std::min(k.end(), out);
        bool found = false;
        for (const Clip& n : c.clips) {
            if (n.track != k.track || std::abs(n.start - (lo - in)) > 1e-6 || std::abs(n.end() - (hi - in)) > 1e-6) continue;
            found = true;
            for (int i = 0; i < 6; ++i) {
                const double u = lo + (hi - lo) * (i + 0.5) / 6;
                NR(n.origAt(u - in), k.origAt(u));
            }
        }
        CK(found);
    }
    CK(c.clips.size() == 5);
    const std::vector<Marker> m = c.markers;
    CK(m == (std::vector<Marker>{0, 1.0, 2.0, 2.5}));            // markers on both range edges are kept, shifted
    CK(c.rangeIn < 0 && c.rangeOut < 0);

    ctx = "crop edges";
    {
        Timeline t = fixture();
        const Timeline e = cropToRange(t, 2.5, 5.0);              // exactly clip 1
        CK(e.clips.size() >= 1);
        int main0 = 0;
        for (const Clip& k : e.clips) main0 += k.track == 0;
        CK(main0 == 1);
        const Timeline bey = cropToRange(t, 6.0, 99);            // out beyond the end
        NR(bey.duration(), 1.5);
        CK(cropToRange(t, 50, 60).clips.empty());
        CK(cropToRange(t, 3.0, 1.0).clips.empty());              // reversed range
        CK(cropToRange(t, 3.0, 3.0).clips.empty());
        CK(cropToRange(Timeline(), 0, 1).clips.empty());
    }

    ctx = "crop piece shorter than a millisecond";
    {
        Timeline t; t.clips.push_back(vid(4, 0.9995, 0));
        const Timeline e = cropToRange(t, 1.0, 3.0);
        CK(e.clips.size() == 1 && e.clips[0].start >= -1e-9);
        Timeline t2; t2.clips.push_back(vid(4, 2.9995, 0));
        const Timeline e2 = cropToRange(t2, 1.0, 3.0);
        CK(e2.duration() <= 2.0 + 1e-6);
    }

    ctx = "crop does not replay edge effects";
    {
        Timeline t;
        Clip a = vid(4, 0, 0); a.anim.in = Anim::Fade; a.anim.out = Anim::Fade; a.fadeIn = 1; a.fadeOut = 1;
        t.clips.push_back(a);
        Clip b = vid(4, 4, 0); b.transition = Transition::Crossfade;
        t.clips.push_back(b);
        const Timeline e = cropToRange(t, 1.0, 3.0);
        CK(e.clips.size() == 1);
        CK(e.clips[0].anim.in == Anim::None && e.clips[0].anim.out == Anim::None);
        NR(e.clips[0].fadeIn, 0); NR(e.clips[0].fadeOut, 0);
        const Timeline e2 = cropToRange(t, 4.0, 6.0);            // the clip before the cut is gone: no transition into nothing
        CK(e2.clips.size() == 1 && e2.clips[0].transition == Transition::None);
        const Timeline e3 = cropToRange(t, 3.0, 5.0);            // the cut stays inside the range
        CK(e3.clips.size() == 2 && e3.clips[1].transition == Transition::Crossfade && e3.clips[1].anim.in == Anim::None);
    }
}

static void keymapTests() {
    ctx = "defaults parse";
    for (const QString& p : Keymap::presets()) {
        Keymap km(dirFor("defaults"));
        km.setPreset(p);
        for (const KeyCmd& c : Keymap::commands())
            for (const QKeySequence& k : km.keys(c.id)) {
                CK(!k.isEmpty());
                CK(QKeySequence(k.toString(QKeySequence::PortableText), QKeySequence::PortableText) == k);
            }
    }

    auto noDuplicates = [](const Keymap& km) {
        QSet<QKeySequence> seen;
        bool ok = true;
        for (const KeyCmd& c : Keymap::commands()) {
            QSet<QKeySequence> mine;
            for (const QKeySequence& k : km.keys(c.id)) {
                ok &= !seen.contains(k) && !mine.contains(k);
                mine.insert(k);
            }
            seen |= mine;
        }
        return ok;
    };
    const QString handDir = dirFor("hand");
    auto load = [&](const char* name, const QByteArray& json) {
        const QString d = dirFor("hand");
        writeKeys(d, json);
        ctx = name;
        return std::make_unique<Keymap>(d);
    };
    auto allDefault = [](const Keymap& km) {
        for (const KeyCmd& c : Keymap::commands()) if (km.custom(c.id)) return false;
        return km.preset() == Keymap::kCapCut;
    };
    for (const char* bad : {"{ not json", "", "[]", "null", "\"x\"", "{\"keys\": 5}", "{\"keys\": []}", "{\"preset\": 5, \"keys\": null}",
                            "{\"preset\": \"Nope\"}", "{\"keys\": {\"nope\": [\"Ctrl+Q\"]}}", "{\"keys\": {\"nope\": 7}}", "\x01\x02\xff\xfe garbage"}) {
        auto km = load(bad, bad);
        CK(allDefault(*km));
        CK(km->keys("split") == QList<QKeySequence>{K("Ctrl+B")});
        km->setKeys("split", {K("Ctrl+K")});
        CK(Keymap(handDir).keys("split") == QList<QKeySequence>{K("Ctrl+K")});
    }
    {
        auto km = load("invalid sequence", R"({"keys":{"split":["Ctrl+Bogus+Zz"]}})");
        CK(km->keys("split") == QList<QKeySequence>{K("Ctrl+B")});
        km = load("valid and invalid key", R"({"keys":{"split":["Ctrl+K","Ctrl+Bogus+Zz"]}})");
        CK(km->keys("split") == QList<QKeySequence>{K("Ctrl+K")});
        km = load("string instead of array", R"({"keys":{"split":"Ctrl+K"}})");
        CK(!km->keys("split").isEmpty());
        km = load("empty key string", R"({"keys":{"split":[""]}})");
        CK(km->keys("split") == QList<QKeySequence>{K("Ctrl+B")});
        km = load("explicit empty list unbinds", R"({"keys":{"split":[]}})");
        CK(km->keys("split").isEmpty() && km->custom("split"));
        km = load("number in array", R"({"keys":{"split":[5, null, true]}})");
        CK(km->keys("split") == QList<QKeySequence>{K("Ctrl+B")});
        km = load("UTF-8 BOM", QByteArray("\xEF\xBB\xBF") + R"({"keys":{"split":["Ctrl+K"]}})");
        CK(km->keys("split") == QList<QKeySequence>{K("Ctrl+K")});
        km = load("lower case key", R"({"keys":{"split":["ctrl+k"]}})");
        CK(km->keys("split") == QList<QKeySequence>{K("Ctrl+K")});
        km = load("key of another command", R"({"keys":{"freeze":["Ctrl+B"]}})");
        CK(noDuplicates(*km));
        km = load("two commands, one key", R"({"keys":{"freeze":["Ctrl+K"],"detach":["Ctrl+K"]}})");
        CK(noDuplicates(*km));
        km = load("same key twice in one list", R"({"keys":{"freeze":["Ctrl+K","Ctrl+K"]}})");
        CK(km->keys("freeze").size() == 1);
        km = load("custom key equals default of a rebound command", R"({"keys":{"split":["Ctrl+K"],"freeze":["Ctrl+B"]}})");
        CK(noDuplicates(*km));
        km = load("classic preset with changes", R"({"preset":"FrameDeck classic","keys":{"marker":["Ctrl+M"]}})");
        CK(km->preset() == Keymap::kClassic && km->keys("split") == QList<QKeySequence>{K("S")} && km->keys("marker") == QList<QKeySequence>{K("Ctrl+M")});
        km = load("classic preset, a key equal to the classic default", R"({"preset":"FrameDeck classic","keys":{"split":["S"]}})");
        CK(!km->custom("split"));
    }

    ctx = "round trip of every command";
    {
        const QString d = dirFor("round");
        Keymap km(d);
        int n = 0;
        const Qt::KeyboardModifiers mods[] = {Qt::ControlModifier | Qt::AltModifier, Qt::MetaModifier, Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier,
                                               Qt::MetaModifier | Qt::ControlModifier, Qt::MetaModifier | Qt::AltModifier};
        for (const KeyCmd& c : Keymap::commands()) {
            const QKeySequence ks(QKeyCombination(mods[n / 26], Qt::Key(Qt::Key_A + n % 26)));
            km.setKeys(c.id, {ks});
            ++n;
        }
        Keymap again(d);
        for (const KeyCmd& c : Keymap::commands()) CK(again.keys(c.id) == km.keys(c.id));
        km.resetAll();
        CK(!QFile::exists(d + "/cache/keys.json"));
    }

    ctx = "preset round trip";
    {
        const QString d = dirFor("preset");
        {
            Keymap km(d);
            km.setKeys("marker", {K("Ctrl+M")});
            km.setPreset(Keymap::kClassic);
            CK(!km.custom("marker"));
        }
        Keymap again(d);
        CK(again.preset() == Keymap::kClassic && again.keys("split") == QList<QKeySequence>{K("S")} && !again.custom("marker"));
        again.setKeys("split", {K("Ctrl+K")});
        Keymap third(d);
        CK(third.preset() == Keymap::kClassic && third.keys("split") == QList<QKeySequence>{K("Ctrl+K")});
        third.setPreset("no such preset");
        CK(third.preset() == Keymap::kClassic && third.keys("split") == QList<QKeySequence>{K("Ctrl+K")});
        third.setKeys("nope", {K("Ctrl+K")});
        CK(!third.custom("nope"));
        third.setPreset(Keymap::kCapCut);
        CK(!QFile::exists(d + "/cache/keys.json") && Keymap(d).preset() == Keymap::kCapCut);
    }

    ctx = "selecting the current preset again keeps the user's keys";
    {
        Keymap km(dirFor("same"));
        km.setKeys("split", {K("Ctrl+K")});
        km.setPreset(km.preset());
        CK(km.custom("split"));
    }

    ctx = "unwritable cache folder";
    {
        const QString d = dirFor("blocked");
        QDir().mkpath(d);
        QFile f(d + "/cache");
        f.open(QIODevice::WriteOnly);                            // a file where the folder should be
        f.close();
        Keymap km(d);
        km.setKeys("split", {K("Ctrl+K")});
        CK(km.keys("split") == QList<QKeySequence>{K("Ctrl+K")});
    }

    ctx = "conflict";
    {
        Keymap km(dirFor("conflict"));
        CK(km.conflict("split", K("Ctrl+Shift+Z")) == "redo" && km.conflict("redo", K("Ctrl+Y")).isEmpty());
        CK(km.conflict("nope", K("Q")) == "trimLeft");
        CK(km.conflict("split", QKeySequence()).isEmpty());
    }
}

static void projectTests() {
    ctx = "range in the project file";
    Timeline t = fixture();
    t.rangeIn = 1.25;
    Timeline back;
    QString err;
    CK(fromJson(toJson(t), back, &err));
    NR(back.rangeIn, 1.25); NR(back.rangeOut, -1);
    t.rangeOut = 4;
    CK(fromJson(toJson(t), back, &err));
    NR(back.rangeIn, 1.25); NR(back.rangeOut, 4);
    t.rangeIn = 0; t.rangeOut = -1;
    CK(fromJson(toJson(t), back, &err));
    NR(back.rangeIn, 0);
    QJsonObject o = toJson(fixture());
    CK(fromJson(o, back, &err));
    NR(back.rangeIn, -1); NR(back.rangeOut, -1);
    o["rangeIn"] = "abc";
    CK(!fromJson(o, back, &err));
    o["rangeIn"] = 5; o["rangeOut"] = 2;                        // out before in
    const bool ok = fromJson(o, back, &err);
    CK(!ok || back.rangeOut < 0 || back.rangeIn < 0 || back.rangeOut > back.rangeIn);
    o["rangeIn"] = -3; o["rangeOut"] = 1e300;
    if (fromJson(o, back, &err)) CK(back.rangeOut <= 1e9);
}

static void commandTests(Rig& r) {
    const double f = 1.0 / 30;
    auto key = [&](Qt::Key k, Qt::KeyboardModifiers m = {}) { return [&r, k, m] { r.press(k, m); }; };
    const Timeline F = fixture();

    // --- empty timeline: nothing crashes, nothing is recorded
    for (auto [k, m] : std::initializer_list<std::pair<Qt::Key, Qt::KeyboardModifiers>>{
             {Qt::Key_Q, {}}, {Qt::Key_W, {}}, {Qt::Key_B, Qt::ControlModifier}, {Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier},
             {Qt::Key_Left, Qt::AltModifier}, {Qt::Key_Right, Qt::AltModifier}, {Qt::Key_Up, Qt::ControlModifier}, {Qt::Key_Down, Qt::ControlModifier},
             {Qt::Key_BracketLeft, {}}, {Qt::Key_BracketRight, {}}, {Qt::Key_X, Qt::ShiftModifier}, {Qt::Key_X, Qt::AltModifier},
             {Qt::Key_Period, Qt::ControlModifier}, {Qt::Key_Comma, Qt::ControlModifier}, {Qt::Key_R, {}}, {Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier},
             {Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier}, {Qt::Key_J, Qt::AltModifier}, {Qt::Key_L, Qt::AltModifier}, {Qt::Key_Delete, {}}, {Qt::Key_Backspace, {}},
             {Qt::Key_Delete, Qt::ShiftModifier}, {Qt::Key_X, Qt::ControlModifier}, {Qt::Key_C, Qt::ControlModifier}, {Qt::Key_D, Qt::ControlModifier},
             {Qt::Key_Home, {}}, {Qt::Key_End, {}}, {Qt::Key_Up, {}}, {Qt::Key_Down, {}}, {Qt::Key_Left, {}}, {Qt::Key_Right, {}},
             {Qt::Key_M, Qt::ShiftModifier}, {Qt::Key_M, Qt::AltModifier | Qt::ShiftModifier}, {Qt::Key_X, Qt::ControlModifier | Qt::ShiftModifier},
             {Qt::Key_Z, Qt::ControlModifier}, {Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier}, {Qt::Key_K, {}}, {Qt::Key_J, {}}, {Qt::Key_Z, Qt::ShiftModifier}})
        r.go(qPrintable(QString("empty timeline, key %1+%2").arg(int(k)).arg(int(m))), Timeline(), {}, 0, false, key(k, m));
    r.go("empty timeline: V cannot start a shuttle forward past the end", Timeline(), {}, 0, false, key(Qt::Key_L));
    r.press(Qt::Key_K);
    r.go("empty timeline: I (there is no room for a start point)", Timeline(), {}, 0, false, key(Qt::Key_I));

    // --- Q / W
    r.go("Q inside a Main clip", F, {}, 3.0, true, key(Qt::Key_Q), [&](const Timeline& t) {
        NR(t.clips[1].start, 2.5); NR(t.clips[1].in, 0.5); NR(t.clips[2].start, 4.5); CK(t.clips.size() == F.clips.size());
    });
    r.go("Q exactly on a cut", F, {}, 2.5, false, key(Qt::Key_Q));
    r.go("W exactly on a cut", F, {}, 2.5, false, key(Qt::Key_W));
    r.go("Q at the start of the timeline", F, {}, 0, false, key(Qt::Key_Q));
    {
        ctx = "a cut less than a frame from the edge is refused with a toast";
        const auto toasts = [&] { return int(r.w.findChildren<QWidget*>("toast").size()); };
        for (auto [k, m] : std::initializer_list<std::pair<Qt::Key, Qt::KeyboardModifiers>>{
                 {Qt::Key_Q, {}}, {Qt::Key_W, {}}, {Qt::Key_B, Qt::ControlModifier}, {Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier}}) {
            Timeline one; one.clips.push_back(vid(2.5, 0, 0));
            r.load(one, {}, 0.5 * f);
            const int n = toasts();
            const QByteArray before = snapshot(r.tl);
            r.press(k, m);
            CK(snapshot(r.tl) == before && r.undos() == 0 && toasts() == n + 1);
        }
        r.go("Q one frame from the edge", F, {}, 2.5 + f, true, key(Qt::Key_Q));
        r.go("W one frame from the edge", F, {}, 5.0 - f, true, key(Qt::Key_W));
    }
    r.go("W at the end of the timeline", F, {}, 99, false, key(Qt::Key_W));
    r.go("Q past the last clip", Timeline(), {}, 99, false, key(Qt::Key_Q));
    r.go("Q on a locked Main track", locked(F, 0), {}, 3.0, false, key(Qt::Key_Q));
    r.go("Q on a selected clip of a locked track", locked(F, 1), {3}, 2.0, false, key(Qt::Key_Q));
    r.go("Q, selection outside the playhead", F, {3}, 0.2, false, key(Qt::Key_Q));
    {
        Timeline t = F; t.magnetMain = false;
        r.go("Q, magnet off: the later clips stay", t, {}, 3.0, true, key(Qt::Key_Q), [&](const Timeline& x) {
            NR(x.clips[1].start, 3.0); NR(x.clips[2].start, 5.0); NR(x.clips[1].length(), 2.0);
        });
        r.go("W, magnet off: a gap stays", t, {}, 3.0, true, key(Qt::Key_W), [&](const Timeline& x) { NR(x.clips[1].end(), 3.0); NR(x.clips[2].start, 5.0); });
    }
    r.go("W, magnet on: the gap closes", F, {}, 3.0, true, key(Qt::Key_W), [&](const Timeline& x) { NR(x.clips[1].end(), 3.0); NR(x.clips[2].start, 3.0); });
    r.go("Q, two tracks selected", F, {1, 3}, 3.0, true, key(Qt::Key_Q), [&](const Timeline& x) {
        NR(x.clips[3].start, 2.5); NR(x.clips[3].end(), 3.0); NR(x.clips[1].start, 2.5);   // linkage: the overlay follows NR(x.clips[1].length(), 2.0);
    });
    r.go("W, selection where only one clip is under the playhead", F, {1, 2}, 3.0, true, key(Qt::Key_W), [&](const Timeline& x) { NR(x.clips[2].start, 3.0); NR(x.clips[2].length(), 2.5); });
    r.go("Q on a selected audio clip", F, {5}, 2.0, true, key(Qt::Key_Q), [&](const Timeline& x) { NR(x.clips[5].start, 2.0); NR(x.clips[5].in, 2.0); });
    r.go("W on a selected text clip", F, {4}, 2.0, true, key(Qt::Key_W), [&](const Timeline& x) { NR(x.clips[4].length(), 1.5); });
    {
        Timeline t = F;
        for (double u : {0.4, 1.2, 2.0}) { Keyframe k; k.t = u; k.tf.x = u; t.clips[3].keys.push_back(k); }
        r.go("Q on a keyframed overlay clip", t, {3}, 2.0, true, key(Qt::Key_Q), [&](const Timeline& x) {
            keysSane(x.clips[3]);
            for (double u : {2.0, 2.5, 3.2}) NR(x.clips[3].tfAt(u).x, t.clips[3].tfAt(u).x);
        });
        r.go("W on a keyframed overlay clip", t, {3}, 2.0, true, key(Qt::Key_W), [&](const Timeline& x) {
            keysSane(x.clips[3]);
            for (double u : {1.0, 1.5, 1.99}) NR(x.clips[3].tfAt(u).x, t.clips[3].tfAt(u).x);
        });
        Timeline sp = F; sp.clips[1].speed = 2; sp.clips[1].out = 2.5; sp.clips[2].start = 3.75;
        r.go("Q on a double speed clip", sp, {}, 3.0, true, key(Qt::Key_Q), [&](const Timeline& x) { NR(x.clips[1].in, sp.clips[1].srcAt(3.0)); NR(x.clips[1].end(), 3.25); });
    }
    {
        Timeline t = F; t.clips[1].reversed = true; t.clips[1].transition = Transition::Crossfade; t.clips[1].anim.in = Anim::Fade;
        r.go("Q on a reversed clip with transition", t, {}, 3.0, true, key(Qt::Key_Q), [&](const Timeline& x) {
            NR(x.clips[1].out, t.clips[1].origAt(3.0)); CK(x.clips[1].transition == Transition::Crossfade && x.clips[1].anim.in == Anim::Fade);
        });
    }

    // --- Ctrl+Shift+B
    r.go("split all on a cut", F, {}, 2.5, true, key(Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier), [&](const Timeline& x) { CK(x.clips.size() == F.clips.size() + 3); });
    r.go("split all past the end", F, {}, 99, false, key(Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier));
    r.go("split all at 0", F, {}, 0, false, key(Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier));
    {
        Timeline t = F;
        for (int i = 0; i < 5; ++i) t.tracks[i].locked = true;
        r.go("split all, every track locked", t, {}, 3.0, false, key(Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier));
        t = F; t.tracks[3].locked = true; t.tracks[0].locked = true;
        r.go("split all, two locked", t, {}, 3.0, true, key(Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier), [&](const Timeline& x) { CK(x.clips.size() == F.clips.size() + 2); });
        t = F; t.tracks[1].hidden = true;
        r.go("split all with a hidden track", t, {}, 3.0, true, key(Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier), [&](const Timeline& x) { CK(x.clips.size() == F.clips.size() + 4); });
        t = F; t.magnetMain = false;
        r.go("split all, magnet off", t, {}, 3.0, true, key(Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier));
    }

    // --- blade
    {
        ctx = "blade";
        r.load(F);
        r.press(Qt::Key_B);
        CK(r.tv->blade());
        auto click = [&](double t, int track, Qt::KeyboardModifiers m = {}) { QTest::mouseClick(r.tv, Qt::LeftButton, m, QPoint(int(r.tv->tToX(t)), r.tv->rowY(track) + TimelineView::H / 2)); };
        const QByteArray before = snapshot(r.tl);
        click(2.0, 3); CK(r.tl.clips.size() == 7 && r.undos() == 1);
        r.press(Qt::Key_Z, Qt::ControlModifier);
        CK(snapshot(r.tl) == before);
        r.load(locked(F, 0)); r.press(Qt::Key_B);
        click(2.0, 0); CK(r.tl.clips.size() == F.clips.size() && r.undos() == 0);
        r.load(F); r.press(Qt::Key_B);
        click(6.0, 1); CK(r.tl.clips.size() == F.clips.size() && r.undos() == 0);       // empty space on a track
        r.load(F); r.press(Qt::Key_B);
        const int toasts = int(r.w.findChildren<QWidget*>("toast").size());
        click(0.01, 0); CK(r.tl.clips.size() == F.clips.size() && r.undos() == 0 && int(r.w.findChildren<QWidget*>("toast").size()) == toasts + 1);
        r.load(F); r.press(Qt::Key_B);
        r.tv->setSnap(false);
        ctx = "blade: undo restores blade-free selection";
        r.press(Qt::Key_Escape); CK(!r.tv->blade());
        ctx = "blade: B twice stays in blade mode";
        r.press(Qt::Key_B); r.press(Qt::Key_B); CK(r.tv->blade());
        r.press(Qt::Key_A); CK(!r.tv->blade());
        ctx = "blade: a drag in blade mode does not move clips";
        r.load(F); r.press(Qt::Key_B);
        QTest::mousePress(r.tv, Qt::LeftButton, {}, QPoint(int(r.tv->tToX(3.0)), r.tv->rowY(1) + 20));
        QTest::mouseMove(r.tv, QPoint(int(r.tv->tToX(4.0)), r.tv->rowY(1) + 20));
        QTest::mouseRelease(r.tv, Qt::LeftButton, {}, QPoint(int(r.tv->tToX(4.0)), r.tv->rowY(1) + 20));
        CK(r.undos() <= 1);
        r.press(Qt::Key_A);
    }

    // --- Alt + arrows
    r.go("nudge forward", F, {3}, 0, true, key(Qt::Key_Right, Qt::AltModifier), [&](const Timeline& x) { NR(x.clips[3].start, 1.0 + f); });
    r.go("nudge back", F, {3}, 0, true, key(Qt::Key_Left, Qt::AltModifier), [&](const Timeline& x) { NR(x.clips[3].start, 1.0 - f); });
    r.go("nudge back at 0", F, {5}, 0, false, key(Qt::Key_Left, Qt::AltModifier));
    r.go("nudge nothing selected", F, {}, 0, false, key(Qt::Key_Right, Qt::AltModifier));
    r.go("nudge a Main clip with the magnet on", F, {1}, 0, false, key(Qt::Key_Right, Qt::AltModifier));
    r.go("nudge a locked clip", locked(F, 1), {3}, 0, false, key(Qt::Key_Right, Qt::AltModifier));
    {
        Timeline t = F; t.magnetMain = false;
        r.go("nudge a touching Main clip into its neighbour", t, {1}, 0, false, key(Qt::Key_Right, Qt::AltModifier));
        t.clips[1].start = 3.0; t.clips[2].start = 6.0;
        r.go("nudge a Main clip with room, magnet off", t, {1}, 0, true, key(Qt::Key_Right, Qt::AltModifier), [&](const Timeline& x) { NR(x.clips[1].start, 3.0 + f); });
        Timeline o = F; o.clips.push_back(vid(2, 3.5, 1));
        r.go("nudge an overlay clip into the next one", o, {3}, 0, false, key(Qt::Key_Right, Qt::AltModifier));
        r.go("nudge an overlay clip away from the next one", o, {3}, 0, true, key(Qt::Key_Left, Qt::AltModifier));
        r.go("nudge both touching overlay clips together", o, {3, 6}, 0, true, key(Qt::Key_Right, Qt::AltModifier), [&](const Timeline& x) { NR(x.clips[3].start, 1.0 + f); NR(x.clips[6].start, 3.5 + f); });
        Timeline s = F; s.clips[3].start = 0.01;
        r.go("nudge back by less than a frame", s, {3}, 0, true, key(Qt::Key_Left, Qt::AltModifier), [&](const Timeline& x) { NR(x.clips[3].start, 0); });
        Timeline z = F; z.fps = 24;
        r.go("nudge at 24 fps", z, {3}, 0, true, key(Qt::Key_Right, Qt::AltModifier), [&](const Timeline& x) { NR(x.clips[3].start, 1.0 + 1.0 / 24); });
    }
    r.go("nudge a group over tracks", F, {3, 4, 5}, 0, true, key(Qt::Key_Right, Qt::AltModifier), [&](const Timeline& x) { NR(x.clips[3].start, 1.0 + f); NR(x.clips[4].start, 0.5 + f); NR(x.clips[5].start, f); });
    r.go("nudge a group where one is at 0", F, {3, 5}, 0, false, key(Qt::Key_Left, Qt::AltModifier), [&](const Timeline&) {});
    {
        Timeline t = F; t.magnetMain = false; t.clips[1].start = 2.5 + 1e-7;
        r.go("nudge, clip start with float noise", t, {3}, 0, true, key(Qt::Key_Right, Qt::AltModifier));
    }

    // --- Ctrl + Up / Down
    r.go("up into an occupied row", F, {3}, 0, false, key(Qt::Key_Up, Qt::ControlModifier));
    r.go("down from the first overlay into Main", F, {3}, 0, true, key(Qt::Key_Down, Qt::ControlModifier), [&](const Timeline& x) {
        CK(x.clips[3].track == 0);
        std::vector<Clip> m;
        for (const Clip& c : x.clips) if (c.track == 0) m.push_back(c);
        std::sort(m.begin(), m.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
        double end = 0;
        for (const Clip& c : m) { NR(c.start, end); end += c.length(); }
    });
    r.go("up from Main", F, {2}, 0, true, key(Qt::Key_Up, Qt::ControlModifier), [&](const Timeline& x) { CK(x.clips[2].track == 1); NR(x.clips[1].end(), 5.0); });
    r.go("down from Main stays: next row is audio", F, {2}, 0, false, key(Qt::Key_Down, Qt::ControlModifier));
    r.go("audio up stays: row above is video", F, {5}, 0, false, key(Qt::Key_Up, Qt::ControlModifier));
    r.go("audio down", F, {5}, 0, true, key(Qt::Key_Down, Qt::ControlModifier), [&](const Timeline& x) { CK(x.clips[5].track == 4); });
    r.go("group with an unmovable member", F, {2, 5}, 0, false, key(Qt::Key_Up, Qt::ControlModifier));
    r.go("top row up", F, {4}, 0, false, key(Qt::Key_Up, Qt::ControlModifier));
    r.go("destination locked", locked(F, 2), {3}, 0, false, key(Qt::Key_Up, Qt::ControlModifier));
    r.go("source locked", locked(F, 1), {3}, 0, false, key(Qt::Key_Down, Qt::ControlModifier));
    r.go("nothing selected", F, {}, 0, false, key(Qt::Key_Up, Qt::ControlModifier));
    {
        Timeline t = F; t.magnetMain = false;
        r.go("down into Main over a clip, magnet off", t, {3}, 0, false, key(Qt::Key_Down, Qt::ControlModifier));
        Timeline u = F; u.clips[4].track = 1; u.clips[3].start = 5;
        r.go("overlay up to a free row", u, {3}, 0, true, key(Qt::Key_Up, Qt::ControlModifier), [&](const Timeline& x) { CK(x.clips[3].track == 2); });
    }
    {
        Timeline t = F; t.tracks.push_back({TrackKind::Audio}); t.tracks.push_back({TrackKind::Visual});
        r.go("up with a new top video track", t, {4}, 0, true, key(Qt::Key_Up, Qt::ControlModifier), [&](const Timeline& x) { CK(x.clips[4].track == 6); });
        t.tracks[6].hidden = true;
        r.go("up onto a hidden track", t, {4}, 0, true, key(Qt::Key_Up, Qt::ControlModifier));
        Timeline m = F; m.clips.erase(m.clips.begin() + 5);
        r.go("two clips on two tracks, both up", m, {3, 1}, 0, false, key(Qt::Key_Up, Qt::ControlModifier));
    }

    // --- [ ] Shift+X Alt+X
    r.go("] on the last clip", F, {2}, 0, false, key(Qt::Key_BracketRight));
    {
        ctx = "[ ] selection";
        r.load(F, {1}); r.press(Qt::Key_BracketRight); CK(r.tv->selection() == std::vector<int>{2});
        r.load(F, {1}); r.press(Qt::Key_BracketLeft); CK(r.tv->selection() == std::vector<int>{0});
        r.load(F, {0}); r.press(Qt::Key_BracketLeft); CK(r.tv->selection() == std::vector<int>{0});
        r.load(F, {}, 3.0); r.press(Qt::Key_BracketRight); CK(r.tv->selection().size() == 1);
        r.load(locked(F, 0), {}, 3.0); r.press(Qt::Key_BracketRight);
        CK(r.tv->selection().empty());                                                       // a locked clip cannot be selected
        Timeline a; a.clips.push_back(Clip::media(ClipKind::Audio, mediaPath(), 4, 0, 3));
        r.load(a, {}, 1.0); r.press(Qt::Key_BracketRight);
        CK(r.tv->selection() == std::vector<int>{0});                                         // an audio clip under the playhead
        r.load(F, {}, 99); r.press(Qt::Key_BracketLeft); CK(r.tv->selection().empty());
        r.load(F, {1}); CK(r.undos() == 0);
        r.press(Qt::Key_BracketRight); CK(r.undos() == 0);
        Timeline h = F; h.tracks[0].hidden = true;
        r.load(h, {}, 3.0); r.press(Qt::Key_BracketRight); CK(r.tv->selection().size() <= 1);
        r.load(F, {}, 3.0); r.press(Qt::Key_X, Qt::ShiftModifier);
        CK(r.tv->selection() == (std::vector<int>{1, 3, 4, 5}));
        r.load(F, {}, 2.5); r.press(Qt::Key_X, Qt::ShiftModifier);
        CK(r.tv->selection() == (std::vector<int>{1, 3, 4, 5}));
        r.load(F, {}, 99); r.press(Qt::Key_X, Qt::ShiftModifier); CK(r.tv->selection().empty());
        r.load(locked(F, 0), {}, 3.0); r.press(Qt::Key_X, Qt::ShiftModifier);
        CK(r.tv->selection() == (std::vector<int>{3, 4, 5}));
        r.load(F, {1, 3}, 3.0); r.press(Qt::Key_X, Qt::AltModifier);
        CK(r.tv->selection().empty() && r.undos() == 0);
        r.load(F, {1, 3}); r.press(Qt::Key_A, Qt::ControlModifier); CK(r.tv->selection().size() == 6);
        r.load(locked(F, 3), {}); r.press(Qt::Key_A, Qt::ControlModifier); CK(r.tv->selection().size() == 5);
        r.load(F, {1}); r.press(Qt::Key_Delete);
        CK(r.tl.clips.size() == 5 && r.undos() == 1);
        r.load(F, {1}); r.press(Qt::Key_Backspace);
        CK(r.tl.clips.size() == 5 && r.undos() == 1);
        r.press(Qt::Key_Z, Qt::ControlModifier); CK(r.tl.clips.size() == 6);
        r.press(Qt::Key_Y, Qt::ControlModifier); CK(r.tl.clips.size() == 5);
        r.press(Qt::Key_Z, Qt::ControlModifier); r.press(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier); CK(r.tl.clips.size() == 5);
    }

    // --- range
    r.go("I", F, {}, 1.0, true, key(Qt::Key_I), [&](const Timeline& x) { NR(x.rangeIn, 1.0); NR(x.rangeOut, -1); });
    r.go("O", F, {}, 3.0, true, key(Qt::Key_O), [&](const Timeline& x) { NR(x.rangeOut, 3.0); });
    r.go("O at 0", F, {}, 0, false, key(Qt::Key_O));
    r.go("I at the end", F, {}, 99, false, key(Qt::Key_I));
    r.go("O at the end", F, {}, 99, true, key(Qt::Key_O));
    {
        Timeline t = F; t.rangeIn = 2; t.rangeOut = 4;
        r.go("O before I", t, {}, 1.0, false, key(Qt::Key_O));
        r.go("O on I", t, {}, 2.0, false, key(Qt::Key_O));
        r.go("I after O", t, {}, 5.0, false, key(Qt::Key_I));
        r.go("I on O", t, {}, 4.0, false, key(Qt::Key_I));
        r.go("I on I again", t, {}, 2.0, false, key(Qt::Key_I));
        r.go("O on O again", t, {}, 4.0, false, key(Qt::Key_O));
        r.go("I moves", t, {}, 1.0, true, key(Qt::Key_I), [&](const Timeline& x) { NR(x.rangeIn, 1.0); NR(x.rangeOut, 4); });
        r.go("clear", t, {}, 0, true, key(Qt::Key_X, Qt::ControlModifier | Qt::ShiftModifier), [&](const Timeline& x) { NR(x.rangeIn, -1); NR(x.rangeOut, -1); });
        r.go("clear without range", F, {}, 0, false, key(Qt::Key_X, Qt::ControlModifier | Qt::ShiftModifier));
        Timeline o = F; o.rangeIn = 0;
        r.go("I at 0 then clear", o, {}, 0, true, key(Qt::Key_X, Qt::ControlModifier | Qt::ShiftModifier));
        ctx = "range shrinks with the timeline";
        r.load(t, {2, 1, 0});
        r.press(Qt::Key_Delete);
        r.press(Qt::Key_Delete);
        r.tv->setSelected(0); r.press(Qt::Key_Delete);
        r.tv->setSelected(0); r.press(Qt::Key_Delete);
        auto [lo, hi] = r.tv->range();
        CK(hi >= lo);
        ctx = "range, Escape and A keep the range";
        r.load(t); r.press(Qt::Key_Escape); r.press(Qt::Key_A); CK(r.tl.rangeIn == 2 && r.undos() == 0);
    }
    ctx = "range survives undo of an edit";
    {
        r.load(F, {}, 1.0); r.press(Qt::Key_I);
        A::seek(r.w, 3.0); r.press(Qt::Key_O);
        r.tv->setSelected(2); r.press(Qt::Key_Delete);
        NR(r.tl.rangeIn, 1.0); NR(r.tl.rangeOut, 3.0);
        r.press(Qt::Key_Z, Qt::ControlModifier); NR(r.tl.rangeIn, 1.0); NR(r.tl.rangeOut, 3.0);
        r.press(Qt::Key_Z, Qt::ControlModifier); NR(r.tl.rangeOut, -1);
        r.press(Qt::Key_Z, Qt::ControlModifier); NR(r.tl.rangeIn, -1);
    }

    // --- volume
    r.go("volume up", F, {0}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) { NR(x.clips[0].volume, std::pow(10, 0.1 / 20.0)); });
    r.go("volume down", F, {0}, 0, true, key(Qt::Key_Comma, Qt::ControlModifier), [&](const Timeline& x) { NR(x.clips[0].volume, std::pow(10, -0.1 / 20.0)); });
    r.go("volume on a text clip", F, {4}, 0, false, key(Qt::Key_Period, Qt::ControlModifier));
    r.go("volume on a locked clip", locked(F, 0), {0}, 0, false, key(Qt::Key_Period, Qt::ControlModifier));
    r.go("volume up at 2.0", [&] { Timeline t = F; t.clips[0].volume = 2; return t; }(), {0}, 0, false, key(Qt::Key_Period, Qt::ControlModifier));
    r.go("volume down at 0", [&] { Timeline t = F; t.clips[0].volume = 0; return t; }(), {0}, 0, false, key(Qt::Key_Comma, Qt::ControlModifier));
    r.go("volume up from 0", [&] { Timeline t = F; t.clips[0].volume = 0; return t; }(), {0}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) { CK(x.clips[0].volume > 0); });
    r.go("volume up near 2.0 clamps", [&] { Timeline t = F; t.clips[0].volume = 1.99; return t; }(), {0}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) { NR(x.clips[0].volume, 2.0); });
    r.go("volume, text and video selected", F, {0, 4}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) { NR(x.clips[4].volume, 1); });
    r.go("volume on audio and video", F, {0, 5}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) { NR(x.clips[5].volume, std::pow(10, 0.1 / 20.0)); });
    {
        Timeline t = F;
        for (double u : {0.5, 1.5}) { Keyframe k; k.t = u; k.volume = u == 0.5 ? 0.5 : 1.9; t.clips[0].keys.push_back(k); }
        r.go("volume on a keyframed clip", t, {0}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) {
            CK(x.clips[0].keys[0].volume > 0.5 && x.clips[0].keys[1].volume <= 2.0 + 1e-9);
        });
        Timeline m = F; m.clips[0].muted = true;
        r.go("volume on a muted clip", m, {0}, 0, true, key(Qt::Key_Period, Qt::ControlModifier));
        Timeline v; v.clips.push_back(Clip::media(ClipKind::Image, "x.png", 0, 0, 0));
        r.go("volume on an image", v, {0}, 0, false, key(Qt::Key_Period, Qt::ControlModifier));
    }

    // --- rotate and reset
    r.go("rotate a video clip", F, {0}, 0, true, key(Qt::Key_R), [&](const Timeline& x) { NR(x.clips[0].tf.rotation, 90); });
    r.go("rotate a text clip", F, {4}, 0, true, key(Qt::Key_R), [&](const Timeline& x) { NR(x.clips[4].tf.rotation, 90); });
    r.go("rotate an audio clip", F, {5}, 0, false, key(Qt::Key_R));
    r.go("rotate a locked clip", locked(F, 0), {0}, 0, false, key(Qt::Key_R));
    r.go("rotate nothing", F, {}, 0, false, key(Qt::Key_R));
    r.go("rotate audio and video", F, {0, 5}, 0, true, key(Qt::Key_R), [&](const Timeline& x) { NR(x.clips[0].tf.rotation, 90); });
    r.go("rotate from 180", [&] { Timeline t = F; t.clips[0].tf.rotation = 180; return t; }(), {0}, 0, true, key(Qt::Key_R), [&](const Timeline& x) { NR(x.clips[0].tf.rotation, -90); });
    r.go("rotate from -180", [&] { Timeline t = F; t.clips[0].tf.rotation = -180; return t; }(), {0}, 0, true, key(Qt::Key_R), [&](const Timeline& x) { NR(x.clips[0].tf.rotation, -90); });
    r.go("rotate from 200 (hand-edited file)", [&] { Timeline t = F; t.clips[0].tf.rotation = 200; return t; }(), {0}, 0, true, key(Qt::Key_R), [&](const Timeline& x) {
        CK(x.clips[0].tf.rotation >= -180 && x.clips[0].tf.rotation <= 180);
    });
    {
        Timeline t = F;
        for (double u : {0.5, 1.5}) { Keyframe k; k.t = u; k.tf.rotation = u == 0.5 ? 180 : 0; t.clips[0].keys.push_back(k); }
        r.go("rotate a keyframed clip", t, {0}, 0, true, key(Qt::Key_R), [&](const Timeline& x) { NR(x.clips[0].keys[0].tf.rotation, -90); NR(x.clips[0].keys[1].tf.rotation, 90); });
        r.go("reset a keyframed clip", [&] { Timeline u = t; u.clips[0].keys[0].tf.scale = 2; return u; }(), {0}, 0, true, key(Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier), [&](const Timeline& x) {
            for (const Keyframe& k : x.clips[0].keys) { NR(k.tf.rotation, 0); NR(k.tf.scale, 1); }
        });
    }
    r.go("reset an untouched clip", F, {0}, 0, false, key(Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier));
    r.go("reset keeps crop and colour", [&] { Timeline t = F; t.clips[0].tf.scale = 2; t.clips[0].tf.cropL = 0.2; t.clips[0].color.brightness = 0.3; return t; }(), {0}, 0, true,
         key(Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier), [&](const Timeline& x) { NR(x.clips[0].tf.cropL, 0.2); NR(x.clips[0].color.brightness, 0.3); NR(x.clips[0].tf.scale, 1); });
    r.go("reset a locked clip", locked([&] { Timeline t = F; t.clips[0].tf.scale = 2; return t; }(), 0), {0}, 0, false, key(Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier));
    r.go("reset an audio clip with a transform", [&] { Timeline t = F; t.clips[5].tf.scale = 2; return t; }(), {5}, 0, false, key(Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier));

    // --- keyframes
    r.go("keyframe add", F, {0}, 1.0, true, key(Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier), [&](const Timeline& x) { CK(x.clips[0].keys.size() == 1); NR(x.clips[0].keys[0].t, 1.0); });
    r.go("keyframe outside the clip", F, {0}, 3.0, false, key(Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier));
    r.go("keyframe nothing selected", F, {}, 1.0, false, key(Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier));
    r.go("keyframe on a clip of a locked track", locked(F, 0), {}, 1.0, false, [&] { r.press(Qt::Key_BracketRight); r.press(Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier); });
    r.go("keyframe at the clip end", F, {0}, 2.5 - 1e-9, true, key(Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier), [&](const Timeline& x) { keysSane(x.clips[0]); });
    {
        Timeline t = F;
        for (double u : {0.5, 1.5}) { Keyframe k; k.t = u; k.tf.x = u; t.clips[0].keys.push_back(k); }
        r.go("keyframe remove", t, {0}, 0.5, true, key(Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier), [&](const Timeline& x) { CK(x.clips[0].keys.size() == 1); });
        r.go("keyframe remove within half a frame", t, {0}, 0.5 + 0.4 * f, true, key(Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier), [&](const Timeline& x) { CK(x.clips[0].keys.size() == 1); });
        r.go("keyframe between two", t, {0}, 1.0, true, key(Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier), [&](const Timeline& x) { CK(x.clips[0].keys.size() == 3); keysSane(x.clips[0]); NR(x.clips[0].keys[1].tf.x, 1.0); });
        Timeline one = F; { Keyframe k; k.t = 1; k.tf.x = 0.3; one.clips[0].keys.push_back(k); }
        r.go("remove the last keyframe keeps its value", one, {0}, 1.0, true, key(Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier), [&](const Timeline& x) { CK(x.clips[0].keys.empty()); NR(x.clips[0].tf.x, 0.3); });
        r.go("next keyframe with none ahead", t, {0}, 1.5, false, key(Qt::Key_L, Qt::AltModifier));
        r.go("previous keyframe with none behind", t, {0}, 0.5, false, key(Qt::Key_J, Qt::AltModifier));
        ctx = "next keyframe moves the playhead";
        r.load(t, {0}, 0.0); r.press(Qt::Key_L, Qt::AltModifier); NR(A::head(r.w), 0.5);
        r.press(Qt::Key_L, Qt::AltModifier); NR(A::head(r.w), 1.5);
        r.press(Qt::Key_L, Qt::AltModifier); NR(A::head(r.w), 1.5);
        r.press(Qt::Key_J, Qt::AltModifier); NR(A::head(r.w), 0.5);
        CK(r.undos() == 0);
        Timeline sp = F; sp.clips[1].speed = 2; sp.clips[1].out = 2.5; sp.clips[2].start = 3.75;
        r.go("keyframe on a speed 2 clip", sp, {1}, 3.0, true, key(Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier), [&](const Timeline& x) { NR(x.clips[1].keys[0].t, 0.5); });
    }

    // --- magnet and snap
    {
        ctx = "P and N";
        Timeline gap = F; gap.magnetMain = false; gap.clips[1].start = 3.0; gap.clips[2].start = 6.0;
        r.load(gap);
        CK(!r.tl.magnetMain && !A::magnet(r.w)->isChecked());
        r.press(Qt::Key_P);
        CK(r.tl.magnetMain && A::magnet(r.w)->isChecked());
        NR(r.tl.clips[1].start, 2.5); NR(r.tl.clips[2].start, 5.0);
        CK(r.undos() == 1);
        r.press(Qt::Key_Z, Qt::ControlModifier);
        NR(r.tl.clips[1].start, 3.0);
        CK(!r.tl.magnetMain == !A::magnet(r.w)->isChecked());
        {
            bool packed = true; double end = 0;
            for (const Clip& c : r.tl.clips) if (c.track == 0) { packed &= std::abs(c.start - end) < 1e-9; end += c.length(); }
            CK(!r.tl.magnetMain || packed);                                                  // magnet on means Main is packed
        }
        r.load(F);
        r.press(Qt::Key_P); r.press(Qt::Key_P);
        CK(r.tl.magnetMain && r.undos() == 0);
        r.press(Qt::Key_N); CK(!r.tv->snapping() && !r.w.findChild<QAction*>("snap")->isChecked());
        r.press(Qt::Key_N); CK(r.tv->snapping());
        r.press(Qt::Key_M); CK(r.tl.markers.size() == 1 && r.undos() == 1);
        r.press(Qt::Key_M); CK(r.tl.markers.size() == 1 && r.undos() == 1);
        A::seek(r.w, 3.0); r.press(Qt::Key_M); CK(r.tl.markers.size() == 2);
        r.press(Qt::Key_M, Qt::AltModifier); CK(r.tl.markers.size() == 2 && r.tl.markers[1].color == 1 && r.undos() == 3);
        A::seek(r.w, 0.0); r.press(Qt::Key_M, Qt::ShiftModifier); NR(A::head(r.w), 3.0);
        r.press(Qt::Key_M, Qt::ShiftModifier); NR(A::head(r.w), 3.0);
        r.press(Qt::Key_M, Qt::AltModifier | Qt::ShiftModifier); NR(A::head(r.w), 0.0);
        r.press(Qt::Key_M, Qt::AltModifier | Qt::ShiftModifier); NR(A::head(r.w), 0.0);
    }

    // --- slow zoom: in, out, none
    {
        r.go("slow zoom in", F, {0}, 1.0, true, key(Qt::Key_Z, Qt::AltModifier), [&](const Timeline& x) {
            CK(x.clips[0].keys.size() == 2); NR(x.clips[0].tfAt(0).scale, 1); NR(x.clips[0].tfAt(1.25).scale, 1.075); NR(x.clips[0].tfAt(2.5).scale, 1.15);
        });
        r.load(F, {0});
        r.press(Qt::Key_Z, Qt::AltModifier);
        r.press(Qt::Key_Z, Qt::AltModifier); NR(r.tl.clips[0].tfAt(0).scale, 1.15); NR(r.tl.clips[0].tfAt(2.5).scale, 1);
        r.press(Qt::Key_Z, Qt::AltModifier); CK(r.tl.clips[0].keys.empty()); NR(r.tl.clips[0].tf.scale, 1);
        r.go("slow zoom on a text clip", F, {4}, 1.0, false, key(Qt::Key_Z, Qt::AltModifier));
        Timeline own = F; own.clips[0].keys.resize(1);
        r.go("slow zoom leaves other keyframes alone", own, {0}, 1.0, false, key(Qt::Key_Z, Qt::AltModifier));
    }

    // --- subtitles and moved files through the window
    {
        const QString d = dirFor("files");
        QDir().mkpath(d + "/moved/deep");
        QFile f(d + "/s.srt");
        CK(f.open(QIODevice::WriteOnly)); f.write("1\n00:00:01,000 --> 00:00:02,000\nHi\n\n2\n00:00:03,000 --> 00:00:04,000\nThere\n"); f.close();
        const size_t n = F.clips.size();
        r.go("import subtitles", F, {}, 0, true, [&] { A::srt(r.w, d + "/s.srt"); }, [&](const Timeline& x) { CK(x.clips.size() == n + 2 && x.clips[n].text == "Hi" && x.tracks.size() == F.tracks.size() + 1); });
        r.go("import something else as subtitles", F, {}, 0, false, [&] { A::srt(r.w, mediaPath()); });
        const QString name = QFileInfo(mediaPath()).fileName();
        QFile::copy(mediaPath(), d + "/moved/deep/" + name);
        Timeline gone = F; for (Clip& c : gone.clips) if (!c.path.isEmpty()) c.path = "Q:/away/" + name;
        r.go("find moved files", gone, {}, 0, true, [&] { A::relink(r.w, {"Q:/away/" + name}, d); }, [&](const Timeline& x) { CK(QFileInfo::exists(x.clips[0].path) && x.clips[0].path == x.clips[5].path); });
        r.go("find moved files in the wrong folder", gone, {}, 0, false, [&] { A::relink(r.w, {"Q:/away/other.mp4"}, d); });
    }

    // --- scopes, meter and preferences
    {
        ctx = "scopes and preferences";
        r.load(F);
        auto* sc = r.w.findChild<QAction*>("scopes");
        CK(!sc->isChecked() && !A::scopes(r.w)->isVisible());
        r.press(Qt::Key_S, Qt::AltModifier); CK(sc->isChecked() && A::scopes(r.w)->isVisible() && Prefs::load(dataDir() + "/tmp/qa_keys_rig").scopes);
        r.press(Qt::Key_S, Qt::AltModifier); CK(!A::scopes(r.w)->isVisible());
        Prefs p; p.stepFrames = 10; p.photoSeconds = 2; p.meter = false;
        A::prefs(r.w, p);
        A::seek(r.w, 1.0); r.press(Qt::Key_Right, Qt::ShiftModifier); NR(A::head(r.w), 1.0 + 10 * f);
        NR(Clip::media(ClipKind::Image, "x.png", 0, 0, 0).length(), 2);
        CK(!r.w.findChild<QAction*>("meter")->isChecked());
        A::prefs(r.w, Prefs{});
        CK(r.undos() == 0);
    }

    // --- compound clips: open, change, back, save, undo
    {
        const Qt::KeyboardModifiers alt = Qt::AltModifier;
        r.go("compound clip", F, {1, 3}, 1.0, true, key(Qt::Key_G, alt), [&](const Timeline& x) { CK(x.clips.size() == F.clips.size() - 1 && x.clips.back().nested); });
        r.go("compound clip of a sound", F, {5}, 1.0, false, key(Qt::Key_G, alt));
        r.go("break something else", F, {0}, 1.0, false, key(Qt::Key_G, alt | Qt::ShiftModifier));
        ctx = "open a compound clip";
        Timeline t = F; t.linkMain = false;
        r.load(t, {1}, 3.0);
        r.press(Qt::Key_G, alt);
        const int at = int(r.tl.clips.size()) - 1;
        const QByteArray whole = snapshot(r.tl);
        CK(r.undos() == 1);
        auto* back = r.w.findChild<QPushButton*>("back");
        CK(!back->isVisible());
        const Clip c = r.tl.clips[at];
        QTest::mouseDClick(r.tv, Qt::LeftButton, {}, QPoint(int(r.tv->tToX(c.start + 1)), r.tv->rowY(c.track) + 20));
        CK(back->isVisible() && r.tl.clips.size() == 1 && r.undos() == 0);
        CK(snapshot(A::document(r.w)) == whole);                // looking changes nothing
        back->click();
        CK(!back->isVisible() && snapshot(r.tl) == whole && r.undos() == 1);
        A::enter(r.w, at);
        A::seek(r.w, 1.0);
        r.press(Qt::Key_W);                                     // 2.5 s long, now 1 s
        CK(r.undos() == 1);
        NR(r.tl.duration(), 1.0);
        const Timeline doc = A::document(r.w);
        NR(doc.clips[at].length(), 1.0); NR(doc.clips[1].start, 3.5);   // saved with the change, Main packed
        back->click();
        CK(snapshot(r.tl) == snapshot(doc) && r.undos() == 2);
        r.press(Qt::Key_Z, Qt::ControlModifier); CK(snapshot(r.tl) == whole);
        A::enter(r.w, at);
        r.press(Qt::Key_A, Qt::ControlModifier); r.press(Qt::Key_Delete);
        CK(r.tl.clips.empty());
        back->click();
        CK(int(r.tl.clips.size()) == at);                       // emptied: the clip is gone
        r.press(Qt::Key_Z, Qt::ControlModifier); CK(snapshot(r.tl) == whole);
        // leaving puts the playhead where the same picture is, also after a trim or another speed
        r.tl.clips[at].in = 1; r.tl.clips[at].speed = 1.5;
        A::seek(r.w, r.tl.clips[at].start + 0.5);
        A::enter(r.w, at); NR(A::head(r.w), 1.75);
        back->click(); NR(A::head(r.w), r.tl.clips[at].start + 0.5);
        // saved while inside: still saved after going back
        A::enter(r.w, at);
        A::seek(r.w, 1.0);
        r.press(Qt::Key_W);
        CK(A::save(r.w, dataDir() + "/tmp/qa_keys_rig/inside.fdproj") && !r.w.windowTitle().contains('*'));
        back->click();
        CK(!r.w.windowTitle().contains('*') && r.undos() > 0);
        r.tl.tracks[r.tl.clips[at].track].locked = true;
        A::enter(r.w, at);
        CK(!back->isVisible());                                 // locked: it does not open
        r.tl.tracks[r.tl.clips[at].track].locked = false;
        A::enter(r.w, at);
        A::reset(r.w, F);
        CK(!back->isVisible() && snapshot(r.tl) == snapshot(F));
    }

    // --- speed curve through the panel
    {
        ctx = "speed curve";
        r.load(F, {0}, 1.0);
        auto preset = [&] { return A::inspector(r.w)->findChild<QComboBox*>("curvePreset"); };
        CK(preset());
        preset()->setCurrentIndex(2);                           // Hero
        QCoreApplication::processEvents();
        CK(r.undos() == 1 && !r.tl.clips[0].curve.empty());
        NR(r.tl.clips[1].start, r.tl.clips[0].end());           // Main stays packed
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        CK(A::inspector(r.w)->findChild<QWidget*>("speedCurve"));
        A::inspector(r.w)->grab();
        // points closer together than a pixel stay in order when one is dragged
        {
            Clip& c = r.tl.clips[0];
            c.curve = {{c.in, 1}, {c.in + 0.001, 5}, {c.in + 0.002, 0.3}, {c.in + 0.003, 5}, {c.out, 1}};
            r.tv->setSelected(1); r.tv->setSelected(0);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            auto* e = A::inspector(r.w)->findChild<QWidget*>("speedCurve");
            const QPoint low(8, 8 + int((1 - std::log10(0.3)) / 2 * (e->height() - 16)));
            QTest::mousePress(e, Qt::LeftButton, {}, low);
            QTest::mouseMove(e, low + QPoint(12, 2));
            QTest::mouseRelease(e, Qt::LeftButton, {}, low + QPoint(12, 2));
            QCoreApplication::processEvents();
            Timeline again;
            CK(r.undos() == 2 && fromJson(toJson(r.tl), again, nullptr));
            r.press(Qt::Key_Z, Qt::ControlModifier);
            r.tv->setSelected(0);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        preset()->setCurrentIndex(0);
        QCoreApplication::processEvents();
        CK(r.tl.clips[0].curve.empty() && r.undos() == 2);
        NR(r.tl.clips[1].start, 2.5);
    }

    // --- preview axis, player zoom, keyframe panel
    {
        ctx = "preview axis";
        r.load(F, {0}, 1.0);
        QSignalSpy hover(r.tv, &TimelineView::hovered);
        const auto move = [&](double t) { QMouseEvent e(QEvent::MouseMove, QPointF(r.tv->tToX(t), 60), QPointF(r.tv->tToX(t), 60), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(r.tv, &e); };
        move(2.0);
        CK(hover.isEmpty());
        r.press(Qt::Key_S);
        move(3.0);
        CK(hover.size() == 1); NR(A::head(r.w), 1.0);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(r.tv, &leave);
        CK(hover.size() == 2 && hover[1][0].toDouble() == -1);
        r.press(Qt::Key_S);
        move(4.0);
        CK(hover.size() == 2);
        r.press(Qt::Key_S);
        move(4.0);
        r.press(Qt::Key_Space);
        QTest::qWait(60);
        QApplication::sendEvent(r.tv, &leave);                  // the mouse leaves while it plays
        r.press(Qt::Key_Space);
        CK(A::axis(r.w) < 0);
        r.press(Qt::Key_S);
        ctx = "keyframe panel";
        r.press(Qt::Key_K, Qt::AltModifier); CK(r.w.findChild<QComboBox*>("keyValue")->isVisible());
        r.press(Qt::Key_K, Qt::AltModifier); CK(!r.w.findChild<QComboBox*>("keyValue")->isVisible());
        r.press(Qt::Key_Z, Qt::AltModifier | Qt::ShiftModifier);
        CK(r.undos() == 0);
    }

    // --- linkage
    {
        ctx = "linkage switch";
        auto* link = r.w.findChild<QAction*>("linkage");
        r.load(F, {1}, 3.0);
        CK(r.tl.linkMain && link->isChecked());
        r.press(Qt::Key_QuoteLeft); CK(!r.tl.linkMain && !link->isChecked() && r.undos() == 0);
        r.press(Qt::Key_M);
        r.press(Qt::Key_QuoteLeft); CK(r.tl.linkMain);
        r.press(Qt::Key_QuoteLeft);
        r.press(Qt::Key_Z, Qt::ControlModifier); CK(!r.tl.linkMain && !link->isChecked());   // undo leaves the switch alone
        r.press(Qt::Key_AsciiTilde, Qt::ShiftModifier); CK(r.tl.linkMain && link->isChecked());
    }

    // --- copy / paste attributes
    {
        ctx = "copy and paste attributes";
        Timeline t = F;
        t.clips[0].fx.blur = 0.5; t.clips[0].tf.x = 0.2;
        const auto paste = [&](const std::function<void(AttributesDialog*)>& act) {
            bool seen = false;
            QTimer poll;
            QObject::connect(&poll, &QTimer::timeout, &r.w, [&] {
                if (auto* d = dynamic_cast<AttributesDialog*>(QApplication::activeModalWidget())) { seen = true; act(d); }
            });
            poll.start(20);
            r.press(Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
            r.w.activateWindow();
            CK(QTest::qWaitForWindowActive(&r.w));
            return seen;
        };
        r.load(t, {1});
        CK(!paste([](AttributesDialog* d) { d->reject(); }));       // nothing copied yet: a toast, no window
        r.load(t, {0});
        r.press(Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        r.tv->setSelected(1);
        CK(paste([](AttributesDialog* d) { d->reject(); }) && r.undos() == 0 && r.tl.clips[1].fx.blur == 0);
        CK(paste([](AttributesDialog* d) {
            for (auto* b : d->findChildren<QCheckBox*>()) if (b->text().startsWith("Position")) b->setChecked(false);
            d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        }));
        CK(r.undos() == 1 && r.tl.clips[1].fx.blur == 0.5 && r.tl.clips[1].tf.x == 0);
        CK(paste([](AttributesDialog* d) {                          // the choice is remembered; nothing ticked: nothing to paste
            for (auto* b : d->findChildren<QCheckBox*>()) { CK(b->isChecked() == !b->text().startsWith("Position")); b->setChecked(false); }
            CK(!d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->isEnabled());
            d->reject();
        }));
        r.press(Qt::Key_Z, Qt::ControlModifier); CK(r.tl.clips[1].fx.blur == 0);
    }

    // --- J K L
    {
        ctx = "shuttle";
        r.load(F, {}, 4.0);
        r.press(Qt::Key_J); NR(A::rate(r.w), -1);
        r.press(Qt::Key_J); NR(A::rate(r.w), -2);
        r.press(Qt::Key_J); r.press(Qt::Key_J); r.press(Qt::Key_J); NR(A::rate(r.w), -8);
        r.press(Qt::Key_K); NR(A::rate(r.w), 0);
        r.press(Qt::Key_K); NR(A::rate(r.w), 0);
        r.load(F, {}, 0.0);
        r.press(Qt::Key_J); QTest::qWait(150); NR(A::head(r.w), 0.0); NR(A::rate(r.w), 0);
        r.load(F, {}, 99);
        r.press(Qt::Key_L);
        QTest::qWait(100);
        r.press(Qt::Key_K);
        CK(A::rate(r.w) == 0);
        r.load(F, {}, 7.3);
        r.press(Qt::Key_J); r.press(Qt::Key_L); r.press(Qt::Key_K);
        CK(A::rate(r.w) == 0 && r.undos() == 0);
        r.press(Qt::Key_Space); QTest::qWait(100); r.press(Qt::Key_Space);
        r.press(Qt::Key_Home); NR(A::head(r.w), 0); r.press(Qt::Key_End); NR(A::head(r.w), 7.5);
        r.press(Qt::Key_Down); NR(A::head(r.w), 7.5);
        r.press(Qt::Key_Up); NR(A::head(r.w), 5.0); r.press(Qt::Key_Up); NR(A::head(r.w), 4.0);
        r.press(Qt::Key_Left, Qt::ShiftModifier); NR(A::head(r.w), 4.0 - 5 * f);
        r.press(Qt::Key_Left); NR(A::head(r.w), 4.0 - 6 * f);
        A::seek(r.w, 0); r.press(Qt::Key_Left); NR(A::head(r.w), 0);
        r.press(Qt::Key_Right); NR(A::head(r.w), f);
    }
}

static void windowTests() {
    ctx = "start screen";
    {
        MainWindow w(dirFor("start"));
        w.resize(1400, 860);
        w.show();
        w.activateWindow();
        QTest::qWaitForWindowActive(&w);
        A::tl(w) = fixture();
        w.showStart();
        CK(A::stack(w)->currentWidget() != A::editor(w));
        const QByteArray before = snapshot(A::tl(w));
        auto press = [&](Qt::Key k, Qt::KeyboardModifiers m = {}) { QTest::keyClick(&w, k, m); };
        for (auto [k, m] : std::initializer_list<std::pair<Qt::Key, Qt::KeyboardModifiers>>{
                 {Qt::Key_B, Qt::ControlModifier}, {Qt::Key_Q, {}}, {Qt::Key_W, {}}, {Qt::Key_Delete, {}}, {Qt::Key_Backspace, {}}, {Qt::Key_A, Qt::ControlModifier},
                 {Qt::Key_T, Qt::ControlModifier}, {Qt::Key_M, {}}, {Qt::Key_I, {}}, {Qt::Key_O, {}}, {Qt::Key_B, {}}, {Qt::Key_P, {}}, {Qt::Key_N, {}},
                 {Qt::Key_Z, Qt::ControlModifier}, {Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier}, {Qt::Key_Space, {}}, {Qt::Key_L, {}}, {Qt::Key_J, {}},
                 {Qt::Key_V, Qt::ControlModifier}, {Qt::Key_D, Qt::ControlModifier}, {Qt::Key_X, Qt::ControlModifier}, {Qt::Key_R, {}}, {Qt::Key_Question, Qt::ShiftModifier},
                 {Qt::Key_B, Qt::ControlModifier | Qt::ShiftModifier}, {Qt::Key_Right, Qt::AltModifier}, {Qt::Key_Home, {}}, {Qt::Key_End, {}}, {Qt::Key_Right, {}},
                 {Qt::Key_K, Qt::AltModifier | Qt::ShiftModifier}, {Qt::Key_E, Qt::ControlModifier}, {Qt::Key_S, Qt::ControlModifier}, {Qt::Key_I, Qt::ControlModifier}, {Qt::Key_Equal, Qt::ControlModifier}}) {
            ctx = QString("start screen key %1+%2").arg(int(k)).arg(int(m));
            press(k, m);
            CK(snapshot(A::tl(w)) == before && A::undo(w).empty() && A::head(w) == 0 && !A::timeline(w)->blade());
            CK(!w.findChild<QWidget*>("cheatSheet"));
            CK(A::stack(w)->currentWidget() != A::editor(w));
        }
        ctx = "start screen: every editor command is off, New / Open / Keys / Quit stay on";
        for (const KeyCmd& c : Keymap::commands()) {
            auto* a = w.findChild<QAction*>(c.id);
            const bool on = QString(c.id) == "new" || QString(c.id) == "open" || QString(c.id) == "keys" || QString(c.id) == "quit";
            CK(a && a->isEnabled() == on);
        }
        ctx = "start screen: Ctrl+N opens an empty project";
        press(Qt::Key_N, Qt::ControlModifier);
        CK(A::stack(w)->currentWidget() == A::editor(w) && A::tl(w).clips.empty());
        ctx = "start screen: Ctrl+Q quits";
        w.showStart();
        auto* q = w.findChild<QAction*>("quit");
        CK(q && q->isEnabled());
    }

    ctx = "corrupt keys.json at start";
    for (const char* bad : {"{ nope", "[]", R"({"keys":{"split":"x","delete":[5],"zzz":[]}})", R"({"preset":"x"})"}) {
        const QString d = dirFor("corrupt");
        writeKeys(d, bad);
        MainWindow w(d);
        for (const KeyCmd& c : Keymap::commands()) {
            auto* a = w.findChild<QAction*>(c.id);
            CK(a && a->shortcuts() == A::keys(w).keys(c.id));
        }
        CK(w.findChild<QAction*>("play")->shortcuts() == QList<QKeySequence>{K("Space")});
    }

    ctx = "duplicate key in keys.json: the key still does something";
    {
        const QString d = dirFor("dup");
        writeKeys(d, R"({"keys":{"freeze":["Ctrl+B"]}})");
        MainWindow w(d);
        w.resize(1400, 860);
        w.show();
        w.activateWindow();
        QTest::qWaitForWindowActive(&w);
        A::tl(w) = fixture();
        A::timeline(w)->setSel({0});
        A::seek(w, 1.0);
        A::timeline(w)->setFocus();
        QTest::keyClick(A::timeline(w), Qt::Key_B, Qt::ControlModifier);
        CK(!A::undo(w).empty());
    }

    ctx = "preset change at run time";
    {
        const QString d = dirFor("live");
        {
            MainWindow w(d);
            w.resize(1400, 860);
            w.show();
            w.activateWindow();
            QTest::qWaitForWindowActive(&w);
            Timeline& tl = A::tl(w);
            tl = fixture();
            TimelineView* tv = A::timeline(w);
            tv->setFocus();
            A::keys(w).setPreset(Keymap::kClassic);
            for (const KeyCmd& c : Keymap::commands()) {
                auto* a = w.findChild<QAction*>(c.id);
                CK(a && a->shortcuts() == A::keys(w).keys(c.id));
                CK(a && a->toolTip().contains(A::keys(w).text(c.id)));
            }
            A::seek(w, 1.0);
            tv->setSel({0});
            QTest::keyClick(tv, Qt::Key_B, Qt::ControlModifier);
            CK(tl.clips.size() == 6);
            QTest::keyClick(tv, Qt::Key_S);
            CK(tl.clips.size() == 7);
            QTest::keyClick(tv, Qt::Key_Left, Qt::ShiftModifier);
            CK(A::head(w) < 1.0 - 20 * (1.0 / 30));
            A::keys(w).setKeys("split", {});
            QTest::keyClick(tv, Qt::Key_S);
            CK(tl.clips.size() == 7);
            CK(!w.findChild<QAction*>("split")->toolTip().contains("("));
        }
        MainWindow w2(d);
        CK(w2.findChild<QAction*>("split")->shortcuts().isEmpty());
        CK(w2.findChild<QAction*>("text")->shortcuts() == QList<QKeySequence>{K("T")});
        CK(A::keys(w2).preset() == Keymap::kClassic);
    }

    ctx = "a focused text field keeps single letter keys";
    {
        MainWindow w(dirFor("field"));
        w.resize(1400, 860);
        w.show();
        w.activateWindow();
        QTest::qWaitForWindowActive(&w);
        A::tl(w) = fixture();
        A::seek(w, 3.0);
        A::timeline(w)->setSel({4});
        QPlainTextEdit* te = nullptr;
        for (auto* e : w.findChildren<QPlainTextEdit*>()) if (e->isVisible() && e->isEnabled()) { te = e; break; }
        CK(te);
        if (te) {
            te->setFocus();
            te->selectAll();
            for (char ch : {'q', 'w', 'b', 'm', 'i', 'r', 'n', 'p', 'a', 'j', 'k', 'l', 'x'}) QTest::keyClick(te, ch);
            QTest::keyClick(te, Qt::Key_Backspace);
            QTest::keyClick(te, Qt::Key_Left);
            QTest::keyClick(te, Qt::Key_Delete);
            QTest::keyClick(te, Qt::Key_Space);
            QTest::keyClick(te, Qt::Key_Question, Qt::ShiftModifier);
            CK(te->toPlainText().contains("qwbmir") && A::tl(w).clips.size() == 6);
            CK(!A::timeline(w)->blade() && A::tl(w).markers.empty() && A::tl(w).rangeIn < 0 && A::head(w) == 3.0);
            NR(A::tl(w).clips[4].tf.rotation, 0);
            CK(!w.findChild<QWidget*>("cheatSheet"));
        }
    }

    ctx = "cheat sheet";
    for (QSize sz : {QSize(1400, 860), QSize(1100, 760), QSize(900, 640)}) {
        ctx = QString("cheat sheet in a %1x%2 window").arg(sz.width()).arg(sz.height());
        Keymap km(dirFor("cheat"));
        QWidget host;
        host.resize(sz);
        host.show();
        QTest::qWaitForWindowExposed(&host);
        toggleCheatSheet(&host, km);
        auto* s = host.findChild<QWidget*>("cheatSheet");
        CK(s);
        if (!s) continue;
        QTest::qWait(250);
        QString all;
        for (auto* l : s->findChildren<QLabel*>()) all += l->text();
        for (const KeyCmd& c : Keymap::commands())
            if (!km.keys(c.id).isEmpty()) CK(all.contains(QString(c.name).toHtmlEscaped()));
            else CK(!all.contains(QString("<td style='color:%1; padding-right:14px'>%2</td>").arg(theme::t0.name(), QString(c.name).toHtmlEscaped())));
        CK(host.rect().contains(s->geometry()));
        CK(closeCheatSheet(&host));
    }

    ctx = "shortcut editor";
    {
        Keymap km(dirFor("dialog"));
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
            CK(c);
            if (!c) return;
            QTest::mouseClick(c, Qt::LeftButton);
            QTest::keyClick(c, k, m);
        };
        rebind("delete", 1, Qt::Key_Backspace, {});                 // Backspace clears that key
        CK(km.keys("delete") == QList<QKeySequence>{K("Delete")});
        rebind("delete", 1, Qt::Key_Backspace, {});                 // the "+" box can add Backspace again
        CK(km.keys("delete") == (QList<QKeySequence>{K("Delete"), K("Backspace")}));
        km.resetAll();
        rebind("delete", 1, Qt::Key_Delete, {});                    // a key already in the same command
        CK(km.keys("delete") == QList<QKeySequence>{K("Delete")} || km.keys("delete").size() == 2);
        km.resetAll();
        rebind("split", 0, Qt::Key_Shift, {});                      // a lone modifier does not bind
        CK(km.keys("split") == QList<QKeySequence>{K("Ctrl+B")});
        rebind("split", 0, Qt::Key_F1, Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier);
        CK(km.keys("split") == QList<QKeySequence>{K("Ctrl+Alt+Shift+F1")});
        rebind("split", 0, Qt::Key_Question, Qt::ShiftModifier);    // taken by the cheat sheet
        CK(km.keys("split") == QList<QKeySequence>{K("Ctrl+Alt+Shift+F1")} && d.findChild<QLabel*>("conflict"));
        QTest::mouseClick(d.findChild<QPushButton*>("keep"), Qt::LeftButton);
        CK(!d.findChild<QLabel*>("conflict") && km.keys("cheat") == QList<QKeySequence>{K("Shift+?")});
        rebind("split", 0, Qt::Key_Tab, {});
        rebind("split", 0, Qt::Key_Return, Qt::KeypadModifier);
        CK(!km.keys("split").isEmpty());
        auto* combo = d.findChild<QComboBox*>("preset");
        km.setKeys("marker", {K("Ctrl+M")});
        combo->setCurrentIndex(combo->currentIndex());
        emit combo->activated(combo->currentIndex());
        CK(km.custom("marker"));                                    // choosing the shown preset again changes nothing
        const auto answer = [](QMessageBox::StandardButton b) {
            QTimer::singleShot(0, [b] {
                auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                CK(box && box->text() == "Replace your custom shortcuts?");
                if (box) box->button(b)->click();
            });
        };
        combo->setCurrentText(Keymap::kClassic);
        answer(QMessageBox::Cancel);
        emit combo->activated(combo->currentIndex());
        CK(km.preset() == Keymap::kCapCut && km.custom("marker") && combo->currentText() == Keymap::kCapCut);
        combo->setCurrentText(Keymap::kClassic);
        answer(QMessageBox::Yes);
        emit combo->activated(combo->currentIndex());
        CK(km.preset() == Keymap::kClassic && !km.custom("marker") && chip("split", 0)->text() == "S");
        combo->setCurrentText(Keymap::kCapCut);
        emit combo->activated(combo->currentIndex());               // no custom keys left: no question
        CK(km.preset() == Keymap::kCapCut);
        combo->setCurrentText(Keymap::kClassic);
        emit combo->activated(combo->currentIndex());
        d.findChild<QLineEdit*>("search")->setText("zzzzzz");
        CK(d.findChildren<QWidget*>(QRegularExpression("^row:")).isEmpty());
        d.findChild<QLineEdit*>("search")->setText("ctrl+b");
        d.findChild<QLineEdit*>("search")->clear();
    }
}

// ---------------------------------------------------------------- playback feed, background priority

static bool waitUntil(const std::function<bool()>& f, int ms) {
    QElapsedTimer t;
    t.start();
    while (!f()) {
        if (t.elapsed() > ms) return false;
        QTest::qWait(5);
    }
    return true;
}

static double lum(const QImage& im) {
    if (im.isNull()) return -1;
    double s = 0;
    int n = 0;
    for (int y = im.height() / 20; y < im.height(); y += im.height() / 10 + 1)
        for (int x = im.width() / 20; x < im.width(); x += im.width() / 10 + 1) { s += qGray(im.pixel(x, y)); ++n; }
    return s / n;
}

static QString mediaFile(int i) { return dataDir() + QString("/testmedia/clips/clip%1.mp4").arg(i, 2, 10, QChar('0')); }
static Clip mclip(const QString& p, double start, int track = 0) {
    Clip c = Clip::media(ClipKind::Video, p, VideoReader(p).duration(), start, track);
    c.muted = true;
    return c;
}
static QString longClip(int skip = 0) {
    for (int i = 1; i <= 40; ++i)
        if (VideoReader(mediaFile(i)).duration() >= 4.5 && skip-- == 0) return mediaFile(i);
    return mediaFile(1);
}
// A (>= 4.5 s) at 0, a gap of 1 s, B, and a text clip over the first 3 s.
static Timeline playFixture(double fps = 30) {
    Timeline t;
    t.fps = fps;
    t.magnetMain = false;
    t.clips.push_back(mclip(longClip(), 0));
    t.clips.push_back(mclip(longClip(1), t.clips[0].end() + 1.0));
    t.clips.push_back(textClip(0, 1, 3));
    return t;
}

struct PlayRig {
    MainWindow w;
    std::vector<double> ts, lums, renderMs;
    explicit PlayRig(const char* name) : w(dirFor(name)) {
        w.resize(1400, 860);
        w.show();
        A::stack(w)->setCurrentWidget(A::editor(w));
        w.activateWindow();
        QTest::qWaitForWindowActive(&w);
        QObject::connect(&A::renderer(w), &PreviewRenderer::frameReady, &w, [this](const QImage& im, qint64 ms, double t) {
            ts.push_back(t);
            renderMs.push_back(double(ms));
            lums.push_back(lum(im));
        });
    }
    Timeline& tl() { return A::tl(w); }
    TimelineView* tv() { return A::timeline(w); }
    size_t n() const { return ts.size(); }
    void load(const Timeline& t, double ph = 0) {
        A::shuttle(w, 0);
        A::tl(w) = t;
        A::undo(w).clear();
        A::redo(w).clear();
        tv()->setSel({});
        A::seek(w, ph);
    }
    void key(Qt::Key k, Qt::KeyboardModifiers m = {}) { tv()->setFocus(); QTest::keyClick(tv(), k, m); }
    double recent(size_t k) const {
        double s = 0;
        size_t c = 0;
        for (size_t i = lums.size() > k ? lums.size() - k : 0; i < lums.size(); ++i, ++c) s += lums[i];
        return c ? s / c : -1;
    }
    bool synced() {
        const auto s = A::feed(w).snapshot();
        return s && snapshot(*s) == snapshot(A::tl(w));
    }
    bool frameAfter(size_t n0, int ms = 1500) { return waitUntil([&] { return n() > n0; }, ms); }
};

static void playSetup(PlayRig& r, int sel) {
    r.load(playFixture(), 0.2);
    r.tv()->setSelected(sel);
    r.w.startPlayback();
    r.frameAfter(r.n(), 1000);
    QTest::qWait(350);
    CK(A::playing(r.w) && A::timerOn(r.w));
    CK(r.recent(5) > 8);
}

// One edit while the preview thread renders: the snapshot must catch up and the next frames must show it.
static void playStep(PlayRig& r, const char* name, const std::function<void()>& act, const std::function<bool(const Timeline&)>& applied,
                     const std::function<bool(double now, double base)>& look = {}) {
    ctx = QString("edit during playback: ") + name;
    const double base = r.recent(5);
    const size_t n0 = r.n();
    QElapsedTimer t;
    t.start();
    act();
    CK(applied(r.tl()));
    CK(waitUntil([&] { return r.synced(); }, 300));
    if (const auto s = A::feed(r.w).snapshot()) CK(applied(*s));
    if (!look) return;
    size_t first = 0;
    const bool shown = waitUntil([&] {
        for (size_t i = n0; i < r.n(); ++i) if (look(r.lums[i], base)) { first = i; return true; }
        return false;
    }, 800);
    CK(shown);
    if (shown) {
        std::printf("INFO %s: shown after %lld ms (frame %zu of %zu since the edit)\n", name, t.elapsed(), first - n0 + 1, r.n() - n0);
        CK(t.elapsed() < 400);
        QTest::qWait(250);
        for (size_t i = first; i < r.n(); ++i) CK(look(r.lums[i], base));
    }
    CK(A::playing(r.w));
}

static void playEditTests(PlayRig& r) {
    const auto dark = [](double now, double) { return now >= 0 && now < 3; };
    const auto lit = [](double now, double) { return now > 8; };
    {
        playSetup(r, 0);
        playStep(r, "inspector opacity", [&] {
            auto* s = A::inspector(r.w)->findChild<QSlider*>("opacitySlider");
            CK(s);
            if (!s) return;
            emit s->sliderPressed();
            s->setValue(s->maximum() / 5);
            emit s->sliderReleased();
        }, [](const Timeline& t) { return t.clips[0].tf.opacity < 0.5; }, [](double now, double base) { return now < 0.65 * base; });
        playStep(r, "undo", [&] { r.key(Qt::Key_Z, Qt::ControlModifier); }, [](const Timeline& t) { return t.clips[0].tf.opacity == 1; },
                 [](double now, double base) { return now > 1.5 * base; });
        playStep(r, "redo", [&] { r.key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier); }, [](const Timeline& t) { return t.clips[0].tf.opacity < 0.5; },
                 [](double now, double base) { return now < 0.65 * base; });
        const size_t n = r.tl().clips.size();
        playStep(r, "timeline split at playhead", [&] { CK(r.tv()->splitAllAtPlayhead()); }, [n](const Timeline& t) { return t.clips.size() > n; });
        const size_t n2 = r.tl().clips.size();
        QTest::qWait(300);
        playStep(r, "main window split", [&] {
            A::split(r.w);
        }, [n2](const Timeline& t) { return t.clips.size() > n2; });
        A::shuttle(r.w, 0);
    }
    {
        playSetup(r, 0);
        playStep(r, "delete clip", [&] { r.tv()->deleteSelected(); }, [](const Timeline& t) { return t.clips.size() == 2; }, dark);
        playStep(r, "undo delete", [&] { r.key(Qt::Key_Z, Qt::ControlModifier); }, [](const Timeline& t) { return t.clips.size() == 3; }, lit);
        playStep(r, "redo delete", [&] { r.key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier); }, [](const Timeline& t) { return t.clips.size() == 2; }, dark);
        A::shuttle(r.w, 0);
    }
    {
        playSetup(r, 0);
        playStep(r, "hide track", [&] { r.tv()->toggleTrack(0, 1); }, [](const Timeline& t) { return t.tracks[0].hidden; }, dark);
        playStep(r, "show track", [&] { r.tv()->toggleTrack(0, 1); }, [](const Timeline& t) { return !t.tracks[0].hidden; }, lit);
        playStep(r, "mute track", [&] { r.tv()->toggleTrack(0, 0); }, [](const Timeline& t) { return t.tracks[0].muted; });
        playStep(r, "lock track", [&] { r.tv()->toggleTrack(0, 2); }, [](const Timeline& t) { return t.tracks[0].locked; });
        A::shuttle(r.w, 0);
    }
    {
        playSetup(r, 0);
        playStep(r, "keyframe add", [&] { CK(A::inspector(r.w)->toggleKeyframe()); }, [](const Timeline& t) { return t.clips[0].keys.size() == 1; });
        const QByteArray before = snapshot(r.tl());
        playStep(r, "effect drop", [&] { emit r.tv()->presetDropped("effect", 1, 0, A::head(r.w)); }, [before](const Timeline& t) { return snapshot(t) != before; });
        A::shuttle(r.w, 0);
    }
    {
        playSetup(r, 2);
        playStep(r, "text edit", [&] {
            auto* te = A::inspector(r.w)->findChild<QPlainTextEdit*>("text");
            CK(te);
            if (!te) return;
            te->setPlainText("Changed text");
            QFocusEvent out(QEvent::FocusOut);
            QApplication::sendEvent(te, &out);
        }, [](const Timeline& t) { return t.clips[2].text == "Changed text"; });
        const size_t u = A::undo(r.w).size();
        CK(u >= 1);
        A::shuttle(r.w, 0);
    }
    {
        ctx = "edit storm during playback";
        playSetup(r, 0);
        for (int i = 0; i < 120; ++i) {
            r.tv()->toggleTrack(0, 1);
            if (i % 3 == 0) r.key(Qt::Key_Z, Qt::ControlModifier);
            if (i % 5 == 0) r.key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
            QTest::qWait(2);
        }
        CK(waitUntil([&] { return r.synced(); }, 500));
        CK(A::playing(r.w));
        A::shuttle(r.w, 0);
    }
}

static void playSeekTests(PlayRig& r) {
    ctx = "seek while paused";
    r.load(playFixture(), 0);
    QTest::qWait(200);
    const auto seekWait = [&](double t) {
        const size_t n0 = r.n();
        A::seek(r.w, t);
        // a frame that was requested before the seek may still arrive first
        const bool ok = waitUntil([&] { return r.n() > n0 && std::abs(r.ts.back() - t) < 1e-6; }, 3000);
        CK(ok);
        return ok;
    };
    seekWait(1.0);
    CK(r.lums.back() > 8);
    seekWait(1.0);                                         // the same time again renders again
    {
        const size_t n0 = r.n();
        r.tv()->toggleTrack(0, 1);                         // an edit renders by itself, no seek
        CK(r.frameAfter(n0) && r.lums.back() < 3);
    }
    seekWait(1.0);
    CK(r.lums.back() < 3);
    seekWait(1.01);                                        // same output frame (30 fps), after an edit
    CK(r.lums.back() < 3);
    {
        const size_t n0 = r.n();
        r.key(Qt::Key_Z, Qt::ControlModifier);             // undo
        CK(r.frameAfter(n0) && r.lums.back() > 8);
    }
    seekWait(1.02);
    CK(r.lums.back() > 8);
    r.tv()->toggleTrack(0, 1);
    seekWait(1.02);
    CK(r.lums.back() < 3);
    r.tv()->toggleTrack(0, 1);
    seekWait(1.03);
    CK(r.lums.back() > 8);
    {
        const size_t n0 = r.n();
        A::seek(r.w, 2.0);
        A::seek(r.w, 2.01);                                // two seeks at once: the newest one wins
        CK(waitUntil([&] { return r.n() > n0 && std::abs(r.ts.back() - 2.01) < 1e-9; }, 1500));
    }
    ctx = "stop playback renders the stop frame";
    r.w.startPlayback();
    QTest::qWait(300);
    const size_t n0 = r.n();
    A::shuttle(r.w, 0);
    CK(!A::playing(r.w) && !A::timerOn(r.w));
    CK(waitUntil([&] { return r.n() > n0 && std::abs(r.ts.back() - A::head(r.w)) < 1e-9; }, 1500));
}

static void feedUnitTests() {
    ctx = "PlaybackFeed";
    for (double fps : {24.0, 25.0, 29.97, 30.0, 48.0, 50.0, 59.94, 60.0, 120.0}) {
        ctx = QString("PlaybackFeed fps %1").arg(fps);
        PlaybackFeed f;
        f.restart();
        bool allNew = true, repeat = true;
        for (int k = 0; k < int(30 * fps); ++k) {
            allNew &= f.newFrame(k / fps, fps);                       // exactly on a frame boundary
            repeat &= !f.newFrame(k / fps + 0.25 / fps, fps) && !f.newFrame(k / fps + 0.9 / fps, fps);
        }
        CK(allNew);
        CK(repeat);
        for (double dt : {0.008, 0.016, 1.0 / 62.5, 0.0166}) {
            if (dt * fps > 1) continue;
            PlaybackFeed g;
            g.restart();
            long long last = -1, requests = 0;
            for (int k = 0; k * dt < 20; ++k) {
                const long long idx = static_cast<long long>(std::floor(k * dt * fps + 1e-6));
                if (g.newFrame(k * dt, fps)) { CK(idx == last + 1); last = idx; ++requests; }
            }
            CK(requests == last + 1);                                  // no frame skipped, none twice
        }
    }
    ctx = "PlaybackFeed negative and restart";
    {
        PlaybackFeed f;
        f.restart();
        CK(f.newFrame(0, 30));
        CK(!f.newFrame(0.01, 30));
        f.restart();
        CK(f.newFrame(0.01, 30));                                      // the first call after a restart always counts
        f.restart();
        CK(f.newFrame(-0.5 / 30, 30));
    }
    ctx = "PlaybackFeed snapshot lifetime";
    {
        Timeline a = fixture();
        PlaybackFeed f;
        CK(f.refresh(a));
        const auto s1 = f.snapshot();
        a.clips.pop_back();
        CK(!f.refresh(a));
        CK(f.snapshot() == s1 && s1->clips.size() == 6);
        f.invalidate();
        CK(f.refresh(a));
        const auto s2 = f.snapshot();
        CK(s1 != s2 && s1->clips.size() == 6 && s2->clips.size() == 5);
    }
}

static void playFpsTests(PlayRig& r) {
    for (double fps : {24.0, 25.0, 29.97, 30.0, 60.0}) {
        ctx = QString("playback at %1 fps").arg(fps);
        Timeline t;
        t.fps = fps;
        t.magnetMain = false;
        t.clips.push_back(mclip(longClip(), 0));
        r.load(t, 0);
        QTest::qWait(200);
        const size_t n0 = r.n();
        int ticks = 0;
        const QMetaObject::Connection tc = QObject::connect(&A::timer(r.w), &QTimer::timeout, &r.w, [&] { ++ticks; });
        r.w.startPlayback();
        {   // a real event loop: QTest::qWait sleeps between event passes and cannot deliver an 8 ms timer
            QEventLoop loop;
            QTimer::singleShot(2500, &loop, &QEventLoop::quit);
            loop.exec();
        }
        const size_t n1 = r.n();
        QObject::disconnect(tc);
        A::shuttle(r.w, 0);
        long long dups = 0, skips = 0, back = 0;
        for (size_t i = n0 + 1; i < n1; ++i) {
            const long long a = static_cast<long long>(std::floor(r.ts[i - 1] * fps + 1e-6)), b = static_cast<long long>(std::floor(r.ts[i] * fps + 1e-6));
            dups += b == a;
            back += b < a;
            skips += b > a + 1;
        }
        const double count = double(n1 - n0), expect = 2.5 * fps;
        double ms = 0;
        for (size_t i = n0; i < n1; ++i) ms += r.renderMs[i] / count;
        std::printf("INFO %.2f fps: %.0f frames in 2.5 s (expected %.0f), duplicates %lld, skipped %lld, mean render %.1f ms, GUI ticks %d\n", fps, count, expect, dups, skips, ms, ticks);
        CK(dups == 0);
        CK(back == 0);
        CK(count <= 1.05 * expect);
        if (ms < 0.6 * 1000 / fps && ticks / 2.5 > 1.1 * fps) {   // render thread and GUI timer keep up: nothing may be dropped
            CK(count >= 0.8 * expect);
            CK(skips <= std::max(2.0, 0.05 * count));
        }
    }
}

static void playShuttleTests(PlayRig& r) {
    ctx = "J reverse shuttle";
    r.load(playFixture(), 3.0);
    QTest::qWait(200);
    size_t n0 = r.n();
    A::shuttle(r.w, -2);
    QTest::qWait(700);
    CK(A::stepOn(r.w) && A::rate(r.w) == -2);
    CK(A::head(r.w) < 2.5 && A::head(r.w) > 0.5);
    CK(r.n() - n0 >= 8);
    CK(r.lums.back() > 8);
    int up = 0;
    for (size_t i = n0 + 1; i < r.n(); ++i) up += r.ts[i] > r.ts[i - 1] + 1e-9;
    CK(up == 0);
    n0 = r.n();
    A::shuttle(r.w, 0);                                    // K
    CK(!A::stepOn(r.w) && A::rate(r.w) == 0);
    CK(waitUntil([&] { return r.n() > n0 && std::abs(r.ts.back() - A::head(r.w)) < 1e-9; }, 1500));

    ctx = "L fast shuttle";
    r.load(playFixture(), 1.0);
    QTest::qWait(200);
    n0 = r.n();
    A::shuttle(r.w, 4);
    QTest::qWait(600);
    CK(A::stepOn(r.w) && A::head(r.w) > 2.5);
    CK(r.n() - n0 >= 8);
    int down = 0;
    for (size_t i = n0 + 1; i < r.n(); ++i) down += r.ts[i] < r.ts[i - 1] - 1e-9;
    CK(down == 0);
    A::shuttle(r.w, 0);

    ctx = "L shuttle stops at the end";
    r.load(playFixture(), 0);
    const double dur = r.tl().duration();
    A::seek(r.w, dur - 0.5);
    A::shuttle(r.w, 8);
    CK(waitUntil([&] { return !A::stepOn(r.w); }, 2000));
    NR(A::head(r.w), dur);
    CK(A::rate(r.w) == 0);

    ctx = "J shuttle stops at the start";
    A::seek(r.w, 0.3);
    A::shuttle(r.w, -8);
    CK(waitUntil([&] { return !A::stepOn(r.w); }, 2000));
    NR(A::head(r.w), 0);
    CK(A::rate(r.w) == 0);

    ctx = "L at rate 1 plays";
    A::seek(r.w, 0.5);
    n0 = r.n();
    A::shuttle(r.w, 1);
    CK(A::playing(r.w));
    QTest::qWait(500);
    CK(r.n() - n0 >= 8);
    A::shuttle(r.w, 0);
    CK(!A::playing(r.w));
}

static void playEndTests(PlayRig& r) {
    ctx = "playback reaches the end";
    Timeline t;
    t.magnetMain = false;
    t.clips.push_back(mclip(longClip(), 0));
    r.load(t, 0);
    const double dur = r.tl().duration();
    A::seek(r.w, dur - 0.4);
    QTest::qWait(200);
    r.w.startPlayback();
    CK(waitUntil([&] { return !A::playing(r.w); }, 3000));
    NR(A::head(r.w), dur);
    CK(!A::timerOn(r.w));
    QTest::qWait(400);
    const size_t n = r.n();
    QTest::qWait(300);
    CK(r.n() == n);                                        // nothing renders any more
    CK(std::abs(r.ts.back() - dur) < 1e-9);
    r.w.startPlayback();                                   // play at the end: from the start
    CK(A::head(r.w) < 0.05);
    QTest::qWait(400);
    CK(A::playing(r.w) && A::head(r.w) > 0.1);
    A::shuttle(r.w, 0);
}

// ---- timeline playhead repaint: every pixel that differs between two full paints lies in what was repainted

struct PaintSpy : QObject {
    QRegion r;
    bool on = false;
    bool eventFilter(QObject*, QEvent* e) override {
        if (on && e->type() == QEvent::Paint) r += static_cast<QPaintEvent*>(e)->region();
        return false;
    }
};

static void paintCheck(TimelineView* tv, PaintSpy& spy, const char* label, const std::function<void()>& act, int settleMs = 80) {
    ctx = QString("playhead repaint: ") + label;
    QTest::qWait(60);
    const QImage a = tv->grab().toImage();
    spy.r = QRegion();
    spy.on = true;
    act();
    QTest::qWait(settleMs);
    spy.on = false;
    const QImage b = tv->grab().toImage();
    int diff = 0, outside = 0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x)
            if (a.pixel(x, y) != b.pixel(x, y)) { ++diff; outside += !spy.r.contains(QPoint(x, y)); }
    const QRect bounds = spy.r.boundingRect();
    std::printf("INFO repaint '%s': %d pixels changed, repainted %dx%d of %dx%d\n", label, diff, bounds.width(), bounds.height(), tv->width(), tv->height());
    CK(diff > 0);
    CK(outside == 0);
    if (outside) std::printf("INFO %s: %d of %d changed pixels were not repainted\n", label, outside, diff);
}

static void playheadRepaintTests(PlayRig& r) {
    r.load(playFixture(), 0);
    TimelineView* tv = r.tv();
    PaintSpy spy;
    tv->installEventFilter(&spy);
    tv->setZoom(100);
    tv->setPlayhead(0.5, false);
    paintCheck(tv, spy, "step inside the view", [&] { tv->setPlayhead(0.5 + 1 / 30.0, true); });
    paintCheck(tv, spy, "sub-pixel step", [&] { tv->setPlayhead(0.5 + 1 / 30.0 + 0.003, true); });
    paintCheck(tv, spy, "step back", [&] { tv->setPlayhead(0.4, true); });
    paintCheck(tv, spy, "jump without follow", [&] { tv->setPlayhead(1.7, false); });
    tv->setPlayhead(0, false);
    tv->scroll = 0;
    tv->update();
    const double edge = (tv->width() - 40 - TimelineView::HDR) / tv->zoom();
    tv->setPlayhead(edge - 0.1, false);
    paintCheck(tv, spy, "auto-scroll glide", [&] { tv->setPlayhead(edge + 0.05, true); }, 500);
    paintCheck(tv, spy, "next step after the glide", [&] { tv->setPlayhead(edge + 0.05 + 1 / 30.0, true); });
    paintCheck(tv, spy, "auto-scroll jump", [&] { tv->setPlayhead(edge + 4, true); }, 500);
    paintCheck(tv, spy, "back to the start", [&] { tv->setPlayhead(0, true); }, 500);
    paintCheck(tv, spy, "zoom then step", [&] { tv->setZoom(40); tv->setPlayhead(2.0, true); });
    paintCheck(tv, spy, "zoom in then step", [&] { tv->setZoom(250); tv->setPlayhead(2.0 + 1 / 30.0, true); }, 500);
    tv->setZoom(100);
    tv->setPlayhead(1.0, false);
    ctx = "playhead repaint: 60 steps";
    for (int i = 0; i < 60; ++i)
        paintCheck(tv, spy, "playback step", [&] { tv->setPlayhead(1.0 + (i + 1) / 30.0, true); }, 40);
    tv->removeEventFilter(&spy);
}

// ---- background priority

static int lowThreads() {
    int n = 0;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 e{};
    e.dwSize = sizeof e;
    for (BOOL ok = Thread32First(s, &e); ok; ok = Thread32Next(s, &e))
        if (e.th32OwnerProcessID == GetCurrentProcessId())
            if (HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, e.th32ThreadID)) {
                const int p = GetThreadPriority(h);
                n += p != THREAD_PRIORITY_ERROR_RETURN && p < 0;
                CloseHandle(h);
            }
    CloseHandle(s);
    return n;
}

static int ffmpegChildren() {
    int n = 0;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    for (BOOL ok = Process32FirstW(s, &e); ok; ok = Process32NextW(s, &e))
        n += _wcsicmp(e.szExeFile, L"ffmpeg.exe") == 0 && e.th32ParentProcessID == GetCurrentProcessId();
    CloseHandle(s);
    return n;
}

static QString freshClip(const char* tag, const char* size, int secs) {
    const QString p = dataDir() + QString("/tmp/qa_%1_%2.mp4").arg(tag).arg(QDateTime::currentMSecsSinceEpoch());
    QProcess ff;
    ff.start(ffmpegPath(), {"-y", "-v", "error", "-f", "lavfi", "-i", QString("testsrc2=size=%1:rate=30").arg(size), "-t", QString::number(secs),
                            "-c:v", "mpeg4", "-q:v", "4", "-pix_fmt", "yuv420p", p});
    ff.waitForFinished(120000);
    return ff.exitCode() == 0 && QFileInfo::exists(p) ? p : QString();
}

static std::set<QString> cacheFiles() {
    std::set<QString> s;
    QDirIterator it(dataDir() + "/cache", QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) s.insert(it.next());
    return s;
}

static void priorityTests() {
    ctx = "BackgroundScope";
    int before = -99, inside = -99, nested = -99, afterNested = -99, after = -99;
    std::thread([&] {
        before = GetThreadPriority(GetCurrentThread());
        {
            BackgroundScope a;
            inside = GetThreadPriority(GetCurrentThread());
            { BackgroundScope b; nested = GetThreadPriority(GetCurrentThread()); }
            afterNested = GetThreadPriority(GetCurrentThread());
        }
        after = GetThreadPriority(GetCurrentThread());
    }).join();
    std::printf("INFO thread priority: normal %d, background %d\n", before, inside);
    CK(inside < before);
    CK(nested < before);
    CK(afterNested < before);                                // a nested scope must not end the outer one
    CK(after == before);
    {
        QThreadPool pool;
        pool.setMaxThreadCount(1);
        int in = -99, out = -99, pre = -99;
        pool.start([&] { pre = GetThreadPriority(GetCurrentThread()); { BackgroundScope b; in = GetThreadPriority(GetCurrentThread()); } out = GetThreadPriority(GetCurrentThread()); });
        pool.waitForDone();
        CK(in < pre && out == pre);
    }
    ctx = "GUI thread priority";
    const int gui = GetThreadPriority(GetCurrentThread());
    const DWORD cls = GetPriorityClass(GetCurrentProcess());
    const int lowBefore = lowThreads();
    {
        const QString cache = dataDir() + "/tmp/qa_prio_cache";
        QDir(cache).removeRecursively();
        MediaLibrary lib(cache);
        CK(waitUntil([&] { return lowThreads() >= lowBefore + 2; }, 3000));      // GPU and CPU proxy workers
        lib.add(mediaFile(1));
        lib.add(mediaFile(2));
        CK(waitUntil([&] { return lib.at(0).probed && lib.at(1).probed; }, 15000));
        CK(GetThreadPriority(GetCurrentThread()) == gui);
        CK(GetPriorityClass(GetCurrentProcess()) == cls);
    }
    QDir(dataDir() + "/tmp/qa_prio_cache").removeRecursively();
    CK(GetThreadPriority(GetCurrentThread()) == gui);

    ctx = "child process priority";
    for (int fromBackground = 0; fromBackground < 2; ++fromBackground) {
        DWORD got = 0;
        bool started = false;
        ULONG ecoMask = 0;
        bool ecoKnown = false;
        const auto run = [&] {
            QProcess p;
            started = startBackgroundProcess(p, ffmpegPath(), {"-v", "error", "-f", "lavfi", "-i", "testsrc2=size=640x360:rate=30", "-t", "30", "-f", "null", "-"});
            if (started)
                if (HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, DWORD(p.processId()))) {
                    got = GetPriorityClass(h);
                    using GetInfo = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
                    static const GetInfo getInfo = reinterpret_cast<GetInfo>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetProcessInformation")));
                    struct { ULONG version, controlMask, stateMask; } st{1, 0, 0};
                    ecoKnown = getInfo && getInfo(h, 4, &st, sizeof st);
                    ecoMask = st.stateMask;
                    CloseHandle(h);
                }
            p.kill();
            p.waitForFinished(5000);
        };
        if (fromBackground) std::thread([&] { BackgroundScope b; run(); }).join();
        else run();
        CK(started);
        CK(got == BELOW_NORMAL_PRIORITY_CLASS);
        if (ecoKnown) CK(ecoMask & 1);
        else std::printf("INFO EcoQoS state cannot be read on this Windows\n");
    }
    ctx = "child process that cannot start";
    {
        QProcess p;
        QElapsedTimer t;
        t.start();
        CK(!startBackgroundProcess(p, dataDir() + "/tmp/no_such_program.exe", {}));
        CK(t.elapsed() < 3000);
    }
}

static void orphanTests() {
    ctx = "no ffmpeg left after shutdown";
    const QString src = freshClip("orphan", "1920x1080", 40);
    CK(!src.isEmpty());
    if (src.isEmpty()) return;
    const QString cache = dataDir() + "/tmp/qa_orphan_cache";
    QDir(cache).removeRecursively();
    CK(ffmpegChildren() == 0);
    {
        auto lib = std::make_unique<MediaLibrary>(cache);
        lib->add(src);
        CK(waitUntil([&] { return ffmpegChildren() > 0; }, 30000));
        QElapsedTimer t;
        t.start();
        lib.reset();
        std::printf("INFO library shutdown with a running proxy job: %lld ms\n", t.elapsed());
        CK(t.elapsed() < 5000);
    }
    CK(waitUntil([&] { return ffmpegChildren() == 0; }, 3000));
    for (const QFileInfo& f : QDir(cache + "/proxies").entryInfoList(QDir::Files)) CK(!f.fileName().contains(".part."));
    QDir(cache).removeRecursively();
    QFile::remove(src);
}

static void proxySwitchTests(PlayRig& r) {
    ctx = "proxy and reversed copy become ready during playback";
    const std::set<QString> cacheBefore = cacheFiles();
    const QDateTime started = QDateTime::currentDateTime().addSecs(-2);
    const QString big = freshClip("proxy", "1920x1080", 30);
    const QString small = freshClip("rev", "640x360", 12);
    CK(!big.isEmpty() && !small.isEmpty());
    if (big.isEmpty() || small.isEmpty()) return;
    const std::vector<int> ids = r.w.importFiles({big, small});
    MediaLibrary& lib = A::lib(r.w);
    CK(waitUntil([&] { return lib.at(ids[0]).probed && lib.at(ids[1]).probed; }, 20000));

    Timeline t;
    t.magnetMain = false;
    t.clips.push_back(mclip(big, 0));
    r.load(t, 0);
    CK(lib.at(ids[0]).proxy.isEmpty());                      // the fresh file has no proxy yet: the test is meaningful
    r.w.startPlayback();
    const size_t n0 = r.n();
    CK(waitUntil([&] { return !lib.at(ids[0]).proxy.isEmpty(); }, 60000));
    CK(A::playing(r.w));
    const QString proxy = lib.at(ids[0]).proxy;
    CK(waitUntil([&] { return A::pathMap(r.w).value(big) == proxy; }, 500));
    CK(waitUntil([&] {
        QMutexLocker l(&A::renderer(r.w).m);
        return A::renderer(r.w).map.value(big) == proxy && !A::renderer(r.w).mapChanged;     // the render thread took it
    }, 1000));
    const size_t n1 = r.n();
    QTest::qWait(300);
    CK(r.n() > n1 + 3 && r.lums.back() > 8 && A::playing(r.w));
    CK(n1 > n0);
    A::shuttle(r.w, 0);

    Clip c = mclip(small, 0);
    c.reversed = true;
    c.in = 0;
    c.out = 12;
    t.clips = {c};
    r.load(t, 0);
    r.w.startPlayback();
    CK(lib.reverseState(c) != ReverseState::Ready);
    CK(waitUntil([&] { return lib.reverseState(c) == ReverseState::Ready; }, 60000));
    CK(A::playing(r.w));
    CK(waitUntil([&] { return A::pathMap(r.w).value(c.reverseKey()) == lib.reversedFile(c); }, 500));
    CK(waitUntil([&] {
        QMutexLocker l(&A::renderer(r.w).m);
        return A::renderer(r.w).map.value(c.reverseKey()) == lib.reversedFile(c) && !A::renderer(r.w).mapChanged;
    }, 1000));
    const size_t n2 = r.n();
    QTest::qWait(300);
    CK(r.n() > n2 + 3 && A::playing(r.w));
    A::shuttle(r.w, 0);
    r.load(Timeline(), 0);
    QTest::qWait(300);

    for (const QString& f : cacheFiles())
        if (!cacheBefore.count(f) && QFileInfo(f).lastModified() >= started) QFile::remove(f);
    QFile::remove(big);
    QFile::remove(small);
}

// The preview thread must be able to end after it rendered through an FFmpeg filter graph (blur, sharpen, vignette, LUT, key).
// A hang here keeps the loader lock and blocks every later thread exit, so it runs in a child process: qa_test --renderer-exit.
static int rendererExitChild() {
    PreviewRenderer pr;
    std::atomic<bool> got{false};
    QObject::connect(&pr, &PreviewRenderer::frameReady, &pr, [&](const QImage&, qint64, double) { got = true; }, Qt::DirectConnection);
    pr.start();
    Timeline t;
    Clip c = mclip(longClip(), 0);
    if (QCoreApplication::arguments().size() < 3) { c.fx.blur = 0.5; c.fx.vignette = 0.5; }
    t.clips.push_back(c);
    pr.request(std::make_shared<const Timeline>(t), 0.5, {640, 360}, true, false);
    if (!waitUntil([&] { return got.load(); }, 10000)) return 2;
    pr.stop();
    return 0;
}

static void rendererExitTest() {
    ctx = "preview thread exit after a filter graph";
    QProcess p;
    p.start(QCoreApplication::applicationFilePath(), {"--renderer-exit"});
    const bool finished = p.waitForFinished(30000);
    if (!finished) p.kill();
    CK(finished && p.exitCode() == 0);
}

static PlayRig* rig;

static void playbackTests() {
    feedUnitTests();
    priorityTests();
    orphanTests();
    rendererExitTest();
    const int gui = GetThreadPriority(GetCurrentThread());
    rig = new PlayRig("play");
    PlayRig& r = *rig;
    playEditTests(r);
    playSeekTests(r);
    playFpsTests(r);
    playShuttleTests(r);
    playEndTests(r);
    playheadRepaintTests(r);
    proxySwitchTests(r);
    ctx = "GUI thread priority after playback";
    CK(GetThreadPriority(GetCurrentThread()) == gui);
}

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    useDataTemp();
    theme::apply();
    installEditKeysGuard(qApp);
    if (argc > 1 && QString(argv[1]) == "--renderer-exit") std::_Exit(rendererExitChild());
    // qa_test --edit and qa_test --play run one half each
    const QString part = argc > 1 ? argv[1] : "";
    if (part != "--play") {
        modelTests();
        cropTests();
        keymapTests();
        projectTests();
        {
            Rig r;
            commandTests(r);
        }
        windowTests();
    }
    if (part != "--edit") playbackTests();
    if (fails) std::printf("qa_test: %d checks FAILED\n", fails);
    else std::printf("qa_test OK\n");
    std::_Exit(fails ? 1 : 0);                             // the playback window stays open: closing it can hang (see rendererExitTest)
}
