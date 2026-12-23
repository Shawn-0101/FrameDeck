#pragma once
#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
#include <QWidget>
#include <array>
#include <functional>
#include <utility>

// Left and right level of what is being heard, -60..0 dB, with a slow fall, a held peak and a red clip lamp (a click clears it).
class AudioMeter : public QWidget {
public:
    explicit AudioMeter(QWidget* parent = nullptr);
    std::function<std::pair<float, float>()> source;   // highest sample values since the last call, 0..1
    void setRunning(bool on);                          // reads the source 30 times a second
    void feed(float left, float right, double seconds);
    double level(int channel) const { return ch[channel].level; }   // dB
    bool clipped() const { return ch[0].clip || ch[1].clip; }
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
private:
    struct Channel { double level = -60, peak = -60, held = 0; bool clip = false; };
    std::array<Channel, 2> ch;
    QTimer timer;
    QElapsedTimer clock;
};

enum class Scope { Waveform, Parade, Vectorscope, Histogram };
// The scope of a picture as an image of that size. Samples at most about 100 000 pixels.
QImage renderScope(const QImage& picture, Scope kind, QSize size);

// Shows one scope of the last preview picture; a click goes to the next kind. Works only while visible, at most 10 times a second.
class ScopeView : public QWidget {
public:
    explicit ScopeView(QWidget* parent = nullptr);
    void setPicture(const QImage& img);
    Scope kind() const { return scope; }
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void showEvent(QShowEvent*) override { refresh(); }
    void resizeEvent(QResizeEvent*) override { refresh(); }
private:
    void refresh();
    QImage picture, drawn;
    Scope scope = Scope::Waveform;
    QTimer later;
};
