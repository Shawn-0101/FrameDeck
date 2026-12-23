#include <QImageReader>
#include <QProcess>
#include "../src/compositor.h"
#include "../src/exporter.h"
#include "../src/audio.h"
#include "../src/media.h"
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QPainter>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <chrono>

#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)

// Solid colours chosen by path, so pixel checks are exact. "four3" is 4:3, "split" is red | blue halves.
struct Fake : FrameSource {
    QImage frame(const QString& path, double, QSize, bool) override {
        QImage im(path == "four3" ? QSize(400, 300) : path == "big" ? QSize(1920, 1080) : QSize(160, 90), QImage::Format_RGB32);
        QColor col = path == "red" ? QColor(255, 0, 0) : path == "blue" ? QColor(0, 0, 255) : path == "white" ? QColor(255, 255, 255)
                   : path == "black" ? QColor(0, 0, 0) : path == "grey" ? QColor(100, 100, 100) : path == "orange" ? QColor(200, 100, 50) : QColor(0, 255, 0);
        im.fill(col);
        if (path == "edge" || path == "big") {   // sharp vertical edge
            im.fill(Qt::black);
            QPainter(&im).fillRect(im.width() / 2, 0, im.width() / 2, im.height(), Qt::white);
        }
        if (path == "split") for (int y = 0; y < 90; ++y) for (int x = 80; x < 160; ++x) im.setPixelColor(x, y, Qt::blue);
        if (path == "split") for (int y = 0; y < 90; ++y) for (int x = 0; x < 80; ++x) im.setPixelColor(x, y, Qt::red);
        return im;
    }
};

static bool near(QRgb c, int r, int g, int b, int tol = 3) {
    return abs(qRed(c) - r) <= tol && abs(qGreen(c) - g) <= tol && abs(qBlue(c) - b) <= tol;
}

static Timeline canvas() {
    Timeline tl;
    tl.width = 1600; tl.height = 900;
    tl.background = QColor(10, 20, 30);
    return tl;
}
static Clip vid(const QString& p, double len, double start, int track) { return Clip::media(ClipKind::Video, p, len, start, track); }
static QImage draw(const Timeline& tl, double t = 0.5) { Fake f; return renderFrame(tl, t, {160, 90}, f, true); }

