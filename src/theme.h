#pragma once
#include <QColor>
#include <QEasingCurve>
#include <QIcon>
#include <QString>
#include <functional>

class QWidget;

// One palette, one stylesheet, our own line icons, motion helpers and toasts.
namespace theme {

inline const QColor bg0("#121214"), bg1("#1a1a1e"), bg2("#222227"), bg3("#2c2c33"), hover("#383840");
inline const QColor t0("#e8e8ec"), t1("#a1a1aa"), t2("#6b6b75");
inline const QColor accent("#3d8bfd"), accentHover("#5a9dfe"), accentPressed("#2f72d6"), danger("#ef5350"), warn("#ffa028");
inline const QColor clipVideo("#2d5d7b"), clipImage("#1e7873"), clipAudio("#327341"), clipText("#6e4b8c"), clipAdjust("#7d5a2a"), clipCompound("#3f4f8f");

inline const QColor markerColors[] = {warn, danger, "#4fbf67", accent, "#a77bf3", "#ee6fae"};

constexpr int kSpace = 4;      // spacing scale: multiples of 4 (4, 8, 12, 16 ...)
constexpr int kRadius = 6;     // controls
constexpr int kPanelRadius = 10;

inline QColor withAlpha(QColor c, int a) { c.setAlpha(a); return c; }

void apply();                          // Fusion style + palette + font + stylesheet; call once after QApplication
QIcon icon(const QString& name);       // our own line icons; see theme.cpp for the names

bool reducedMotion();                  // Windows "show animations" is off
QEasingCurve easeOut();                // entering: cubic-bezier(0.23, 1, 0.32, 1)
QEasingCurve easeInOut();              // moving:   cubic-bezier(0.77, 0, 0.175, 1)

// Small notice at the bottom centre of the window. Several stack; click dismisses.
void toast(QWidget* window, const QString& text, std::function<void()> onClick = {});   // click = onClick, then dismiss

}  // namespace theme
