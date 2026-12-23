#include "keymap.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

const char* const Keymap::kCapCut = "CapCut";
const char* const Keymap::kClassic = "FrameDeck classic";

// id, name, category, CapCut keys, classic keys (nullptr = same as CapCut)
const std::vector<KeyCmd>& Keymap::commands() {
    static const std::vector<KeyCmd> c = {
        {"play", "Play / pause", "Playback", "Space", nullptr},
        {"stepBack", "Back 1 frame", "Playback", "Left", nullptr},
        {"stepFwd", "Forward 1 frame", "Playback", "Right", nullptr},
        {"back5", "Back 5 frames", "Playback", "Shift+Left", ""},
        {"fwd5", "Forward 5 frames", "Playback", "Shift+Right", ""},
        {"back1s", "Back 1 second", "Playback", "", "Shift+Left"},
        {"fwd1s", "Forward 1 second", "Playback", "", "Shift+Right"},
        {"prevCut", "Previous cut", "Playback", "Up", nullptr},
        {"nextCut", "Next cut", "Playback", "Down", nullptr},
        {"toStart", "Go to start", "Playback", "Home", nullptr},
        {"toEnd", "Go to end", "Playback", "End", nullptr},
        {"shuttleBack", "Play backward (again: faster)", "Playback", "J", nullptr},
        {"shuttleStop", "Stop", "Playback", "K", nullptr},
        {"shuttleFwd", "Play forward (again: faster)", "Playback", "L", nullptr},

        {"split", "Split at playhead", "Edit", "Ctrl+B", "S"},
        {"splitAll", "Split all unlocked tracks at playhead", "Edit", "Ctrl+Shift+B", nullptr},
        {"trimLeft", "Delete left of playhead", "Edit", "Q", nullptr},
        {"trimRight", "Delete right of playhead", "Edit", "W", nullptr},
        {"delete", "Delete", "Edit", "Delete|Backspace", "Delete"},
        {"rippleDelete", "Ripple delete", "Edit", "Shift+Delete", nullptr},
        {"undo", "Undo", "Edit", "Ctrl+Z", nullptr},
        {"redo", "Redo", "Edit", "Ctrl+Shift+Z|Ctrl+Y", "Ctrl+Y"},
        {"cut", "Cut", "Edit", "Ctrl+X", nullptr},
        {"copy", "Copy", "Edit", "Ctrl+C", nullptr},
        {"paste", "Paste", "Edit", "Ctrl+V", nullptr},
        {"copyAttr", "Copy attributes", "Edit", "Ctrl+Shift+C", nullptr},
        {"pasteAttr", "Paste attributes", "Edit", "Ctrl+Shift+V", nullptr},
        {"duplicate", "Duplicate", "Edit", "Ctrl+D", nullptr},
        {"text", "Add text", "Edit", "Ctrl+T", "T"},
        {"freeze", "Freeze frame", "Edit", "", nullptr},
        {"detach", "Detach audio", "Edit", "Ctrl+Shift+S", ""},

        {"selectAll", "Select all", "Selection", "Ctrl+A", nullptr},
        {"deselect", "Deselect all", "Selection", "Alt+X", nullptr},
        {"selPrev", "Select the clip to the left", "Selection", "[", nullptr},
        {"selNext", "Select the clip to the right", "Selection", "]", nullptr},
        {"selUnder", "Select all clips under the playhead", "Selection", "Shift+X", nullptr},

        {"selectMode", "Select mode", "Tools", "A", nullptr},
        {"bladeMode", "Split (blade) mode", "Tools", "B", nullptr},
        {"cancel", "Cancel / leave full screen / back to select mode", "Tools", "Esc", nullptr},

        {"toggleClip", "Clip on / off", "Clip", "V", nullptr},
        {"group", "Group clips", "Clip", "Ctrl+G", nullptr},
        {"ungroup", "Ungroup clips", "Clip", "Ctrl+Shift+G", nullptr},
        {"compound", "Create compound clip", "Clip", "Alt+G", nullptr},
        {"breakCompound", "Undo compound clip", "Clip", "Alt+Shift+G", nullptr},
        {"adjustLayer", "Add adjustment layer", "Clip", "", nullptr},
        {"nudgeBack", "Nudge selected clips 1 frame back", "Clip", "Alt+Left", nullptr},
        {"nudgeFwd", "Nudge selected clips 1 frame forward", "Clip", "Alt+Right", nullptr},
        {"trackUp", "Move selected clips one track up", "Clip", "Ctrl+Up", nullptr},
        {"trackDown", "Move selected clips one track down", "Clip", "Ctrl+Down", nullptr},
        {"volUp", "Volume +0.1 dB", "Clip", "Ctrl+.", nullptr},
        {"volDown", "Volume -0.1 dB", "Clip", "Ctrl+,", nullptr},
        {"rotate", "Rotate 90 degrees", "Clip", "R", nullptr},
        {"resetTransform", "Reset position, scale, rotation, opacity", "Clip", "Ctrl+Shift+R", nullptr},
        {"slowZoom", "Slow zoom on / off (zoom in, zoom out, none)", "Clip", "Alt+Z", nullptr},
        {"speed", "Open speed settings", "Clip", "Ctrl+R", nullptr},
        {"curveSpeed", "Open the speed curve", "Clip", "Shift+B", nullptr},
        {"keyframe", "Add / remove keyframe at playhead", "Clip", "Alt+Shift+K", "Alt+K"},
        {"keyPanel", "Keyframe panel on / off", "Clip", "Alt+K", ""},
        {"prevKey", "Previous keyframe", "Clip", "Alt+J", nullptr},
        {"nextKey", "Next keyframe", "Clip", "Alt+L", nullptr},

        {"zoomIn", "Timeline zoom in", "Timeline", "Ctrl+=", "+|="},
        {"zoomOut", "Timeline zoom out", "Timeline", "Ctrl+-", "-"},
        {"fit", "Fit timeline to window", "Timeline", "Shift+Z", nullptr},
        {"magnet", "Main-track magnet on / off", "Timeline", "P", nullptr},
        {"previewAxis", "Preview under the mouse on / off", "Timeline", "S", ""},
        {"linkage", "Linkage on / off", "Timeline", "`|Shift+~", nullptr},
        {"snap", "Snapping on / off", "Timeline", "N", nullptr},

        {"marker", "Add marker", "Markers and range", "M", nullptr},
        {"markerColor", "Add marker with a new colour", "Markers and range", "Alt+M", nullptr},
        {"nextMarker", "Next marker", "Markers and range", "Shift+M", nullptr},
        {"prevMarker", "Previous marker", "Markers and range", "Alt+Shift+M", nullptr},
        {"setIn", "Set range start (in)", "Markers and range", "I", nullptr},
        {"setOut", "Set range end (out)", "Markers and range", "O", nullptr},
        {"clearRange", "Clear range", "Markers and range", "Ctrl+Shift+X", nullptr},

        {"new", "New project", "File", "Ctrl+N", nullptr},
        {"open", "Open project", "File", "Ctrl+O", nullptr},
        {"save", "Save", "File", "Ctrl+S", nullptr},
        {"saveAs", "Save as", "File", "Ctrl+Alt+S", "Ctrl+Shift+S"},
        {"import", "Import media", "File", "Ctrl+I", nullptr},
        {"still", "Save this frame as a picture", "File", "Ctrl+Shift+E", nullptr},
        {"importSrt", "Import subtitles (SRT)", "File", "", nullptr},
        {"exportSrt", "Export subtitles (SRT)", "File", "", nullptr},
        {"relink", "Find moved files", "File", "", nullptr},
        {"export", "Export", "File", "Ctrl+E", nullptr},
        {"quit", "Quit", "File", "Ctrl+Q", nullptr},

        {"fullscreen", "Full-screen preview", "View", "Ctrl+Shift+F|F11", "F11"},
        {"playerZoomIn", "Zoom in on the picture", "View", "Alt+Shift+=|Alt+Shift++", nullptr},
        {"playerZoomOut", "Zoom out of the picture", "View", "Alt+Shift+-|Alt+Shift+_", nullptr},
        {"playerFit", "Fit the picture", "View", "Alt+Shift+Z", nullptr},
        {"rulers", "Rulers on / off", "View", "Ctrl+Alt+R", nullptr},
        {"guides", "Guides on / off", "View", "Ctrl+;", nullptr},
        {"scopes", "Colour scopes on / off", "View", "Alt+S", nullptr},
        {"meter", "Sound meter on / off", "View", "", nullptr},
        {"prefs", "Preferences", "View", "Ctrl+Shift+P", nullptr},
        {"keys", "Shortcut editor", "View", "Ctrl+Alt+K", nullptr},
        {"cheat", "Show keyboard shortcuts", "View", "Shift+?", nullptr},
    };
    return c;
}