int main(int argc, char** argv) {
    useDataTemp();
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    const QString clips = dataDir() + "/testmedia/clips/";

    Timeline tl = canvas();
    QImage im = draw(tl);
    CHECK(im.size() == QSize(160, 90) && near(im.pixel(80, 45), 10, 20, 30, 0));   // background only

    tl.clips = {vid("red", 2, 0, 0)};
    im = draw(tl);
    CHECK(near(im.pixel(1, 1), 255, 0, 0, 0) && near(im.pixel(158, 88), 255, 0, 0, 0));   // fills 16:9

    tl.clips = {vid("four3", 2, 0, 0)};
    im = draw(tl);
    CHECK(near(im.pixel(5, 45), 10, 20, 30, 0) && near(im.pixel(80, 45), 0, 255, 0, 0));   // letterbox

    tl.clips = {vid("red", 2, 0, 0), vid("blue", 2, 0, 1)};
    tl.clips[1].tf.scale = 0.5;
    im = draw(tl);
    CHECK(near(im.pixel(80, 45), 0, 0, 255) && near(im.pixel(20, 45), 255, 0, 0) && near(im.pixel(80, 5), 255, 0, 0));

    tl.clips[1].tf.opacity = 0.5; tl.clips[1].tf.scale = 1;
    im = draw(tl);
    CHECK(near(im.pixel(80, 45), 128, 0, 128));

    tl.tracks[1].hidden = true;
    im = draw(tl);
    CHECK(near(im.pixel(80, 45), 255, 0, 0, 0));   // hidden track not drawn

    tl.clips = {vid("split", 2, 0, 0)};
    tl.clips[0].tf.cropL = 0.5;
    im = draw(tl);
    CHECK(near(im.pixel(80, 45), 0, 0, 255) && near(im.pixel(30, 45), 10, 20, 30, 0));   // only the blue half, 80x90

    tl.clips = {vid("grey", 2, 0, 0)};
    tl.clips[0].color.brightness = 0.5;
    im = draw(tl);
    CHECK(qRed(im.pixel(80, 45)) > 200);
    tl.clips[0].color = {};
    tl.clips[0].path = "orange"; tl.clips[0].color.saturation = 0;
    im = draw(tl);
    CHECK(qRed(im.pixel(80, 45)) == qGreen(im.pixel(80, 45)) && qGreen(im.pixel(80, 45)) == qBlue(im.pixel(80, 45)));

    Clip txt; txt.kind = ClipKind::Text; txt.still = true; txt.out = 2; txt.text = "HELLO\nWORLD"; txt.track = 0;
    tl.clips = {txt};
    im = draw(tl);
    bool drawn = false;
    for (int y = 25; y < 65; ++y) for (int x = 40; x < 120; ++x) drawn |= im.pixel(x, y) != qRgb(10, 20, 30);
    CHECK(drawn);

    // clip animations (preview == export: same renderFrame). Fake frames are 160x90 = the canvas, so the clip fills it.
    {
        const auto bg = [](QRgb c) { return near(c, 10, 20, 30, 0); };
        auto vclip = [&](Anim in, Anim out) { Clip c = vid("red", 2, 0, 0); c.anim.in = in; c.anim.out = out; return c; };
        tl.clips = {vclip(Anim::Fade, Anim::None)};
        CHECK(bg(draw(tl, 0).pixel(80, 45)));                                        // Fade at 0: invisible
        CHECK(near(draw(tl, tl.clips[0].anim.inDur).pixel(80, 45), 255, 0, 0, 0));   // at inDur: fully visible
        CHECK(near(draw(tl, 1).pixel(80, 45), 255, 0, 0, 0));
        tl.clips = {vclip(Anim::None, Anim::Fade)};
        CHECK(near(draw(tl, 1).pixel(80, 45), 255, 0, 0, 0) && bg(draw(tl, 1.99999).pixel(80, 45)));
        tl.clips = {vclip(Anim::SlideLeft, Anim::None)};
        CHECK(bg(draw(tl, 0).pixel(80, 45)) && bg(draw(tl, 0).pixel(5, 45)));        // starts a canvas width to the left
        QImage a = draw(tl, 0.1), b = draw(tl, 0.25);                                // red comes in from the left edge
        const auto edge = [](const QImage& im) { int x = 0; while (x < im.width() && near(im.pixel(x, 45), 255, 0, 0, 0)) ++x; return x; };
        CHECK(near(a.pixel(5, 45), 255, 0, 0, 0) && !near(a.pixel(155, 45), 255, 0, 0, 0));
        CHECK(edge(b) > edge(a) && near(draw(tl, 0.5).pixel(155, 45), 255, 0, 0, 0));
        tl.clips = {vclip(Anim::Wipe, Anim::None)};
        tl.clips[0].anim.inDur = 1;                                                  // t = 0.2: p = 0.2, e = 0.488
        const double e = 1 - std::pow(0.8, 3);
        im = draw(tl, 0.2);
        CHECK(near(im.pixel(int(160 * e * 0.5), 45), 255, 0, 0, 0) && bg(im.pixel(int(160 * e) + 6, 45)));   // half revealed = left part only
        tl.clips[0].anim.inDur = 0.5; tl.clips[0].anim.in = Anim::Zoom;
        CHECK(bg(draw(tl, 0).pixel(80, 45)) && near(draw(tl, 0.5).pixel(2, 2), 255, 0, 0, 0));

        // text: Typewriter draws more pixels as it types; Wipe clips the text
        Clip t; t.kind = ClipKind::Text; t.still = true; t.out = 3; t.text = "HELLO WORLD"; t.anim.in = Anim::Typewriter; t.anim.inDur = 1;
        const auto ink = [&](double at) {
            tl.clips = {t};
            const QImage f = draw(tl, at);
            int n = 0;
            for (int y = 0; y < f.height(); ++y) for (int x = 0; x < f.width(); ++x) n += f.pixel(x, y) != qRgb(10, 20, 30);
            return n;
        };
        const int i0 = ink(0), i1 = ink(0.1), i2 = ink(0.3), i3 = ink(1.5);
        CHECK(i0 == 0 && i1 > 0 && i2 > i1 && i3 > i2);
        t.anim.in = Anim::Wipe;
        const int w1 = ink(0.1), w2 = ink(0.3);
        CHECK(w1 < w2 && w2 <= i3 && ink(1.5) == i3);
    }

    // transitions: red 0..2, blue 2..4, window [1.5, 2.5], t = 2 gives p = 0.5
    tl.clips = {vid("red", 2, 0, 0), vid("blue", 2, 2, 0)};
    tl.clips[1].transition = Transition::Crossfade; tl.clips[1].transitionDur = 1;
    im = draw(tl, 2.0);
    CHECK(near(im.pixel(80, 45), 128, 0, 128));
    im = draw(tl, 1.0);
    CHECK(near(im.pixel(80, 45), 255, 0, 0, 0));   // outside the window
    tl.clips[1].transition = Transition::WipeLeft;
    im = draw(tl, 2.0);
    CHECK(near(im.pixel(20, 45), 0, 0, 255, 0) && near(im.pixel(140, 45), 255, 0, 0, 0));

    // a clip with transitions on both sides: the first half of the outgoing one must be drawn too
    // red 0..2, blue 2..4 (crossfade in), white 4..6 (crossfade in); t = 3.75 is p = 0.25 into white
    tl.clips = {vid("red", 2, 0, 0), vid("blue", 2, 2, 0), vid("white", 2, 4, 0)};
    tl.clips[1].transition = tl.clips[2].transition = Transition::Crossfade;
    tl.clips[1].transitionDur = tl.clips[2].transitionDur = 1;
    im = draw(tl, 3.75);
    CHECK(near(im.pixel(80, 45), 64, 64, 255));

    // keyframes: half-size blue clip moves from the centre (x 0) to x 0.5 between t = 0 and 1, smooth
    {
        tl.clips = {vid("blue", 2, 0, 0)};
        tl.clips[0].tf.scale = 0.5;
        Keyframe k0, k1;
        k0.tf.scale = k1.tf.scale = 0.5;
        k1.t = 1; k1.tf.x = 0.5;
        tl.clips[0].keys = {k0, k1};
        const QRgb bg = qRgb(10, 20, 30);
        im = draw(tl, 0);                                       // covers x 40..120
        CHECK(near(im.pixel(80, 45), 0, 0, 255) && im.pixel(130, 45) == bg && im.pixel(30, 45) == bg);
        im = draw(tl, 0.5);                                     // smoothstep(0.5) = 0.5: x 0.25, covers 80..160
        CHECK(near(im.pixel(90, 45), 0, 0, 255) && near(im.pixel(120, 45), 0, 0, 255) && im.pixel(70, 45) == bg && near(im.pixel(150, 45), 0, 0, 255));
        CHECK(im.pixel(78, 45) == bg && near(im.pixel(82, 45), 0, 0, 255));   // left edge at 80 (centre 120 - 40)
        im = draw(tl, 1.0);                                     // x 0.5: covers 120..200, the canvas ends at 160
        CHECK(near(im.pixel(130, 45), 0, 0, 255) && im.pixel(90, 45) == bg && im.pixel(60, 45) == bg);
        im = draw(tl, 1.5);                                     // holds the last key
        CHECK(near(im.pixel(130, 45), 0, 0, 255) && im.pixel(90, 45) == bg);
        tl.clips[0].tf.x = -0.4;                                // the keys win over the plain transform
        CHECK(near(draw(tl, 0).pixel(80, 45), 0, 0, 255));
        tl.clips[0].keys[0].ease1 = kKeyEases[0].ease1; tl.clips[0].keys[0].ease2 = kKeyEases[0].ease2;   // linear: x 0.125 at t 0.25 (smooth gives 0.078)
        im = draw(tl, 0.25);
        CHECK(im.pixel(56, 45) == bg && near(im.pixel(64, 45), 0, 0, 255));   // covers 60..140
        CHECK(near(im.pixel(136, 45), 0, 0, 255) && im.pixel(144, 45) == bg);
    }

    // effects (libavfilter)
    {
        const auto fxClip = [&](const QString& p) { tl.clips = {vid(p, 2, 0, 0)}; return &tl.clips[0].fx; };
        const auto cube = [&](const char* name, const QString& body) {
            const QString f = dataDir() + "/tmp/" + name;
            QFile file(f);
            if (file.open(QIODevice::WriteOnly)) file.write(body.toLatin1());
            return f;
        };
        const char* corners[8] = {"0 0 0", "1 0 0", "0 1 0", "1 1 0", "0 0 1", "1 0 1", "0 1 1", "1 1 1"};   // red varies fastest
        const char* inverted[8] = {"1 1 1", "0 1 1", "1 0 1", "0 0 1", "1 1 0", "0 1 0", "1 0 0", "0 0 0"};
        const auto cubeText = [&](const char* const* rows) {
            QString s = "LUT_3D_SIZE 2\n";
            for (int i = 0; i < 8; ++i) s += QString(rows[i]) + "\n";
            return s;
        };

        Effects* fx = fxClip("edge");
        CHECK(near(draw(tl).pixel(79, 45), 0, 0, 0, 0) && near(draw(tl).pixel(80, 45), 255, 255, 255, 0));   // sharp without effects
        fx->blur = 1;
        im = draw(tl);
        CHECK(qRed(im.pixel(79, 45)) > 20 && qRed(im.pixel(79, 45)) < 235 && qRed(im.pixel(80, 45)) > 20 && qRed(im.pixel(80, 45)) < 235);
        CHECK(near(im.pixel(20, 45), 0, 0, 0) && near(im.pixel(140, 45), 255, 255, 255));   // away from the edge: unchanged

        fx = fxClip("white");
        fx->vignette = 1;
        im = draw(tl);
        CHECK(near(im.pixel(80, 45), 255, 255, 255, 6) && qRed(im.pixel(1, 1)) < 200);

        fx = fxClip("grey");
        fx->sharpen = 1;
        CHECK(near(draw(tl).pixel(80, 45), 100, 100, 100, 3));   // flat area stays flat

        tl.tracks[1].hidden = false;
        tl.clips = {vid("red", 2, 0, 0), vid("green", 2, 0, 1)};
        tl.clips[1].fx.chromaKey = true;
        im = draw(tl);
        CHECK(near(im.pixel(80, 45), 255, 0, 0, 3) && near(im.pixel(2, 2), 255, 0, 0, 3));   // green is keyed out, red shows
        tl.clips[1].fx.chromaKey = false;
        CHECK(near(draw(tl).pixel(80, 45), 0, 255, 0, 3));

        fx = fxClip("orange");
        fx->lut = cube("id.cube", cubeText(corners));
        CHECK(near(draw(tl).pixel(80, 45), 200, 100, 50, 3));
        fx->lut = cube("inv.cube", cubeText(inverted));
        CHECK(near(draw(tl).pixel(80, 45), 55, 155, 205, 3));
        fx->lutStrength = 0.5;
        CHECK(near(draw(tl).pixel(80, 45), 128, 128, 128, 3));
        fx->lutStrength = 0;
        CHECK(near(draw(tl).pixel(80, 45), 200, 100, 50, 3));
        fx->lutStrength = 1;
        fx->lut = dataDir() + "/tmp/does-not-exist.cube";
        CHECK(near(draw(tl).pixel(80, 45), 200, 100, 50, 0));
        fx->lut = cube("bad.cube", "this is not a LUT\n");
        CHECK(near(draw(tl).pixel(80, 45), 200, 100, 50, 0));

        // blur radius is relative: the 640x360 export looks like the 160x90 preview
        fx = fxClip("edge");
        fx->blur = 1;
        Fake f;
        const QImage prev = renderFrame(tl, 0.5, {160, 90}, f, true);
        const QImage big = renderFrame(tl, 0.5, {640, 360}, f, true).scaled(160, 90, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        long diff = 0;
        for (int y = 0; y < 90; ++y) for (int x = 0; x < 160; ++x) diff += abs(qRed(prev.pixel(x, y)) - qRed(big.pixel(x, y)));
        std::printf("  preview vs export mean abs diff: %.2f\n", diff / (160.0 * 90));
        CHECK(diff / (160.0 * 90) < 4);

        // speed: one 1920x1080 frame with blur + vignette
        fx = fxClip("big");
        fx->blur = 1; fx->vignette = 0.5;
        renderFrame(tl, 0.5, {1920, 1080}, f, true);   // builds the graphs
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 5; ++i) renderFrame(tl, 0.5, {1920, 1080}, f, true);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 5;
        std::printf("  1920x1080 blur+vignette: %.1f ms per frame\n", ms);
        CHECK(ms < 1000);
    }

    // background fill, blend modes, masks
    {
        const QRgb bg = qRgb(10, 20, 30);
        tl.tracks[1].hidden = false;
        tl.clips = {vid("four3", 2, 0, 0)};
        CHECK(draw(tl).pixel(5, 45) == bg);
        tl.clips[0].fill = Fill::Blur;
        im = draw(tl);
        CHECK(near(im.pixel(5, 45), 0, 255, 0, 8) && near(im.pixel(155, 45), 0, 255, 0, 8) && near(im.pixel(80, 45), 0, 255, 0, 0));   // bars filled
        tl.clips[0].fill = Fill::Color; tl.clips[0].fillColor = QColor(200, 0, 100);
        im = draw(tl);
        CHECK(near(im.pixel(5, 45), 200, 0, 100, 0) && near(im.pixel(80, 45), 0, 255, 0, 0));

        tl.clips = {vid("red", 2, 0, 0), vid("white", 2, 0, 1)};
        tl.clips[1].blend = Blend::Multiply;
        CHECK(near(draw(tl).pixel(80, 45), 255, 0, 0, 1));
        tl.clips[1].path = "black"; tl.clips[1].blend = Blend::Screen;
        CHECK(near(draw(tl).pixel(80, 45), 255, 0, 0, 1));
        tl.clips[1].blend = Blend::Multiply;
        CHECK(near(draw(tl).pixel(80, 45), 0, 0, 0, 1));   // multiply by black: black
        tl.clips[1].blend = Blend::Add; tl.clips[1].path = "blue";
        CHECK(near(draw(tl).pixel(80, 45), 255, 0, 255, 1));

        tl.clips = {vid("red", 2, 0, 0)};
        Mask& m = tl.clips[0].mask;
        m.shape = MaskShape::Ellipse;
        im = draw(tl);
        CHECK(near(im.pixel(80, 45), 255, 0, 0, 0) && im.pixel(2, 2) == bg && im.pixel(157, 87) == bg);
        m.invert = true;
        im = draw(tl);
        CHECK(im.pixel(80, 45) == bg && near(im.pixel(2, 2), 255, 0, 0, 0));
        m.invert = false; m.feather = 0.3;
        im = draw(tl);
        CHECK(qRed(im.pixel(128, 45)) > 30 && qRed(im.pixel(128, 45)) < 230 && near(im.pixel(80, 45), 255, 0, 0, 3));
        m.feather = 0; m.shape = MaskShape::Split;   // left half stays
        im = draw(tl);
        CHECK(near(im.pixel(30, 45), 255, 0, 0, 0) && im.pixel(130, 45) == bg);
        for (MaskShape sh : {MaskShape::Rect, MaskShape::Heart, MaskShape::Star}) {
            m.shape = sh; m.w = m.h = 0.8;
            im = draw(tl);
            CHECK(im.pixel(1, 1) == bg && qRed(im.pixel(80, 50)) > 200);   // a little below the centre is inside all three
        }
        m = Mask{}; m.shape = MaskShape::Ellipse;
        tl.clips[0].tf.scale = 0.5; tl.clips[0].tf.x = 0.25;   // clip covers x 80..160, y 22..67 (centre 120, 45)
        im = draw(tl);
        CHECK(near(im.pixel(120, 45), 255, 0, 0, 0) && im.pixel(82, 25) == bg && im.pixel(158, 65) == bg);

        // speed of the blurred fill: 1080p frame, fill off / on
        tl.clips = {vid("big", 2, 0, 0)};
        const auto timeIt = [&] {
            Fake f;
            renderFrame(tl, 0.5, {1920, 1080}, f, true);
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 10; ++i) renderFrame(tl, 0.5, {1920, 1080}, f, true);
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 10;
        };
        tl.clips[0].path = "four3";   // worst case that matters: pillarbox bars to fill
        const double off = timeIt();
        tl.clips[0].fill = Fill::Blur;
        const double on = timeIt();
        tl.clips[0].path = "big";
        const double onCover = timeIt();
        tl.clips[0].fill = Fill::None;
        const double offCover = timeIt();
        tl.clips[0].mask.shape = MaskShape::Ellipse; tl.clips[0].mask.feather = 0.1;
        const double masked = timeIt();
        std::printf("  1080p renderFrame, 4:3 clip: fill none %.1f ms, fill blur %.1f ms (+%.1f); clip covering the canvas: none %.1f, blur %.1f; feathered ellipse mask on it %.1f (+%.1f)\n", off, on, on - off, offCover, onCover, masked, masked - offCover);
        CHECK(on - off < 4);
    }

    // one real decode
    {
        ReaderPool pool(2, false);
        CHECK(!pool.frame(clips + "clip01.mp4", 0.5, {320, 180}, true).isNull());
    }

    // export
    QTemporaryDir dir;
    CHECK(dir.isValid());
    double d1 = VideoReader(clips + "clip01.mp4").duration();
    Timeline e;
    e.width = 640; e.height = 360;
    Clip a = vid(clips + "clip01.mp4", d1, 0, 0); a.out = 3;                       // 0..3
    Clip b = vid(clips + "clip02.mp4", VideoReader(clips + "clip02.mp4").duration(), 3, 0);
    b.in = 0; b.out = 4; b.speed = 2;                                              // 3..5
    Clip o = vid(clips + "clip03.mp4", VideoReader(clips + "clip03.mp4").duration(), 1, 1); o.out = 2; o.tf.scale = 0.4;
    Clip t = txt; t.track = 2; t.out = 2; t.text = "FrameDeck";
    e.clips = {a, b, o, t};
    CHECK(e.duration() == 5);

    ExportSettings s; s.path = dir.filePath("out.mp4"); s.width = 640; s.height = 360; s.fps = 30; s.videoKbps = 2000;
    std::atomic<bool> cancel{false};
    double last = 0;
    QString err = exportTimeline(e, s, [&](double p) { last = p; }, cancel);
    if (!err.isEmpty()) std::printf("export error: %s\n", qPrintable(err));
    CHECK(err.isEmpty() && last == 1 && QFile::exists(s.path));
    VideoReader vr(s.path);
    CHECK(vr.ok() && std::abs(vr.duration() - e.duration()) < 0.1);
    QImage mid = vr.frameAt(2.5, {320, 180}, true);
    long sum = 0;
    for (int y = 0; y < mid.height(); ++y) for (int x = 0; x < mid.width(); ++x) sum += qGray(mid.pixel(x, y));
    CHECK(!mid.isNull() && sum / (mid.width() * mid.height()) > 10);

    // Every exported frame is the frame of its own time: closer to the preview at that time than to the frames beside it.
    // 720p and more than 600 frames, because h264_qsv once failed there after some 300.
    {
        Timeline m;
        m.width = 1280; m.height = 720;
        for (const int n : {1, 3, 5, 7, 9, 11, 13, 15}) {   // the odd clips move all the time
            const QString p = clips + QString("clip%1.mp4").arg(n, 2, 10, QChar('0'));
            m.clips.push_back(vid(p, VideoReader(p).duration(), m.duration(), 0));
            m.clips.back().out = 2.8;
        }
        ExportSettings sm = s; sm.path = dir.filePath("long.mp4"); sm.width = 1280; sm.height = 720; sm.videoKbps = 6000;
        const QString e720 = exportTimeline(m, sm, [](double) {}, cancel);
        if (!e720.isEmpty()) std::printf("export error: %s\n", qPrintable(e720));
        CHECK(e720.isEmpty());
        VideoReader out(sm.path);
        CHECK(std::abs(out.duration() - m.duration()) < 0.05);
        ReaderPool src(6, false);
        const auto diff = [](const QImage& a, const QImage& b) {
            double d = 0;
            for (int y = 0; y < a.height(); ++y) for (int x = 0; x < a.width(); ++x) {
                const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
                d += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q));
            }
            return d / (a.width() * a.height() * 3);
        };
        double worst = 0;
        for (int i = 1; i < 671; i += 19) {
            const QImage got = out.frameAt(i / 30.0, {320, 180}, true);
            double d[3];
            for (int k = 0; k < 3; ++k) d[k] = diff(renderFrame(m, (i + k - 1) / 30.0, {320, 180}, src, true), got);
            if (!(d[1] < d[0] && d[1] < d[2])) std::printf("  frame %d: %.2f, neighbours %.2f and %.2f\n", i, d[1], d[0], d[2]);
            CHECK(d[1] < d[0] && d[1] < d[2]);
            worst = std::max(worst, d[1]);
        }
        std::printf("  export vs preview: worst mean difference %.2f of 255\n", worst);
        CHECK(worst < 6);
        Timeline one = m;                              // a length of exactly n frames gives n frames
        one.clips.resize(1);
        one.clips[0].out = 5 / 30.0;
        CHECK(exportTimeline(one, sm, [](double) {}, cancel).isEmpty() && std::abs(VideoReader(sm.path).duration() - 5 / 30.0) < 0.01);
    }
    // a render thread that ends leaves nothing behind that could crash
    for (int i = 0; i < 40; ++i) {
        std::unique_ptr<QThread> th(QThread::create([&] {
            Timeline g = e;
            g.clips[0].fx.blur = 0.5; g.clips[0].fx.vignette = 0.5; g.clips[0].mask.shape = MaskShape::Ellipse;
            ReaderPool src(2, false);
            renderFrame(g, 0.5, {160, 90}, src, true);
        }));
        th->start();
        th->wait();
    }

    // cancel after a few frames
    ExportSettings sc = s; sc.path = dir.filePath("cancel.mp4");
    int calls = 0;
    err = exportTimeline(e, sc, [&](double) { if (++calls == 3) cancel = true; }, cancel);
    CHECK(err == "Cancelled" && !QFile::exists(sc.path));

    // cancel while the writer is the bottleneck (4K frames: ffmpeg is slower than the render, so the queue is full)
    cancel = false;
    ExportSettings s4 = s; s4.path = dir.filePath("cancel4k.mp4"); s4.width = 3840; s4.height = 2160;
    Timeline e4 = e; e4.width = 3840; e4.height = 2160;
    calls = 0;
    std::chrono::steady_clock::time_point tc;
    err = exportTimeline(e4, s4, [&](double) { if (++calls == 8) { cancel = true; tc = std::chrono::steady_clock::now(); } }, cancel);
    const double cancelSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - tc).count();
    std::printf("  cancel with full queue returned in %.2f s\n", cancelSec);
    CHECK(err == "Cancelled" && !QFile::exists(s4.path) && cancelSec < 2);

    // never overwrite a source clip
    cancel = false;
    ExportSettings sw = s; sw.path = clips + "clip01.mp4";
    CHECK(!exportTimeline(e, sw, [](double) {}, cancel).isEmpty());

    // adjustment layers: like the same colours on each clip; a mask and the strength limit it
    {
        Timeline a = canvas();
        a.background = QColor(100, 100, 100);
        a.clips = {vid("orange", 2, 0, 0)};
        Timeline own = a;
        const int k = a.addAdjustment(0);
        CHECK(draw(a) == draw(own));                        // nothing set, nothing changed
        a.clips[k].color.saturation = 0; a.clips[k].fx.vignette = 0.5;
        own.clips[0].color.saturation = 0; own.clips[0].fx.vignette = 0.5;
        const QImage x = draw(a), y = draw(own), plain = draw([&] { Timeline t = a; t.clips.pop_back(); return t; }());
        for (QPoint p : {QPoint(80, 45), QPoint(5, 5), QPoint(150, 80)}) CHECK(near(x.pixel(p), qRed(y.pixel(p)), qGreen(y.pixel(p)), qBlue(y.pixel(p)), 2));
        CHECK(x != plain);
        a.clips[k].fx.vignette = 0; a.clips[k].tf.opacity = 0.5;
        const QRgb h = draw(a).pixel(80, 45), g = qRgb(qRed(y.pixel(80, 45)), 0, 0), o = plain.pixel(80, 45);
        (void)g;
        CHECK(qRed(h) < qRed(o) && qRed(h) > qGreen(h) && qBlue(h) > qBlue(o));
        a.clips[k].tf.opacity = 1; a.clips[k].mask.shape = MaskShape::Rect; a.clips[k].mask.w = a.clips[k].mask.h = 0.4;
        CHECK(draw(a).pixel(5, 5) == o && draw(a).pixel(80, 45) != o);
        a.clips[k].start = 1;
        CHECK(draw(a) == plain);
    }

    // a colour change, an adjustment layer or a key on something transparent keeps it transparent
    {
        Timeline a = canvas();
        a.linkMain = false;
        Clip small = vid("red", 2, 0, 1);
        small.tf.scale = 0.3;
        a.clips = {vid("blue", 4, 0, 0), small};
        const int k = a.makeCompound({1});
        CHECK(k == 1 && near(draw(a).pixel(5, 5), 0, 0, 255));
        a.clips[k].color.brightness = 0.1;
        CHECK(near(draw(a).pixel(5, 5), 0, 0, 255) && qGreen(draw(a).pixel(80, 45)) > 15);
        a.clips[k].color.saturation = 0.5;
        CHECK(near(draw(a).pixel(5, 5), 0, 0, 255));
        a.clips[k].color = ColorAdjust{};
        a.clips[k].fx.chromaKey = true;                     // green: nothing of it here
        CHECK(near(draw(a).pixel(5, 5), 0, 0, 255) && near(draw(a).pixel(80, 45), 255, 0, 0, 6));
        a.clips[k].fx = Effects{};
        Timeline in = *a.clips[k].nested;
        in.clips[in.addAdjustment(0)].color.saturation = 0;
        a.clips[k].nested = std::make_shared<const Timeline>(in);
        const QImage g = draw(a);
        CHECK(near(g.pixel(5, 5), 0, 0, 255) && qRed(g.pixel(80, 45)) == qBlue(g.pixel(80, 45)));
    }

    // the next clip is opened before its cut, once, and never the file that is playing
    {
        Timeline a;
        const auto file = [&](int i, double s) { Clip c = Clip::media(ClipKind::Video, clips + QString("clip%1.mp4").arg(i, 2, 10, QChar('0')), 2, s, 0); return c; };
        a.clips = {file(1, 0), file(2, 2), file(1, 4), file(3, 6)};
        a.clips[1].in = 0.5;
        ReaderPool pool(4, false);
        renderFrame(a, 1.5, {320, 180}, pool, true);
        CHECK(!prepareAhead(a, 0.5, 1, pool));
        CHECK(prepareAhead(a, 1.5, 1, pool) && !prepareAhead(a, 1.5, 1, pool));
        ReaderPool fresh(4, false);
        CHECK(renderFrame(a, 2, {320, 180}, pool, true) == renderFrame(a, 2, {320, 180}, fresh, true));
        CHECK(!prepareAhead(a, 3.5, 1, pool));             // file 1 is open already
        a.clips[3].enabled = false;
        CHECK(!prepareAhead(a, 5.5, 1, pool));
        Timeline full;                                      // as many files on screen as the pool holds: none is closed for the next one
        for (int i = 0; i < 4; ++i) { full.tracks.push_back({TrackKind::Visual}); Clip c = file(i + 1, 0); c.track = i ? 4 + i : 0; full.clips.push_back(c); }
        full.clips.push_back(file(5, 2));
        ReaderPool four(4, false);
        renderFrame(full, 1.5, {320, 180}, four, true);
        CHECK(!prepareAhead(full, 1.5, 1, four));
        CHECK(VideoReader(clips + "clip01.mp4").keyInterval() > 0 && VideoReader("none.mp4").keyInterval() == 0);
    }

    // compound clips look like their parts, let the rest show through, and can be scaled as one
    {
        Timeline a = canvas();
        a.linkMain = false;
        a.clips = {vid("blue", 4, 0, 0), vid("red", 2, 0, 1), vid("white", 2, 0, 2)};
        a.clips[1].tf.scale = 0.5; a.clips[2].tf.scale = 0.2; a.clips[2].tf.x = 0.3;
        const QImage flat = draw(a);
        const int k = a.makeCompound({1, 2});
        CHECK(k == 1);
        const QImage c = draw(a);
        int off = 0;
        for (int y = 0; y < 90; ++y) for (int x = 0; x < 160; ++x) off += !near(c.pixel(x, y), qRed(flat.pixel(x, y)), qGreen(flat.pixel(x, y)), qBlue(flat.pixel(x, y)), 6);
        CHECK(off < 40);                                    // only edge pixels differ
        a.clips[k].tf.scale = 0.5;
        const QImage half = draw(a);
        CHECK(near(half.pixel(80, 45), 255, 0, 0) && near(half.pixel(80, 45 - 16), 0, 0, 255) && near(half.pixel(104, 45), 255, 255, 255));
        CHECK(near(draw(a, 3).pixel(80, 45), 0, 0, 255));
        a.clips[k].color.saturation = 0;
        CHECK(qRed(draw(a).pixel(80, 45)) == qGreen(draw(a).pixel(80, 45)));
    }

    // a source that is cut off: the film is made and the file is named
    {
        const QString whole = clips + "clip01.mp4", half = dataDir() + "/tmp/half.ts";
        QProcess ff;
        ff.start(ffmpegPath(), {"-y", "-v", "error", "-i", whole, "-c", "copy", half});
        CHECK(ff.waitForFinished(20000));
        QFile h(half);
        CHECK(h.open(QIODevice::ReadWrite) && h.resize(h.size() / 3));
        h.close();
        const double len = VideoReader(whole).duration();
        Timeline d;
        d.clips = {Clip::media(ClipKind::Video, whole, 1, 0, 0), Clip::media(ClipKind::Video, half, len, 1, 0)};
        ExportSettings f = s;
        f.path = dataDir() + "/tmp/half_out.mp4"; f.width = 320; f.height = 180; f.fps = 10;
        QStringList damaged;
        CHECK(exportTimeline(d, f, [](double) {}, cancel, &damaged).isEmpty() && damaged == QStringList{half});
        QFile::remove(half);
        // whole, but one picture stands for 4 s: not damaged. A compound clip that is off may miss its files.
        const QString slow = dataDir() + "/tmp/slow.mp4";
        ff.start(ffmpegPath(), {"-y", "-v", "error", "-f", "lavfi", "-i", "testsrc2=s=320x180:r=1/4:d=12", "-fps_mode", "vfr", "-c:v", "mpeg4", slow});
        CHECK(ff.waitForFinished(20000));
        d.clips = {Clip::media(ClipKind::Video, slow, VideoReader(slow).duration(), 0, 0), Clip::media(ClipKind::Video, "gone.mp4", 1, 0, 1)};
        const int off = d.makeCompound({1});
        CHECK(off == 1 && exportTimeline(d, f, [](double) {}, cancel).contains("gone.mp4"));
        d.clips[off].enabled = false;
        damaged.clear();
        CHECK(exportTimeline(d, f, [](double) {}, cancel, &damaged).isEmpty() && damaged.isEmpty());
        QFile::remove(f.path);
        QFile::remove(slow);
    }

    // sound only and GIF
    for (const char* name : {"fmt.mp3", "fmt.wav", "fmt.gif"}) {
        ExportSettings f = s;
        f.path = dataDir() + "/tmp/" + name;
        f.width = 160; f.height = 90; f.fps = 10;
        double done = 0;
        const QString why = exportTimeline(e, f, [&](double p) { done = p; }, cancel);
        if (!why.isEmpty()) std::printf("%s: %s\n", name, qPrintable(why));
        CHECK(why.isEmpty() && QFileInfo(f.path).size() > 1000);
        if (f.path.endsWith("gif")) {
            QImageReader r(f.path);
            CHECK(r.size() == QSize(160, 90) && std::abs(r.imageCount() - e.duration() * 10) <= 1.5);
        } else {
            AudioReader r(f.path);
            CHECK(r.ok() && std::abs(r.duration() - e.duration()) < 0.1);
        }
        QFile::remove(f.path);
    }

    std::puts("compositor_test OK");
    return 0;
}
