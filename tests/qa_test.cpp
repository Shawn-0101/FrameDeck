#include <QtWidgets>
#include <QTest>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>
#define private public           // the tests set a multi-clip selection directly
#include "timeline.h"
#undef private
#define main fd_main
#include "main.cpp"
#undef main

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
    std::vector<double> m = c.markers;
    CK(m == (std::vector<double>{0, 1.0, 2.0, 2.5}));            // markers on both range edges are kept, shifted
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
        const Qt::KeyboardModifiers mods[] = {Qt::ControlModifier | Qt::AltModifier, Qt::MetaModifier, Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier};
        for (const KeyCmd& c : Keymap::commands()) {
            const QKeySequence ks(QKeyCombination(mods[n / 26 % 3], Qt::Key(Qt::Key_A + n % 26)));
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
             {Qt::Key_K, Qt::AltModifier}, {Qt::Key_J, Qt::AltModifier}, {Qt::Key_L, Qt::AltModifier}, {Qt::Key_Delete, {}}, {Qt::Key_Backspace, {}},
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
        NR(x.clips[3].start, 3.0); NR(x.clips[3].end(), 3.5); NR(x.clips[1].start, 2.5); NR(x.clips[1].length(), 2.0);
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
    r.go("volume up", F, {0}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) { NR(x.clips[0].volume, std::pow(10, 1 / 20.0)); });
    r.go("volume down", F, {0}, 0, true, key(Qt::Key_Comma, Qt::ControlModifier), [&](const Timeline& x) { NR(x.clips[0].volume, std::pow(10, -1 / 20.0)); });
    r.go("volume on a text clip", F, {4}, 0, false, key(Qt::Key_Period, Qt::ControlModifier));
    r.go("volume on a locked clip", locked(F, 0), {0}, 0, false, key(Qt::Key_Period, Qt::ControlModifier));
    r.go("volume up at 2.0", [&] { Timeline t = F; t.clips[0].volume = 2; return t; }(), {0}, 0, false, key(Qt::Key_Period, Qt::ControlModifier));
    r.go("volume down at 0", [&] { Timeline t = F; t.clips[0].volume = 0; return t; }(), {0}, 0, false, key(Qt::Key_Comma, Qt::ControlModifier));
    r.go("volume up from 0", [&] { Timeline t = F; t.clips[0].volume = 0; return t; }(), {0}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) { CK(x.clips[0].volume > 0); });
    r.go("volume up near 2.0 clamps", [&] { Timeline t = F; t.clips[0].volume = 1.95; return t; }(), {0}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) { NR(x.clips[0].volume, 2.0); });
    r.go("volume, text and video selected", F, {0, 4}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) { NR(x.clips[4].volume, 1); });
    r.go("volume on audio and video", F, {0, 5}, 0, true, key(Qt::Key_Period, Qt::ControlModifier), [&](const Timeline& x) { NR(x.clips[5].volume, std::pow(10, 1 / 20.0)); });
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
    r.go("keyframe add", F, {0}, 1.0, true, key(Qt::Key_K, Qt::AltModifier), [&](const Timeline& x) { CK(x.clips[0].keys.size() == 1); NR(x.clips[0].keys[0].t, 1.0); });
    r.go("keyframe outside the clip", F, {0}, 3.0, false, key(Qt::Key_K, Qt::AltModifier));
    r.go("keyframe nothing selected", F, {}, 1.0, false, key(Qt::Key_K, Qt::AltModifier));
    r.go("keyframe on a clip of a locked track", locked(F, 0), {}, 1.0, false, [&] { r.press(Qt::Key_BracketRight); r.press(Qt::Key_K, Qt::AltModifier); });
    r.go("keyframe at the clip end", F, {0}, 2.5 - 1e-9, true, key(Qt::Key_K, Qt::AltModifier), [&](const Timeline& x) { keysSane(x.clips[0]); });
    {
        Timeline t = F;
        for (double u : {0.5, 1.5}) { Keyframe k; k.t = u; k.tf.x = u; t.clips[0].keys.push_back(k); }
        r.go("keyframe remove", t, {0}, 0.5, true, key(Qt::Key_K, Qt::AltModifier), [&](const Timeline& x) { CK(x.clips[0].keys.size() == 1); });
        r.go("keyframe remove within half a frame", t, {0}, 0.5 + 0.4 * f, true, key(Qt::Key_K, Qt::AltModifier), [&](const Timeline& x) { CK(x.clips[0].keys.size() == 1); });
        r.go("keyframe between two", t, {0}, 1.0, true, key(Qt::Key_K, Qt::AltModifier), [&](const Timeline& x) { CK(x.clips[0].keys.size() == 3); keysSane(x.clips[0]); NR(x.clips[0].keys[1].tf.x, 1.0); });
        Timeline one = F; { Keyframe k; k.t = 1; k.tf.x = 0.3; one.clips[0].keys.push_back(k); }
        r.go("remove the last keyframe keeps its value", one, {0}, 1.0, true, key(Qt::Key_K, Qt::AltModifier), [&](const Timeline& x) { CK(x.clips[0].keys.empty()); NR(x.clips[0].tf.x, 0.3); });
        r.go("next keyframe with none ahead", t, {0}, 1.5, false, key(Qt::Key_L, Qt::AltModifier));
        r.go("previous keyframe with none behind", t, {0}, 0.5, false, key(Qt::Key_J, Qt::AltModifier));
        ctx = "next keyframe moves the playhead";
        r.load(t, {0}, 0.0); r.press(Qt::Key_L, Qt::AltModifier); NR(A::head(r.w), 0.5);
        r.press(Qt::Key_L, Qt::AltModifier); NR(A::head(r.w), 1.5);
        r.press(Qt::Key_L, Qt::AltModifier); NR(A::head(r.w), 1.5);
        r.press(Qt::Key_J, Qt::AltModifier); NR(A::head(r.w), 0.5);
        CK(r.undos() == 0);
        Timeline sp = F; sp.clips[1].speed = 2; sp.clips[1].out = 2.5; sp.clips[2].start = 3.75;
        r.go("keyframe on a speed 2 clip", sp, {1}, 3.0, true, key(Qt::Key_K, Qt::AltModifier), [&](const Timeline& x) { NR(x.clips[1].keys[0].t, 0.5); });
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
        A::seek(r.w, 0.0); r.press(Qt::Key_M, Qt::ShiftModifier); NR(A::head(r.w), 3.0);
        r.press(Qt::Key_M, Qt::ShiftModifier); NR(A::head(r.w), 3.0);
        r.press(Qt::Key_M, Qt::AltModifier | Qt::ShiftModifier); NR(A::head(r.w), 0.0);
        r.press(Qt::Key_M, Qt::AltModifier | Qt::ShiftModifier); NR(A::head(r.w), 0.0);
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
                 {Qt::Key_K, Qt::AltModifier}, {Qt::Key_E, Qt::ControlModifier}, {Qt::Key_S, Qt::ControlModifier}, {Qt::Key_I, Qt::ControlModifier}, {Qt::Key_Equal, Qt::ControlModifier}}) {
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

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    useDataTemp();
    theme::apply();
    installEditKeysGuard(qApp);
    modelTests();
    cropTests();
    keymapTests();
    projectTests();
    {
        Rig r;
        commandTests(r);
    }
    windowTests();
    if (fails) { std::printf("qa_test: %d checks FAILED\n", fails); return 1; }
    std::printf("qa_test OK\n");
    return 0;
}
