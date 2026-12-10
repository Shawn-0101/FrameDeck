#include "keysdialog.h"
#include "theme.h"
#include <QtWidgets>
#include <algorithm>

namespace {

// A key box: click it, then press the new keys.
class KeyChip : public QPushButton {
public:
    std::function<void(const QKeySequence&)> onKey;
    std::function<void()> onClear;

    KeyChip(const QString& text, QWidget* parent) : QPushButton(text, parent), label(text) {
        setObjectName("chip");
        setCursor(Qt::PointingHandCursor);
        connect(this, &QPushButton::clicked, this, [this] { mark(true); setFocus(); });
    }

protected:
    bool event(QEvent* e) override {
        if (!capturing) return QPushButton::event(e);
        if (e->type() == QEvent::ShortcutOverride) { e->accept(); return true; }   // no app shortcut may take the key
        if (e->type() == QEvent::KeyPress) { press(static_cast<QKeyEvent*>(e)); return true; }
        return QPushButton::event(e);
    }
    void focusOutEvent(QFocusEvent* e) override { mark(false); QPushButton::focusOutEvent(e); }

private:
    void mark(bool on) {
        if (capturing == on) return;
        capturing = on;
        setText(on ? "Press keys..." : label);
        setProperty("capturing", on);
        style()->unpolish(this);
        style()->polish(this);
    }
    void press(QKeyEvent* e) {
        const int k = e->key();
        if (k == Qt::Key_Shift || k == Qt::Key_Control || k == Qt::Key_Alt || k == Qt::Key_Meta || k == Qt::Key_AltGr || k == Qt::Key_CapsLock)
            return;                                                    // wait for the real key
        const Qt::KeyboardModifiers m = e->modifiers() & ~Qt::KeypadModifier;
        mark(false);
        if (k == Qt::Key_Escape && !m) return;
        if (k == Qt::Key_Backspace && !m && onClear) { onClear(); return; }
        onKey(QKeySequence(QKeyCombination(m, Qt::Key(k))));
    }
    QString label;
    bool capturing = false;
};

QString nativeText(const QKeySequence& k) { return k.toString(QKeySequence::NativeText); }

}  // namespace

KeysDialog::KeysDialog(Keymap* keymap, QWidget* parent) : QDialog(parent), km(keymap) {
    setWindowTitle("Keyboard shortcuts");
    resize(760, 680);
    setStyleSheet(QString(
        "QLabel#keysHeading { color: %1; font-weight: 600; padding-top: 12px; }"
        "QPushButton#chip { background: %2; border: 1px solid %3; border-radius: %4px; padding: 2px 8px; min-width: 16px; color: %5; }"
        "QPushButton#chip:hover { background: %3; }"
        "QPushButton#chip[capturing=\"true\"] { border-color: %6; color: %6; }"
        "QLabel#conflict { color: %7; }")
        .arg(theme::t1.name(), theme::bg3.name(), theme::hover.name()).arg(theme::kRadius - 2)
        .arg(theme::t0.name(), theme::accent.name(), theme::warn.name()));

    search = new QLineEdit;
    search->setObjectName("search");
    search->setPlaceholderText("Search commands or keys");
    search->setClearButtonEnabled(true);
    preset = new QComboBox;
    preset->setObjectName("preset");
    preset->addItems(Keymap::presets());
    preset->setCurrentText(km->preset());
    auto* resetAll = new QPushButton("Reset all");
    resetAll->setObjectName("resetAll");
    scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* hint = new QLabel("Click a key box, then press the new keys.  Esc cancels, Backspace removes the key.");
    hint->setStyleSheet(QString("color: %1;").arg(theme::t2.name()));

    auto* top = new QHBoxLayout;
    top->addWidget(search, 1);
    top->addWidget(new QLabel("Preset"));
    top->addWidget(preset);
    top->addWidget(resetAll);
    auto* v = new QVBoxLayout(this);
    v->setSpacing(theme::kSpace * 2);
    v->addLayout(top);
    v->addWidget(scroll, 1);
    v->addWidget(hint);

    connect(search, &QLineEdit::textChanged, this, [this] { rebuild(); });
    connect(preset, &QComboBox::activated, this, [this] {
        const QString name = preset->currentText();
        if (name == km->preset()) return;
        if (km->anyCustom() && QMessageBox::question(this, "Keyboard shortcuts", "Replace your custom shortcuts?",
                                                     QMessageBox::Yes | QMessageBox::Cancel) != QMessageBox::Yes) {
            preset->setCurrentText(km->preset());
            return;
        }
        pending = {};
        km->setPreset(name);
    });
    connect(resetAll, &QPushButton::clicked, this, [this] { pending = {}; km->resetAll(); });
    connect(km, &Keymap::changed, this, [this] { rebuild(); });
    rebuild();
}

