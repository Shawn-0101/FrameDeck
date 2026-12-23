#include "keymap.h"
#include "media.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSet>
#include <cstdio>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static QKeySequence K(const char* s) { return QKeySequence(QString(s), QKeySequence::PortableText); }

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    useDataTemp();
    const QString dir = dataDir() + "/tmp/keymap_test";
    QDir(dir).removeRecursively();

    // table: unique ids, and no key used twice inside either preset
    QSet<QString> ids;
    for (const KeyCmd& c : Keymap::commands()) { CHECK(!ids.contains(c.id)); ids.insert(c.id); }
    CHECK(ids.size() == int(Keymap::commands().size()));
    for (const QString& p : Keymap::presets()) {
        Keymap km(dir);
        km.setPreset(p);
        QSet<QKeySequence> seen;
        for (const KeyCmd& c : Keymap::commands())
            for (const QKeySequence& k : km.keys(c.id)) {
                if (seen.contains(k)) std::printf("  %s: %s used twice\n", qPrintable(p), qPrintable(k.toString()));
                CHECK(!seen.contains(k));
                seen.insert(k);
            }
    }
    QDir(dir).removeRecursively();

    // CapCut defaults
    Keymap km(dir);
    CHECK(km.preset() == Keymap::kCapCut);
    CHECK(km.keys("split") == QList<QKeySequence>{K("Ctrl+B")});
    CHECK(km.keys("splitAll") == QList<QKeySequence>{K("Ctrl+Shift+B")});
    CHECK(km.keys("trimLeft") == QList<QKeySequence>{K("Q")} && km.keys("trimRight") == QList<QKeySequence>{K("W")});
    CHECK(km.keys("delete") == (QList<QKeySequence>{K("Delete"), K("Backspace")}));
    CHECK(km.keys("redo") == (QList<QKeySequence>{K("Ctrl+Shift+Z"), K("Ctrl+Y")}));
    CHECK(km.keys("fwd5") == QList<QKeySequence>{K("Shift+Right")} && km.keys("fwd1s").isEmpty());
    CHECK(km.keys("fullscreen").contains(K("F11")) && km.keys("fullscreen").contains(K("Ctrl+Shift+F")));
    CHECK(km.keys("cheat") == QList<QKeySequence>{K("Shift+?")});
    CHECK(km.keys("keyframe") == QList<QKeySequence>{K("Alt+Shift+K")} && km.keys("detach") == QList<QKeySequence>{K("Ctrl+Shift+S")});
    CHECK(km.keys("saveAs") == QList<QKeySequence>{K("Ctrl+Alt+S")});
    CHECK(km.keys("nope").isEmpty() && !km.find("nope"));
    CHECK(!QFile::exists(dir + "/cache/keys.json"));

    // conflicts: another command's key is reported, the command's own key is not
    CHECK(km.conflict("split", K("Q")) == "trimLeft");
    CHECK(km.conflict("split", K("Ctrl+B")).isEmpty());
    CHECK(km.conflict("split", K("Ctrl+Alt+B")).isEmpty());
    CHECK(km.conflict("freeze", K("Delete")) == "delete");

    // override: saved (only that id), read back by a new Keymap
    int changes = 0;
    QObject::connect(&km, &Keymap::changed, [&] { ++changes; });
    km.setKeys("split", {K("Ctrl+Alt+B")});
    CHECK(changes == 1 && km.custom("split") && km.keys("split") == QList<QKeySequence>{K("Ctrl+Alt+B")});
    CHECK(km.conflict("trimLeft", K("Ctrl+Alt+B")) == "split" && km.conflict("trimLeft", K("Ctrl+B")).isEmpty());
    km.setKeys("freeze", {});                                  // an empty list is an override too
    km.setKeys("trimRight", {K("W")});                         // the default again: not an override
    CHECK(!km.custom("trimRight") && changes == 3);
    {
        QFile f(dir + "/cache/keys.json");
        CHECK(f.open(QIODevice::ReadOnly));
        const QByteArray j = f.readAll();
        CHECK(j.contains("\"split\"") && !j.contains("trimRight") && !j.contains("\"play\""));
        Keymap again(dir);
        CHECK(again.keys("split") == QList<QKeySequence>{K("Ctrl+Alt+B")} && again.custom("split"));
        CHECK(again.keys("trimLeft") == QList<QKeySequence>{K("Q")} && !again.custom("trimLeft"));
    }
    km.reset("split");
    CHECK(km.keys("split") == QList<QKeySequence>{K("Ctrl+B")} && !km.custom("split"));

    // presets: classic has the old keys and drops the changes; the choice is saved
    km.setKeys("marker", {K("Ctrl+M")});
    km.setPreset(Keymap::kClassic);
    CHECK(km.keys("split") == QList<QKeySequence>{K("S")} && km.keys("text") == QList<QKeySequence>{K("T")});
    CHECK(km.keys("redo") == QList<QKeySequence>{K("Ctrl+Y")} && km.keys("fwd1s") == QList<QKeySequence>{K("Shift+Right")});
    CHECK(km.keys("zoomIn") == (QList<QKeySequence>{K("+"), K("=")}) && km.keys("back5").isEmpty());
    CHECK(km.keys("marker") == QList<QKeySequence>{K("M")} && !km.custom("marker") && !km.custom("freeze"));
    CHECK(Keymap(dir).preset() == Keymap::kClassic);
    km.setKeys("split", {K("X")});
    km.resetAll();                                             // keeps the preset
    CHECK(km.preset() == Keymap::kClassic && km.keys("split") == QList<QKeySequence>{K("S")});
    km.setPreset(Keymap::kCapCut);
    CHECK(km.keys("split") == QList<QKeySequence>{K("Ctrl+B")} && !QFile::exists(dir + "/cache/keys.json"));

    // a damaged file is ignored
    QDir().mkpath(dir + "/cache");
    QFile f(dir + "/cache/keys.json");
    CHECK(f.open(QIODevice::WriteOnly));
    f.write("{ not json");
    f.close();
    CHECK(Keymap(dir).keys("split") == QList<QKeySequence>{K("Ctrl+B")});

    QDir(dir).removeRecursively();
    if (fails) return 1;
    std::printf("keymap_test OK\n");
    return 0;
}
