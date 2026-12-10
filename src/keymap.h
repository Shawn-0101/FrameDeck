#pragma once
#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QString>
#include <vector>

// One editor command. Keys are PortableText sequences joined with '|' ("" = none).
// `classic` null = same keys as `cap`.
struct KeyCmd {
    const char *id, *name, *category, *cap, *classic;
};

// All shortcuts of the editor: the built-in table, the chosen preset, and the user's changes on top.
// Only changed commands are saved, to <dataDir>/cache/keys.json (written after every change, read in the constructor).
class Keymap : public QObject {
    Q_OBJECT
public:
    static const char* const kCapCut;
    static const char* const kClassic;
    static const std::vector<KeyCmd>& commands();
    static QStringList presets() { return {kCapCut, kClassic}; }

    explicit Keymap(const QString& dataDir);

    const KeyCmd* find(const QString& id) const;
    QString preset() const { return preset_; }
    void setPreset(const QString& name);                  // drops the user's changes
    QList<QKeySequence> defaults(const QString& id) const;   // of the current preset
    QList<QKeySequence> keys(const QString& id) const;
    QString text(const QString& id) const;                // first key, native text ("" = none)
    bool custom(const QString& id) const { return over.contains(id); }
    bool anyCustom() const { return !over.isEmpty(); }
    void setKeys(const QString& id, QList<QKeySequence> list);
    void reset(const QString& id);
    void resetAll();                                      // the preset's own keys again
    QString conflict(const QString& id, const QKeySequence& ks) const;   // id of another command that uses ks, "" = free

signals:
    void changed();

private:
    void load();
    void save() const;
    QString path;
    QString preset_ = kCapCut;
    QHash<QString, QList<QKeySequence>> over;
};