void KeysDialog::rebuild() {
    const int keep = scroll->verticalScrollBar()->value();
    if (QWidget* old = scroll->takeWidget()) { old->setParent(nullptr); old->deleteLater(); }   // may run inside its own slot
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 8, 0);
    v->setSpacing(theme::kSpace);
    const QString q = search->text().trimmed().toLower();
    QString cat;
    bool any = false;
    for (const KeyCmd& c : Keymap::commands()) {
        const QString id = c.id;
        const QList<QKeySequence> keys = km->keys(id);
        QStringList texts;
        for (const QKeySequence& k : keys) texts << nativeText(k);
        if (!q.isEmpty() && !(QString(c.name) + " " + c.category + " " + texts.join(" ")).toLower().contains(q)) continue;
        any = true;
        if (cat != c.category) {
            cat = c.category;
            auto* h = new QLabel(cat);
            h->setObjectName("keysHeading");
            v->addWidget(h);
        }
        auto* row = new QWidget;
        row->setObjectName("row:" + id);
        auto* rv = new QVBoxLayout(row);
        rv->setContentsMargins(0, 0, 0, 0);
        rv->setSpacing(theme::kSpace);
        auto* h = new QHBoxLayout;
        h->setSpacing(theme::kSpace);
        h->addWidget(new QLabel(c.name), 1);
        for (int i = 0; i <= keys.size(); ++i) {                 // one box per key, then "+" to add another
            auto* chip = new KeyChip(i < keys.size() ? texts[i] : "+", row);
            chip->setProperty("cmd", id);
            chip->setProperty("slot", i);
            chip->setToolTip(i < keys.size() ? "Click, then press the new keys" : "Add another key");
            chip->onKey = [this, id, i](const QKeySequence& ks) { assign(id, i, ks); };
            if (i < keys.size()) chip->onClear = [this, id, i] {
                QList<QKeySequence> l = km->keys(id);
                l.removeAt(i);
                km->setKeys(id, l);
            };
            h->addWidget(chip);
        }
        auto* reset = new QPushButton("Reset");
        reset->setObjectName("resetKey");
        reset->setProperty("cmd", id);
        reset->setProperty("flat", true);
        reset->setVisible(km->custom(id));
        connect(reset, &QPushButton::clicked, this, [this, id] { pending = {}; km->reset(id); });
        h->addWidget(reset);
        rv->addLayout(h);
        if (pending.id == id) {
            auto* ch = new QHBoxLayout;
            auto* msg = new QLabel(QString("%1 is also used by \"%2\" — Replace?").arg(nativeText(pending.ks), QString(km->find(pending.other)->name)));
            msg->setObjectName("conflict");
            auto* yes = new QPushButton("Replace");
            yes->setObjectName("replace");
            auto* no = new QPushButton("Cancel");
            no->setObjectName("keep");
            ch->addStretch();
            ch->addWidget(msg);
            ch->addWidget(yes);
            ch->addWidget(no);
            rv->addLayout(ch);
            connect(yes, &QPushButton::clicked, this, [this] {
                const Pending p = pending;
                pending = {};
                QList<QKeySequence> o = km->keys(p.other);
                o.removeAll(p.ks);
                km->setKeys(p.other, o);
                put(p.id, p.index, p.ks);
            });
            connect(no, &QPushButton::clicked, this, [this] { pending = {}; rebuild(); });
        }
        v->addWidget(row);
    }
    if (!any) v->addWidget(new QLabel("No command matches."));
    v->addStretch();
    scroll->setWidget(w);
    QTimer::singleShot(0, scroll, [this, keep] { scroll->verticalScrollBar()->setValue(keep); });
}

void KeysDialog::assign(const QString& id, int index, const QKeySequence& ks) {
    pending = {};
    if (const QString other = km->conflict(id, ks); !other.isEmpty()) {
        pending = {id, other, index, ks};
        rebuild();
        return;
    }
    put(id, index, ks);
}

void KeysDialog::put(const QString& id, int index, const QKeySequence& ks) {
    QList<QKeySequence> l = km->keys(id);
    if (index >= 0 && index < l.size()) l[index] = ks; else l << ks;
    km->setKeys(id, l);
}

// ---- the `?` overlay ----

