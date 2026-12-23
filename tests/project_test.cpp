#include "library.h"
#include "subtitles.h"
#include "media.h"
#include "../src/project.h"
#include <functional>
#include <QColor>
#include <QFile>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QTemporaryDir>
#include <cstdio>

#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define CHECK_ERR(x) do { if (!(x)) { std::printf("FAIL line %d: %s (%s)\n", __LINE__, #x, qPrintable(err)); return 1; } } while (0)
#define FIELD(f) do { if (!(a.f == b.f)) return differs(#f); } while (0)

namespace {

bool differs(const char* what) { std::printf("  differs: %s\n", what); return false; }

bool same(const Transform& a, const Transform& b) {
    FIELD(x); FIELD(y); FIELD(scale); FIELD(rotation); FIELD(opacity);
    FIELD(cropL); FIELD(cropT); FIELD(cropR); FIELD(cropB);
    return true;
}

bool same(const ColorAdjust& a, const ColorAdjust& b) {
    FIELD(brightness); FIELD(contrast); FIELD(saturation); FIELD(temperature);
    return true;
}

bool same(const Effects& a, const Effects& b) {
    FIELD(blur); FIELD(sharpen); FIELD(vignette); FIELD(chromaKey); FIELD(keyColor);
    FIELD(keySimilarity); FIELD(keyBlend); FIELD(lut); FIELD(lutStrength);
    return true;
}

bool same(const TextStyle& a, const TextStyle& b) {
    FIELD(font); FIELD(size); FIELD(color); FIELD(bold); FIELD(outline); FIELD(outlineWidth); FIELD(box);
    return true;
}

bool same(const Keyframe& a, const Keyframe& b) {
    FIELD(t); FIELD(volume); FIELD(ease1); FIELD(ease2);
    return same(a.tf, b.tf);
}

bool same(const Clip& a, const Clip& b) {
    FIELD(kind); FIELD(path); FIELD(in); FIELD(out); FIELD(start); FIELD(track); FIELD(srcDur); FIELD(enabled); FIELD(group);
    FIELD(speed); FIELD(still); FIELD(volume); FIELD(muted); FIELD(fadeIn); FIELD(fadeOut); FIELD(denoise); FIELD(reversed);
    if (!same(a.tf, b.tf) || !same(a.color, b.color) || !same(a.fx, b.fx)) return false;
    FIELD(transition); FIELD(transitionDur); FIELD(text);
    FIELD(anim.in); FIELD(anim.inDur); FIELD(anim.out); FIELD(anim.outDur);
    FIELD(fill); FIELD(fillColor); FIELD(fillBlur); FIELD(blend);
    FIELD(mask.shape); FIELD(mask.cx); FIELD(mask.cy); FIELD(mask.w); FIELD(mask.h); FIELD(mask.angle); FIELD(mask.feather); FIELD(mask.invert);
    if (a.curve.size() != b.curve.size()) return differs("curve.size");
    for (std::size_t i = 0; i < a.curve.size(); ++i) { FIELD(curve[i].s); FIELD(curve[i].v); }
    if (!a.nested != !b.nested || (a.nested && toJson(*a.nested) != toJson(*b.nested))) return differs("nested");
    if (a.keys.size() != b.keys.size()) return differs("keys.size");
    for (std::size_t i = 0; i < a.keys.size(); ++i)
        if (!same(a.keys[i], b.keys[i])) { std::printf("  at key %zu\n", i); return false; }
    return same(a.style, b.style);
}

bool same(const Track& a, const Track& b) {
    FIELD(kind); FIELD(muted); FIELD(hidden); FIELD(locked);
    return true;
}

bool same(const Timeline& a, const Timeline& b) {
    FIELD(width); FIELD(height); FIELD(fps); FIELD(background); FIELD(markers); FIELD(magnetMain); FIELD(linkMain); FIELD(rangeIn); FIELD(rangeOut);
    if (a.tracks.size() != b.tracks.size()) return differs("tracks.size");
    for (std::size_t i = 0; i < a.tracks.size(); ++i)
        if (!same(a.tracks[i], b.tracks[i])) { std::printf("  at track %zu\n", i); return false; }
    if (a.clips.size() != b.clips.size()) return differs("clips.size");
    for (std::size_t i = 0; i < a.clips.size(); ++i)
        if (!same(a.clips[i], b.clips[i])) { std::printf("  at clip %zu\n", i); return false; }
    return true;
}

// Every field of model.h set to a non-default value.
Timeline sample() {
    Timeline t;
    t.width = 1280;
    t.height = 720;
    t.fps = 29.97;
    t.background = QColor(12, 34, 56, 200);
    t.markers = {1.5, {4.25, 3}, 12.125};
    t.magnetMain = false;
    t.rangeIn = 1.5; t.rangeOut = 4.25;
    t.tracks = {{TrackKind::Visual, true, false, false},
                {TrackKind::Visual, false, true, false},
                {TrackKind::Visual, false, false, true},
                {TrackKind::Audio, false, false, true},
                {TrackKind::Audio, false, true, false}};

    // Video on the main track with every transform, colour and audio setting changed.
    Clip a = Clip::media(ClipKind::Video, QString::fromUtf8(u8"D:/media/Song \u266A 01.mp4"), 12.5, 0.75, 0);
    a.in = 1.25; a.out = 9.5; a.speed = 1.5; a.enabled = false; a.group = 7;
    a.volume = 0.5; a.muted = true; a.fadeIn = 0.3; a.fadeOut = 0.7; a.denoise = 0.65; a.reversed = true;
    a.tf.x = 0.1; a.tf.y = -0.2; a.tf.scale = 1.5; a.tf.rotation = 33.5; a.tf.opacity = 0.8;
    a.tf.cropL = 0.05; a.tf.cropT = 0.1; a.tf.cropR = 0.15; a.tf.cropB = 0.2;
    a.color.brightness = 0.25; a.color.contrast = 1.3; a.color.saturation = 0.6; a.color.temperature = -0.4;
    a.fx.blur = 0.35; a.fx.sharpen = 0.45; a.fx.vignette = 0.55; a.fx.chromaKey = true;
    a.fx.keyColor = QColor(10, 20, 250); a.fx.keySimilarity = 0.42; a.fx.keyBlend = 0.17;
    a.fx.lut = QString::fromUtf8(u8"D:/luts/film \u00E9.cube"); a.fx.lutStrength = 0.65;
    a.transition = Transition::Crossfade; a.transitionDur = 0.75;
    a.anim = {Anim::SlideUp, 0.8, Anim::Spin, 1.25};
    a.fill = Fill::Color; a.fillColor = QColor(9, 8, 7, 6); a.fillBlur = 0.75; a.blend = Blend::Difference;
    a.mask = {MaskShape::Heart, 0.4, 0.6, 0.5, 0.7, 25, 0.15, true};
    a.style.font = "Arial"; a.style.size = 0.1; a.style.color = QColor(255, 200, 0, 128);
    a.style.bold = false; a.style.outline = QColor(10, 20, 30, 40); a.style.outlineWidth = 0.01;
    a.style.box = QColor(1, 2, 3, 4);

    // Two keyframes: every transform field, volume and both timing curves.
    Keyframe k0, k1;
    k0.t = 0.5; k0.tf.x = -0.3; k0.tf.y = 0.25; k0.tf.scale = 0.75; k0.tf.rotation = -12.5; k0.tf.opacity = 0.2;
    k0.tf.cropL = 0.01; k0.tf.cropT = 0.02; k0.tf.cropR = 0.03; k0.tf.cropB = 0.04; k0.volume = 0.1; k0.ease1 = 0.25; k0.ease2 = -1.5;
    k1.t = 3.25; k1.tf.x = 0.4; k1.tf.scale = 2; k1.tf.rotation = 170; k1.volume = 1.9; k1.ease1 = 1.0 / 3; k1.ease2 = 2.0 / 3;
    a.keys = {k0, k1};

    // Image freeze frame on track 1 with a fade-to-black transition.
    Clip b = Clip::media(ClipKind::Image, QString::fromUtf8(u8"D:/media/cover \u00E9.png"), 0, 10, 1);
    b.in = 2; b.out = 7; b.transition = Transition::FadeBlack; b.transitionDur = 1.5;
    b.tf.rotation = -90; b.tf.opacity = 0.5; b.tf.scale = 0.6;
    b.color.saturation = 0; b.color.contrast = 0.5;

    // Audio clip, slowed down, with fades and volume above 1.
    Clip c = Clip::media(ClipKind::Audio, QString::fromUtf8(u8"D:/media/score.mp3"), 60, 4, 3);
    c.in = 3; c.out = 30; c.speed = 0.5; c.volume = 1.8; c.fadeIn = 2; c.fadeOut = 1.25;

    // Text clip with newline and unicode, full style, wipe transition.
    Clip d;
    d.kind = ClipKind::Text;
    d.start = 12; d.in = 0; d.out = 4; d.still = true; d.track = 2;
    d.text = QString::fromUtf8(u8"Song \u266A 2026\nsecond line");
    d.transition = Transition::WipeLeft; d.transitionDur = 0.25;
    d.anim = {Anim::Typewriter, 1.5, Anim::Wipe, 0.25};
    d.style.font = "Georgia"; d.style.size = 0.12; d.style.color = QColor(255, 0, 128, 255);
    d.style.bold = false; d.style.outline = QColor(0, 255, 0, 200); d.style.outlineWidth = 0.02;
    d.style.box = QColor(5, 5, 5, 160);

    // Freeze frame of video on track 0, default transition (None).
    Clip e = Clip::media(ClipKind::Video, "D:/media/clip02.mp4", 8, 20, 0);
    e.still = true; e.in = 3; e.out = 5;

    // Video on the overlay track, slide transition, double speed, temperature and offset.
    Clip f = Clip::media(ClipKind::Video, "D:/media/overlay.mov", 9, 22, 1);
    f.fill = Fill::Blur; f.blend = Blend::Overlay; f.mask.shape = MaskShape::Split;
    f.speed = 2; f.transition = Transition::SlideLeft; f.transitionDur = 2;
    f.color.temperature = 1; f.tf.x = -0.25; f.muted = true;

    t.clips = {a, b, c, d, e, f};
    return t;
}

QJsonObject parse(const char* text) { return QJsonDocument::fromJson(QByteArray(text)).object(); }

// A rejected load must report an error and leave the target Timeline exactly as it was.
bool rejected(const char* label, const char* json) {
    Timeline tl = sample();
    const Timeline before = sample();
    QString err;
    if (fromJson(parse(json), tl, &err) || err.isEmpty() || !same(tl, before)) {
        std::printf("  %s: not rejected cleanly (error: %s)\n", label, qPrintable(err));
        return false;
    }
    std::printf("  rejected %s: %s\n", label, qPrintable(err));
    return true;
}

} // namespace

