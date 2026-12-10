#pragma once
#include "keymap.h"
#include <QDialog>

class QComboBox;
class QLineEdit;
class QScrollArea;

// Every command with its keys, grouped by category and searchable. Click a key box, then press the new
// keys (Esc cancels, Backspace removes that key). A key another command uses asks "Replace?" right in the row.
// Changes go straight into the Keymap (which saves them).
class KeysDialog : public QDialog {
public:
    explicit KeysDialog(Keymap* km, QWidget* parent = nullptr);
private:
    void rebuild();
    void assign(const QString& id, int index, const QKeySequence& ks);   // asks first when ks is taken
    void put(const QString& id, int index, const QKeySequence& ks);      // index past the end = add a key
    Keymap* km;
    QLineEdit* search;
    QComboBox* preset;
    QScrollArea* scroll;
    struct Pending { QString id, other; int index = -1; QKeySequence ks; } pending;   // a key waiting for "Replace?"
};

// The `?` overlay: all current keys, read only. Fades in (150 ms, none with reduced motion).
void toggleCheatSheet(QWidget* window, const Keymap& km);
bool closeCheatSheet(QWidget* window);       // true if one was open