// A sequence that Qt could not parse is not empty: it holds Key_unknown parts. It must never be stored.
static bool usable(const QKeySequence& k) {
    if (k.isEmpty()) return false;
    for (int i = 0; i < k.count(); ++i) if (k[i].key() == Qt::Key_unknown) return false;
    return true;
}

static QList<QKeySequence> parse(const QString& s) {
    QList<QKeySequence> out;
    for (const QString& p : s.split('|', Qt::SkipEmptyParts)) out << QKeySequence(p, QKeySequence::PortableText);
    return out;
}

Keymap::Keymap(const QString& dataDir) : path(dataDir + "/cache/keys.json") { load(); }

const KeyCmd* Keymap::find(const QString& id) const {
    for (const KeyCmd& c : commands()) if (id == c.id) return &c;
    return nullptr;
}

void Keymap::setPreset(const QString& name) {
    if (!presets().contains(name) || name == preset_) return;
    preset_ = name;
    over.clear();
    save();
    emit changed();
}

QList<QKeySequence> Keymap::defaults(const QString& id) const {
    const KeyCmd* c = find(id);
    if (!c) return {};
    return parse(preset_ == kClassic && c->classic ? c->classic : c->cap);
}

QList<QKeySequence> Keymap::keys(const QString& id) const {
    const auto it = over.constFind(id);
    return it != over.constEnd() ? *it : defaults(id);
}