int main() {
    useDataTemp();
    const Timeline full = sample();
    const QJsonObject json = toJson(full);
    CHECK(json.value("version").toInt() == 1);
    CHECK(json.value("background").toString() == QLatin1String("#c80c2238"));
    CHECK(json.value("clips").toArray().at(0).toObject().value("transition").toString() == QLatin1String("crossfade"));
    CHECK(json.value("clips").toArray().at(0).toObject().value("anim").toObject().value("in").toString() == QLatin1String("slideUp"));

    QTemporaryDir dir;
    CHECK(dir.isValid());
    QString err;
    const QString path = dir.filePath("sample.fdproj");
    CHECK_ERR(saveProject(full, path, &err));
    Timeline loaded;
    CHECK_ERR(loadProject(path, loaded, &err));
    CHECK(same(loaded, full));
    CHECK(loaded.clips[0].keys.size() == 2 && loaded.clips[0].keys[1].tf.rotation == 170);
    std::puts("  full save/load identical");

    // Only the version: every field keeps its model.h default.
    CHECK_ERR(fromJson(parse("{\"version\":1}"), loaded, &err));
    CHECK(same(loaded, Timeline()));
    std::puts("  {version:1} gives default timeline");

    // Missing fields keep defaults; present fields are read.
    Timeline p;
    CHECK_ERR(fromJson(parse("{\"version\":1,\"width\":800,\"clips\":[{\"kind\":\"text\",\"text\":\"hi\",\"track\":0,\"tf\":{\"x\":0.5}}]}"), p, &err));
    CHECK(p.width == 800 && p.height == 1080 && p.fps == 30);
    CHECK(p.tracks.size() == 5 && p.markers.empty() && p.magnetMain && p.linkMain && p.rangeIn < 0 && p.rangeOut < 0);   // old file: magnet on
    CHECK(p.clips.size() == 1);
    const Clip& c = p.clips[0];
    CHECK(c.kind == ClipKind::Text && c.text == QLatin1String("hi"));
    CHECK(c.tf.x == 0.5 && c.tf.scale == 1 && c.speed == 1);
    CHECK(c.transition == Transition::None && c.style.font == QLatin1String("Segoe UI"));
    CHECK(c.keys.empty());                                              // old file: no "keys"
    CHECK(c.anim.in == Anim::None && c.anim.out == Anim::None && c.anim.inDur == 0.5);   // old file: no "anim"
    CHECK_ERR(fromJson(parse("{\"version\":1,\"clips\":[{\"anim\":{\"in\":\"swoosh\",\"out\":\"pop\",\"outDur\":2}}]}"), p, &err));
    CHECK(p.clips[0].anim.in == Anim::None && p.clips[0].anim.out == Anim::Pop && p.clips[0].anim.outDur == 2);   // unknown name: None
    CHECK(c.fill == Fill::None && c.blend == Blend::Normal && c.mask.shape == MaskShape::None && c.fillBlur == 0.5 && c.mask.w == 0.6);   // old file
    CHECK_ERR(fromJson(parse("{\"version\":1,\"clips\":[{\"fill\":\"glitter\",\"blend\":\"xor\",\"mask\":{\"shape\":\"hexagon\",\"cx\":0.2}}]}"), p, &err));
    CHECK(p.clips[0].fill == Fill::None && p.clips[0].blend == Blend::Normal && p.clips[0].mask.shape == MaskShape::None && p.clips[0].mask.cx == 0.2);   // unknown names: default
    CHECK(json.value("clips").toArray().at(0).toObject().value("blend").toString() == QLatin1String("difference"));
    CHECK(c.fx.isIdentity() && c.fx.keyColor == QColor(0, 255, 0) && c.fx.lutStrength == 1);   // old file: no "fx"
    CHECK(c.enabled && c.group == 0);                                                          // old file: no "enabled" / "group"
    CHECK(c.denoise == 0 && !c.reversed);                                                       // old file: no "denoise" / "reversed"
    CHECK_ERR(fromJson(parse("{\"version\":1,\"clips\":[{\"keys\":[{\"t\":0,\"smooth\":false},{\"t\":1,\"smooth\":true},{\"t\":2}]}]}"), p, &err));
    CHECK(p.clips[0].keys[0].ease1 == kKeyEases[0].ease1 && p.clips[0].keys[0].ease2 == kKeyEases[0].ease2);   // old "smooth": false = linear
    CHECK(p.clips[0].keys[1].ease1 == 0 && p.clips[0].keys[1].ease2 == 1 && p.clips[0].keys[2].ease2 == 1);    // true and missing = ease in-out
    CHECK(json.value("clips").toArray().at(0).toObject().value("keys").toArray().at(0).toObject().value("ease").toArray().size() == 2);
    CHECK_ERR(fromJson(parse("{\"version\":1,\"rangeIn\":1.5,\"rangeOut\":4}"), p, &err));
    CHECK(p.rangeIn == 1.5 && p.rangeOut == 4);
    std::puts("  missing fields keep defaults");

    // Rejected loads: error text set, target unchanged.
    CHECK(rejected("track index out of range", "{\"version\":1,\"clips\":[{\"track\":9}]}"));
    CHECK(rejected("video clip on an audio track", "{\"version\":1,\"clips\":[{\"track\":3}]}"));
    CHECK(rejected("fps 0", "{\"version\":1,\"fps\":0}"));
    CHECK(rejected("canvas 0x0", "{\"version\":1,\"width\":0,\"height\":0}"));
    CHECK(rejected("audio clip on a visual track", "{\"version\":1,\"clips\":[{\"kind\":\"audio\",\"track\":0}]}"));
    CHECK(rejected("track index after tracks replaced", "{\"version\":1,\"tracks\":[{\"kind\":\"visual\"}],\"clips\":[{\"track\":1}]}"));
    CHECK(rejected("unknown clip kind", "{\"version\":1,\"clips\":[{\"kind\":\"movie\"}]}"));
    CHECK(rejected("unknown transition", "{\"version\":1,\"clips\":[{\"transition\":\"spin\"}]}"));
    CHECK(rejected("speed 0", "{\"version\":1,\"clips\":[{\"speed\":0}]}"));
    CHECK(rejected("denoise above 1", "{\"version\":1,\"clips\":[{\"denoise\":1.5}]}"));
    CHECK(rejected("enabled not a bool", "{\"version\":1,\"clips\":[{\"enabled\":1}]}"));
    CHECK(rejected("group not a number", "{\"version\":1,\"clips\":[{\"group\":\"a\"}]}"));
    CHECK(rejected("group not whole", "{\"version\":1,\"clips\":[{\"group\":1.5}]}"));
    CHECK(rejected("negative group", "{\"version\":1,\"clips\":[{\"group\":-1}]}"));
    CHECK(rejected("group too large", "{\"version\":1,\"clips\":[{\"group\":2000000000}]}"));
    CHECK(rejected("out before in", "{\"version\":1,\"clips\":[{\"in\":5,\"out\":2}]}"));
    CHECK(rejected("wrong version", "{\"version\":2}"));
    CHECK(rejected("missing version", "{}"));
    CHECK(rejected("keys not an array", "{\"version\":1,\"clips\":[{\"keys\":3}]}"));
    CHECK(rejected("ease not two numbers", "{\"version\":1,\"clips\":[{\"keys\":[{\"t\":0,\"ease\":[0.5]}]}]}"));
    {   // a split can renormalise a custom curve beyond [0,1]; such a file must load again
        Timeline t; QString err;
        CHECK(fromJson(parse("{\"version\":1,\"clips\":[{\"keys\":[{\"t\":0,\"ease\":[0,3.5]}]}]}"), t, &err) && err.isEmpty());
    }
    CHECK(rejected("ease not numbers", "{\"version\":1,\"clips\":[{\"keys\":[{\"t\":0,\"ease\":[\"a\",1]}]}]}"));
    CHECK(rejected("smooth not a bool", "{\"version\":1,\"clips\":[{\"keys\":[{\"t\":0,\"smooth\":3}]}]}"));
    CHECK(rejected("negative range start", "{\"version\":1,\"rangeIn\":-3}"));
    CHECK(rejected("negative range end", "{\"version\":1,\"rangeOut\":-0.5}"));
    CHECK(rejected("range end before start", "{\"version\":1,\"rangeIn\":5,\"rangeOut\":2}"));
    CHECK(rejected("empty range", "{\"version\":1,\"rangeIn\":2,\"rangeOut\":2}"));
    CHECK(rejected("key with a bad number", "{\"version\":1,\"clips\":[{\"keys\":[{\"t\":\"x\"}]}]}"));

    // Not JSON, and a missing file.
    const QString bad = dir.filePath("bad.fdproj");
    QFile f(bad);
    CHECK(f.open(QIODevice::WriteOnly));
    f.write("this is not json {");
    f.close();
    Timeline tl = sample();
    const Timeline before = sample();
    err.clear();
    CHECK(!loadProject(bad, tl, &err));
    CHECK(err.contains("offset"));
    CHECK(same(tl, before));
    err.clear();
    CHECK(!loadProject(dir.filePath("missing.fdproj"), tl, &err));
    CHECK(!err.isEmpty());
    CHECK(same(tl, before));
    std::puts("  non-JSON and missing file rejected");

    // speed curves, adjustment layers and compound clips; wrong ones are refused
    {
        Timeline t = sample();
        Clip v = Clip::media(ClipKind::Video, "a.mp4", 10, 0, 0);
        v.curve = {{0, 1}, {4, 3.5}, {10, 0.25}};
        t.clips = {v, Clip::media(ClipKind::Video, "b.mp4", 3, 20, 1)};
        t.addAdjustment(1);
        CHECK(t.makeCompound({0}) >= 0 && t.makeCompound({int(t.clips.size()) - 1}) >= 0);   // one inside the other
        Timeline back;
        QString e;
        CHECK(fromJson(toJson(t), back, &e) && same(t, back));
        CHECK(back.clips.back().nested->clips[0].nested->clips[0].curve.size() == 3);
        QJsonObject o = toJson(t);
        const auto broken = [&](const std::function<void(QJsonObject&)>& f) {
            QJsonArray c = o["clips"].toArray();
            QJsonObject k = c.last().toObject();
            f(k);
            c.replace(c.size() - 1, k);
            QJsonObject x = o;
            x["clips"] = c;
            return !fromJson(x, back, &e) && !e.isEmpty();
        };
        CHECK(broken([](QJsonObject& k) { k.remove("timeline"); }));
        CHECK(broken([](QJsonObject& k) { k["speedCurve"] = QJsonArray{QJsonArray{0, 0}}; }));
        CHECK(broken([](QJsonObject& k) { k["speedCurve"] = QJsonArray{QJsonArray{5, 1}, QJsonArray{2, 1}}; }));
        CHECK(broken([](QJsonObject& k) { k["speedCurve"] = QJsonArray{"x"}; }));
        // values that would ask for giant pictures are limited, a film without a video track is refused, also inside a clip
        CHECK(!broken([](QJsonObject& k) { k["fx"] = QJsonObject{{"blur", 1e6}, {"vignette", -5}}; k["tf"] = QJsonObject{{"scale", 1e9}}; }));
        CHECK(back.clips.back().fx.blur == 1 && back.clips.back().fx.vignette == 0 && back.clips.back().tf.scale == 100);
        CHECK(broken([](QJsonObject& k) { QJsonObject n = k["timeline"].toObject(); n["tracks"] = QJsonArray(); n["clips"] = QJsonArray(); k["timeline"] = n; }));
        QJsonObject none = o;
        none["tracks"] = QJsonArray(); none["clips"] = QJsonArray();
        CHECK(!fromJson(none, back, &e));
        Timeline deep;                                       // as deep as it goes, and it can be opened again
        deep.clips = {Clip::media(ClipKind::Video, "a.mp4", 10, 0, 0)};
        int levels = 0;
        while (levels < 50 && deep.makeCompound({0}) >= 0) ++levels;
        CHECK(levels == 20 && fromJson(toJson(deep), back, &e) && same(deep, back));
        std::puts("  speed curves, adjustment layers and compound clips");
    }

    // subtitles
    {
        const auto s = parseSrt(QString::fromUtf8("\xEF\xBB\xBF" "1\r\n00:00:01,000 --> 00:00:02,500\r\n<i>Hello</i>\r\nyou\r\n\r\n"
            "2\r\n00:00:02.000 --> 00:00:03.5\r\nOverlap\r\n3\r\n00:01:00,000 --> 00:01:01,000 X1:0\r\n{\\an8}Top\r\n\r\n"
            "4\r\n00:00:09,000 --> 00:00:08,000\r\nbackwards\r\n\r\n5\r\nnonsense\r\n"));
        CHECK(s.size() == 3 && s[0].start == 1 && s[0].end == 2.5 && s[0].text == "Hello\nyou");
        CHECK(s[1].text == "Overlap" && s[1].start == 2 && s[1].end == 3.5 && s[2].text == "Top" && s[2].start == 60);
        CHECK(parseSrt("").empty() && parseSrt("1\n00:00:01,000 --> 00:00:02,000").empty());
        Timeline t;
        const int tracks = t.trackCount();
        CHECK(addSubtitles(t, s, TextStyle{}, 0.36) == 3 && t.trackCount() == tracks + 2);   // the overlapping one needs a second track
        CHECK(t.clips[0].track == tracks && t.clips[1].track == tracks + 1 && t.clips[2].track == tracks && t.clips[0].tf.y == 0.36);
        const auto back = parseSrt(toSrt(t));
        CHECK(back.size() == 3);
        for (size_t i = 0; i < 3; ++i) CHECK(back[i].text == s[i].text && std::abs(back[i].start - s[i].start) < 1e-9 && std::abs(back[i].end - s[i].end) < 1e-9);
        t.clips[0].enabled = false;
        t.clips[1].text = "a\n\nb";
        CHECK(parseSrt(toSrt(t)).size() == 2 && parseSrt(toSrt(t))[0].text == "a\nb");
        t.tracks[tracks].hidden = true;
        CHECK(parseSrt(toSrt(t)).size() == 1);
        CHECK(toSrt(Timeline()).isEmpty());
        // empty lines inside an entry, a smaller-than sign, a number as text
        const auto odd = parseSrt("1\n00:00:01,000 --> 00:00:02,000\nA\n\nB\n\n2\n00:00:03,000 --> 00:00:04,000\nif a <b then c> d\n\n3\n00:00:05,000 --> 00:00:06,000\n<font color=\"red\">42</font>\n");
        CHECK(odd.size() == 3 && odd[0].text == "A\nB" && odd[1].text == "if a <b then c> d" && odd[2].text == "42");
        // titles inside a compound clip that is cut and twice as fast
        Timeline c;
        c.linkMain = false;
        addSubtitles(c, {{1, 2, "one"}, {3, 5, "two"}, {7, 8, "three"}}, TextStyle{}, 0);
        const int k = c.makeCompound({0, 1, 2});
        CHECK(k == 0 && c.clips[0].start == 1);
        c.clips[0].in = 0.5; c.clips[0].out = 6.5; c.clips[0].speed = 2; c.clips[0].start = 10;   // shows 1.5 .. 7.5 of the old times
        const auto n = parseSrt(toSrt(c));
        CHECK(n.size() == 3 && n[0].start == 10 && n[0].end == 10.25 && n[1].start == 10.75 && n[1].end == 11.75 && n[2].start == 12.75 && n[2].end == 13);
        std::puts("  subtitles read and written");
    }

    // moved files
    {
        QDir d(dir.path());
        for (const char* p : {"new/2024/Trip", "new/2025/Trip", "new/x"}) d.mkpath(p);
        for (const char* p : {"new/2024/Trip/a.mp4", "new/2025/Trip/A.MP4", "new/x/b.mp4"}) { QFile n(dir.filePath(p)); CHECK(n.open(QIODevice::WriteOnly)); }
        const auto f = findMoved({"D:/old/2025/Trip/a.mp4", "D:/old/b.mp4", "D:/old/c.mp4"}, dir.filePath("new"));
        CHECK(f.size() == 2 && f["D:/old/2025/Trip/a.mp4"].endsWith("2025/Trip/A.MP4") && f["D:/old/b.mp4"].endsWith("x/b.mp4"));
        std::puts("  moved files found");
    }

    std::puts("project_test OK");
    return 0;
}