namespace {
void dismiss(QWidget* s) {
    s->setObjectName({});                          // findChild no longer sees it while it waits to be deleted
    s->hide();
    s->deleteLater();
}

class Sheet : public QFrame {
public:
    Sheet(QWidget* win, const Keymap& km) : QFrame(win) {
        setObjectName("cheatSheet");
        setAttribute(Qt::WA_StyledBackground);
        setStyleSheet(QString("QFrame#cheatSheet { background: %1; border: 1px solid %2; border-radius: %3px; } QLabel { background: transparent; } "
                      "QScrollArea { background: transparent; } QScrollArea > QWidget > QWidget { background: transparent; }")
                      .arg(theme::bg1.name(), theme::hover.name()).arg(theme::kPanelRadius));
        // One HTML block per category. As many columns as fit in 90 % of the window; each block goes to the shortest column.
        struct Block { QLabel* label; int rows; };
        std::vector<Block> blocks;
        QString cat, block;
        int n = 0;
        const auto flush = [&] {
            if (block.isEmpty()) return;
            auto* l = new QLabel(QString("<p style='margin:10px 0 2px 0; color:%1'><b>%2</b></p><table cellspacing='0' cellpadding='1'>%3</table>")
                                     .arg(theme::t1.name(), cat.toHtmlEscaped(), block));
            l->setTextFormat(Qt::RichText);
            l->setAlignment(Qt::AlignTop | Qt::AlignLeft);
            blocks.push_back({l, n + 2});
            block.clear();
            n = 0;
        };
        for (const KeyCmd& c : Keymap::commands()) {
            QStringList keys;
            for (const QKeySequence& k : km.keys(c.id)) keys << nativeText(k).toHtmlEscaped();
            if (keys.isEmpty()) continue;
            if (cat != c.category) { flush(); cat = c.category; }
            block += QString("<tr><td style='color:%1; padding-right:14px'>%2</td><td style='color:%3'><b>%4</b></td></tr>")
                         .arg(theme::t0.name(), QString(c.name).toHtmlEscaped(), theme::accent.name(), keys.join("&nbsp; "));
            ++n;
        }
        flush();

        constexpr int pad = 20, gap = 24;
        const int scrollBar = style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this);
        const int maxW = win->width() * 9 / 10, maxH = win->height() * 9 / 10;
        int colW = 0;
        for (const Block& b : blocks) colW = std::max(colW, b.label->sizeHint().width());
        const int cols = std::clamp((maxW - 2 * pad - scrollBar + gap) / (colW + gap), 1, std::max(1, int(blocks.size())));

        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(pad, 16, pad, 16);
        auto* title = new QLabel("Keyboard shortcuts");
        title->setStyleSheet("font-weight: 600; font-size: 12pt;");
        v->addWidget(title);
        auto* body = new QWidget;
        auto* h = new QHBoxLayout(body);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(gap);
        std::vector<QVBoxLayout*> column;
        std::vector<int> rows(cols, 0);
        for (int i = 0; i < cols; ++i) {
            column.push_back(new QVBoxLayout);
            h->addLayout(column.back());
        }
        for (const Block& b : blocks) {
            const int k = int(std::min_element(rows.begin(), rows.end()) - rows.begin());
            column[k]->addWidget(b.label, 0, Qt::AlignTop);
            rows[k] += b.rows;
        }
        for (QVBoxLayout* c : column) c->addStretch();
        auto* scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setWidget(body);
        scroll->setFixedSize(body->sizeHint());
        v->addWidget(scroll, 1);
        auto* hint = new QLabel(QString("Press %1 or Esc to close.  Change keys with the keyboard button at the top (%2).")
                                    .arg(km.text("cheat"), km.text("keys")));
        hint->setWordWrap(true);
        hint->setStyleSheet(QString("color: %1;").arg(theme::t2.name()));
        v->addWidget(hint);
        const QSize natural = v->sizeHint();
        scroll->setMinimumSize(0, 0);
        scroll->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        const bool tall = natural.height() > maxH;
        resize(std::min(natural.width() + (tall ? scrollBar : 0), maxW), std::min(natural.height(), maxH));
        move(std::max(0, (win->width() - width()) / 2), std::max(0, (win->height() - height()) / 2));

        if (theme::reducedMotion()) return;
        auto* fx = new QGraphicsOpacityEffect(this);
        setGraphicsEffect(fx);
        fx->setOpacity(0);
        auto* a = new QVariantAnimation(this);
        a->setStartValue(0.0);
        a->setEndValue(1.0);
        a->setDuration(150);
        a->setEasingCurve(theme::easeOut());
        connect(a, &QVariantAnimation::valueChanged, fx, [fx](const QVariant& x) { fx->setOpacity(x.toDouble()); });
        connect(a, &QVariantAnimation::finished, this, [this] { setGraphicsEffect(nullptr); });
        a->start();
    }
protected:
    void mousePressEvent(QMouseEvent*) override { dismiss(this); }
};
}  // namespace

bool closeCheatSheet(QWidget* window) {
    QWidget* s = window->window()->findChild<QWidget*>("cheatSheet");
    if (s) dismiss(s);
    return s;
}

void toggleCheatSheet(QWidget* window, const Keymap& km) {
    window = window->window();
    if (closeCheatSheet(window)) return;
    auto* s = new Sheet(window, km);
    s->show();
    s->raise();
}
