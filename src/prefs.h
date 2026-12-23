#pragma once
#include <QDialog>
#include <functional>
#include <QString>

// What the user chose in the Preferences window: <dir>/cache/prefs.json. Unknown or wrong values keep the default.
struct Prefs {
    int previewQuality = 0;        // 0 full, 1 half, 2 quarter
    double photoSeconds = 5;       // length of a new photo on the timeline
    int autosaveSeconds = 60;
    int stepFrames = 5;            // Shift + arrow keys
    bool proxies = true;           // small preview copies of large clips
    bool meter = true;             // sound meter next to the preview
    bool scopes = false;           // colour scopes next to the preview

    static Prefs load(const QString& dir);
    bool save(const QString& dir) const;
};

// Preferences window; prefs() is the choice after exec(). `clean` deletes the cache files that no open media uses and
// returns the bytes it freed.
class PrefsDialog : public QDialog {
public:
    PrefsDialog(const Prefs& p, const QString& cacheDir, std::function<qint64()> clean, QWidget* parent = nullptr);
    Prefs prefs() const { return p; }
private:
    Prefs p;
};
