#pragma once
#include <QStringList>
#include <QWidget>

// Recent projects: <root>/cache/recent.json (a JSON list of paths, newest first, at most 10).
// Never QSettings or the registry. `root` is the data folder.
QStringList loadRecent(const QString& root);
void addRecent(const QString& root, const QString& path);       // moves an existing entry to the top
void removeRecent(const QString& root, const QString& path);

// Shown at launch when no project is loaded: New / Open, the recent list, and a drop target for media folders.
class StartScreen : public QWidget {
    Q_OBJECT
public:
    explicit StartScreen(QString root, QWidget* parent = nullptr);
    void reload();                                   // read the recent list again

signals:
    void newRequested();
    void openRequested();
    void recentRequested(const QString& path);
    void mediaDropped(const QStringList& paths);     // files or folders dragged onto the screen

protected:
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent*) override { dropping = false; update(); }
    void dropEvent(QDropEvent* e) override;
    void paintEvent(QPaintEvent*) override;

private:
    QString root;
    QWidget* list;
    bool dropping = false;
};