QString Keymap::text(const QString& id) const {
    const auto k = keys(id);
    return k.isEmpty() ? QString() : k[0].toString(QKeySequence::NativeText);
}

void Keymap::setKeys(const QString& id, QList<QKeySequence> list) {
    if (!find(id)) return;
    QList<QKeySequence> clean;
    for (const QKeySequence& k : list) if (usable(k) && !clean.contains(k)) clean << k;
    if (clean == defaults(id)) over.remove(id); else over[id] = clean;
    save();
    emit changed();
}

void Keymap::reset(const QString& id) {
    if (over.remove(id)) { save(); emit changed(); }
}

void Keymap::resetAll() {
    over.clear();
    save();
    emit changed();
}

QString Keymap::conflict(const QString& id, const QKeySequence& ks) const {
    for (const KeyCmd& c : commands()) if (id != c.id && keys(c.id).contains(ks)) return c.id;
    return {};
}

void Keymap::load() {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (presets().contains(o["preset"].toString())) preset_ = o["preset"].toString();
    const QJsonObject k = o["keys"].toObject();
    // Table order decides: a key goes to the first command that lists it, and the user's lists beat the preset's own keys.
    QSet<QKeySequence> taken;
    QSet<QString> listed;
    for (const KeyCmd& c : commands()) {
        const QJsonArray arr = k.value(c.id).toArray();
        if (!k.value(c.id).isArray()) continue;
        QList<QKeySequence> l;
        for (const QJsonValue& v : arr) {
            const QKeySequence ks = v.isString() ? QKeySequence(v.toString(), QKeySequence::PortableText) : QKeySequence();
            if (usable(ks) && !l.contains(ks) && !taken.contains(ks)) l << ks;
        }
        if (l.isEmpty() && !arr.isEmpty()) continue;     // nothing usable in it: the command keeps its keys
        listed.insert(c.id);
        taken.unite(QSet<QKeySequence>(l.begin(), l.end()));
        if (l != defaults(c.id)) over[c.id] = l;
    }
    for (const KeyCmd& c : commands()) {
        if (listed.contains(c.id)) continue;
        QList<QKeySequence> d = defaults(c.id);
        if (d.removeIf([&](const QKeySequence& ks) { return taken.contains(ks); })) over[c.id] = d;
    }
}

void Keymap::save() const {
    if (preset_ == kCapCut && over.isEmpty()) { QFile::remove(path); return; }
    QJsonObject keys;
    for (auto it = over.begin(); it != over.end(); ++it) {
        QJsonArray a;
        for (const QKeySequence& k : it.value()) a << k.toString(QKeySequence::PortableText);
        keys[it.key()] = a;
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(QJsonObject{{"preset", preset_}, {"keys", keys}}).toJson());
}
