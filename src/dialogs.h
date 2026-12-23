#pragma once
#include "exporter.h"
#include <QDialog>
#include <QElapsedTimer>
#include <QSize>
#include <atomic>

// Testable helpers behind the export dialog, window title and cut navigation.
inline const char* const kExportPresets[] = {"Canvas", "2160p", "1440p", "1080p", "720p", "480p"};
inline const char* const kExportQualities[] = {"Low", "Medium", "High", "Max"};
inline const int kExportFps[] = {0, 24, 25, 30, 50, 60, 15, 10};   // 0 = canvas fps
struct ExportTarget { const char* name; int preset, fps, quality; const char* suffix; };   // indexes of the lists above
inline const ExportTarget kExportTargets[] = {
    {"Video (MP4)", 0, 0, 2, "mp4"}, {"YouTube 1080p", 3, 0, 2, "mp4"}, {"YouTube 4K", 1, 0, 3, "mp4"},
    {"TikTok, Reels, Shorts", 3, 3, 2, "mp4"}, {"Instagram post", 3, 3, 1, "mp4"}, {"Small file for chat", 4, 3, 0, "mp4"},
    {"Animated picture (GIF)", 5, 6, 2, "gif"}, {"Sound only (MP3)", 0, 0, 2, "mp3"}, {"Sound only (WAV)", 0, 0, 2, "wav"}};

QSize exportSize(const Timeline& tl, int preset);             // index into kExportPresets; keeps the canvas aspect, even sides
int exportKbps(QSize size, double fps, int quality);          // index into kExportQualities; grows with pixels and fps
QString windowTitle(const QString& path, bool modified);      // "name* - FrameDeck"
double nextCut(const Timeline& tl, double t);                 // next clip start/end after t on any track; t when none
Timeline cropToRange(const Timeline& tl, double in, double out);   // only [in, out], moved to start at 0 (clips cut at the edges, markers shifted)

// Arrows, Home/End, PageUp/Down are app-wide playhead shortcuts. This lets a focused number box, slider,
// drop-down or list keep those keys (Qt's ShortcutOverride), so editing values with the keyboard works.
void installEditKeysGuard(QObject* app);
double prevCut(const Timeline& tl, double t);                 // previous one before t, or 0

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QThread;

// Settings form. Read the choice with settings() after exec() (or without it, in tests).
// A range (out > in) adds a "Range only" box, checked: the caller then exports cropToRange(tl, in, out).
class ExportDialog : public QDialog {
public:
    ExportDialog(const Timeline& tl, const QString& path, QWidget* parent = nullptr, std::pair<double, double> range = {0, 0});
    ExportSettings settings() const;
    bool rangeOnly() const;
private:
    void refresh();
    Timeline tl;
    std::pair<double, double> range;
    QCheckBox* rangeBox = nullptr;
    QString suffix() const;
    QComboBox *target, *preset, *fps, *quality;
    QLineEdit* pathEdit;
    QLabel* info;
};

// Tick boxes for the attributes in `available` (Attribute bits); what was unticked stays unticked next time.
class AttributesDialog : public QDialog {
public:
    AttributesDialog(int available, QWidget* parent = nullptr);
    int chosen() const;
private:
    std::vector<std::pair<int, QCheckBox*>> boxes;
};

// Runs exportTimeline() on a low-priority thread and shows percent, elapsed and time left.
// exec() returns when the export ends; error() is "" on success. Cancel (or Esc) stops it.
class ExportProgress : public QDialog {
public:
    ExportProgress(const Timeline& tl, const ExportSettings& s, QWidget* parent = nullptr);
    ~ExportProgress() override;
    QString error() const { return err; }
    bool cancelled() const { return cancel; }
    void reject() override;                      // = Cancel
private:
    Timeline tl;
    ExportSettings s;
    QString err;
    std::atomic<bool> cancel{false};
    std::atomic<double> pct{0};
    QThread* worker;
    QElapsedTimer clock;
    QProgressBar* bar;
    QLabel* text;
    QPushButton* cancelBtn;
};
