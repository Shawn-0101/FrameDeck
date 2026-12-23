#include "project.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace {

const std::pair<const char*, ClipKind> kClipKinds[] = {
    {"video", ClipKind::Video}, {"image", ClipKind::Image}, {"audio", ClipKind::Audio}, {"text", ClipKind::Text}, {"adjust", ClipKind::Adjust}, {"compound", ClipKind::Compound}};
const std::pair<const char*, TrackKind> kTrackKinds[] = {{"visual", TrackKind::Visual}, {"audio", TrackKind::Audio}};
const std::pair<const char*, Transition> kTransitions[] = {
    {"none", Transition::None}, {"crossfade", Transition::Crossfade}, {"fadeBlack", Transition::FadeBlack},
    {"wipeLeft", Transition::WipeLeft}, {"slideLeft", Transition::SlideLeft}};
const std::pair<const char*, Anim> kAnims[] = {
    {"none", Anim::None}, {"fade", Anim::Fade}, {"slideLeft", Anim::SlideLeft}, {"slideRight", Anim::SlideRight},
    {"slideUp", Anim::SlideUp}, {"slideDown", Anim::SlideDown}, {"zoom", Anim::Zoom}, {"pop", Anim::Pop},
    {"spin", Anim::Spin}, {"wipe", Anim::Wipe}, {"typewriter", Anim::Typewriter}};

const std::pair<const char*, Fill> kFills[] = {{"none", Fill::None}, {"blur", Fill::Blur}, {"color", Fill::Color}};
const std::pair<const char*, Blend> kBlends[] = {
    {"normal", Blend::Normal}, {"multiply", Blend::Multiply}, {"screen", Blend::Screen}, {"overlay", Blend::Overlay},
    {"darken", Blend::Darken}, {"lighten", Blend::Lighten}, {"add", Blend::Add}, {"difference", Blend::Difference}};
const std::pair<const char*, MaskShape> kShapes[] = {
    {"none", MaskShape::None}, {"rect", MaskShape::Rect}, {"ellipse", MaskShape::Ellipse},
    {"heart", MaskShape::Heart}, {"star", MaskShape::Star}, {"split", MaskShape::Split}};

template <typename E, std::size_t N>
QString enumName(E v, const std::pair<const char*, E> (&table)[N]) {
    for (const auto& p : table)
        if (p.second == v) return QString::fromLatin1(p.first);
    return {};
}

template <typename E, std::size_t N>
bool parseEnum(const QString& s, const std::pair<const char*, E> (&table)[N], E& out) {
    for (const auto& p : table)
        if (s == QLatin1String(p.first)) { out = p.second; return true; }
    return false;
}

QString argb(const QColor& c) { return c.name(QColor::HexArgb); }

QJsonObject tfJson(const Transform& t) {
    QJsonObject tf;
    tf["x"] = t.x;
    tf["y"] = t.y;
    tf["scale"] = t.scale;
    tf["rotation"] = t.rotation;
    tf["opacity"] = t.opacity;
    tf["cropL"] = t.cropL;
    tf["cropT"] = t.cropT;
    tf["cropR"] = t.cropR;
    tf["cropB"] = t.cropB;
    return tf;
}

QJsonObject clipJson(const Clip& c) {
    QJsonObject j;
    j["kind"] = enumName(c.kind, kClipKinds);
    j["path"] = c.path;
    j["in"] = c.in;
    j["out"] = c.out;
    j["start"] = c.start;
    j["track"] = c.track;
    j["enabled"] = c.enabled;
    j["group"] = c.group;
    j["srcDur"] = c.srcDur;
    j["speed"] = c.speed;
    if (!c.curve.empty()) {
        QJsonArray curve;
        for (const SpeedPoint& p : c.curve) curve.append(QJsonArray{p.s, p.v});
        j["speedCurve"] = curve;
    }
    if (c.nested) j["timeline"] = toJson(*c.nested);
    j["still"] = c.still;
    j["volume"] = c.volume;
    j["muted"] = c.muted;
    j["fadeIn"] = c.fadeIn;
    j["fadeOut"] = c.fadeOut;
    j["denoise"] = c.denoise;
    j["reversed"] = c.reversed;

    j["tf"] = tfJson(c.tf);
    QJsonArray keys;
    for (const Keyframe& k : c.keys) {
        QJsonObject kj;
        kj["t"] = k.t;
        kj["tf"] = tfJson(k.tf);
        kj["volume"] = k.volume;
        kj["ease"] = QJsonArray{k.ease1, k.ease2};
        keys.append(kj);
    }
    j["keys"] = keys;

    QJsonObject color;
    color["brightness"] = c.color.brightness;
    color["contrast"] = c.color.contrast;
    color["saturation"] = c.color.saturation;
    color["temperature"] = c.color.temperature;
    j["color"] = color;

    QJsonObject fx;
    fx["blur"] = c.fx.blur;
    fx["sharpen"] = c.fx.sharpen;
    fx["vignette"] = c.fx.vignette;
    fx["chromaKey"] = c.fx.chromaKey;
    fx["keyColor"] = argb(c.fx.keyColor);
    fx["keySimilarity"] = c.fx.keySimilarity;
    fx["keyBlend"] = c.fx.keyBlend;
    fx["lut"] = c.fx.lut;
    fx["lutStrength"] = c.fx.lutStrength;
    j["fx"] = fx;

    j["transition"] = enumName(c.transition, kTransitions);
    j["transitionDur"] = c.transitionDur;
    QJsonObject anim;
    anim["in"] = enumName(c.anim.in, kAnims);
    anim["inDur"] = c.anim.inDur;
    anim["out"] = enumName(c.anim.out, kAnims);
    anim["outDur"] = c.anim.outDur;
    j["anim"] = anim;
    j["fill"] = enumName(c.fill, kFills);
    j["fillColor"] = argb(c.fillColor);
    j["fillBlur"] = c.fillBlur;
    j["blend"] = enumName(c.blend, kBlends);
    QJsonObject mask;
    mask["shape"] = enumName(c.mask.shape, kShapes);
    mask["cx"] = c.mask.cx;
    mask["cy"] = c.mask.cy;
    mask["w"] = c.mask.w;
    mask["h"] = c.mask.h;
    mask["angle"] = c.mask.angle;
    mask["feather"] = c.mask.feather;
    mask["invert"] = c.mask.invert;
    j["mask"] = mask;
    j["text"] = c.text;

    QJsonObject style;
    style["font"] = c.style.font;
    style["size"] = c.style.size;
    style["color"] = argb(c.style.color);
    style["bold"] = c.style.bold;
    style["outline"] = argb(c.style.outline);
    style["outlineWidth"] = c.style.outlineWidth;
    style["box"] = argb(c.style.box);
    j["style"] = style;
    return j;
}

// Each reader leaves its target alone when the key is absent, so defaults survive.
// On a wrong JSON type it sets err and returns false.
bool readNum(const QJsonObject& o, const char* key, double& v, QString& err) {
    const QJsonValue x = o.value(key);
    if (x.isUndefined()) return true;
    if (!x.isDouble()) { err = QString("'%1' must be a number").arg(key); return false; }
    v = x.toDouble();
    return true;
}

bool readInt(const QJsonObject& o, const char* key, int& v, QString& err) {
    double d = v;
    if (!readNum(o, key, d, err)) return false;
    if (d != std::trunc(d)) { err = QString("'%1' must be a whole number").arg(key); return false; }
    v = int(d);
    return true;
}

bool readBool(const QJsonObject& o, const char* key, bool& v, QString& err) {
    const QJsonValue x = o.value(key);
    if (x.isUndefined()) return true;
    if (!x.isBool()) { err = QString("'%1' must be true or false").arg(key); return false; }
    v = x.toBool();
    return true;
}

bool readStr(const QJsonObject& o, const char* key, QString& v, QString& err) {
    const QJsonValue x = o.value(key);
    if (x.isUndefined()) return true;
    if (!x.isString()) { err = QString("'%1' must be a string").arg(key); return false; }
    v = x.toString();
    return true;
}

bool readColor(const QJsonObject& o, const char* key, QColor& v, QString& err) {
    const QJsonValue x = o.value(key);
    if (x.isUndefined()) return true;
    const QColor c(x.toString());
    if (!x.isString() || !c.isValid()) { err = QString("'%1' must be a #AARRGGBB colour").arg(key); return false; }
    v = c;
    return true;
}

bool readObj(const QJsonObject& o, const char* key, QJsonObject& out, QString& err) {
    const QJsonValue x = o.value(key);
    if (x.isUndefined()) return true;
    if (!x.isObject()) { err = QString("'%1' must be an object").arg(key); return false; }
    out = x.toObject();
    return true;
}

template <typename E, std::size_t N>
bool readEnum(const QJsonObject& o, const char* key, E& v, const std::pair<const char*, E> (&table)[N], QString& err) {
    const QJsonValue x = o.value(key);
    if (x.isUndefined()) return true;
    if (!x.isString() || !parseEnum(x.toString(), table, v)) {
        err = QString("'%1' has unknown value %2").arg(key).arg(x.toVariant().toString());
        return false;
    }
    return true;
}

bool parseTrack(const QJsonObject& o, Track& t, QString& err) {
    return readEnum(o, "kind", t.kind, kTrackKinds, err) && readBool(o, "muted", t.muted, err)
        && readBool(o, "hidden", t.hidden, err) && readBool(o, "locked", t.locked, err);
}

bool readTf(const QJsonObject& o, Transform& t, QString& err) {
    return readNum(o, "x", t.x, err) && readNum(o, "y", t.y, err)
        && readNum(o, "scale", t.scale, err) && readNum(o, "rotation", t.rotation, err)
        && readNum(o, "opacity", t.opacity, err)
        && readNum(o, "cropL", t.cropL, err) && readNum(o, "cropT", t.cropT, err)
        && readNum(o, "cropR", t.cropR, err) && readNum(o, "cropB", t.cropB, err);
}

// "ease": [ease1, ease2]; files from before the curves have "smooth": true = ease in-out, false = linear.
bool readEase(const QJsonObject& o, Keyframe& k, QString& err) {
    if (const QJsonValue e = o.value("ease"); !e.isUndefined()) {
        const QJsonArray a = e.toArray();
        const auto ok = [](const QJsonValue& v) { return v.isDouble() && std::isfinite(v.toDouble()); };
        if (!e.isArray() || a.size() != 2 || !ok(a[0]) || !ok(a[1])) {
            err = "'ease' must be two finite numbers";
            return false;
        }
        k.ease1 = a[0].toDouble();
        k.ease2 = a[1].toDouble();
        return true;
    }
    bool smooth = true;
    if (!readBool(o, "smooth", smooth, err)) return false;
    if (!smooth) { k.ease1 = kKeyEases[0].ease1; k.ease2 = kKeyEases[0].ease2; }
    return true;
}

bool readKeys(const QJsonObject& o, std::vector<Keyframe>& keys, QString& err) {
    const QJsonValue v = o.value("keys");
    if (v.isUndefined()) return true;
    if (!v.isArray()) { err = "'keys' must be an array"; return false; }
    const QJsonArray arr = v.toArray();
    for (const QJsonValue& item : arr) {
        if (!item.isObject()) { err = "each key must be an object"; return false; }
        Keyframe k;
        QJsonObject tf;
        const QJsonObject ko = item.toObject();
        if (!readNum(ko, "t", k.t, err) || !readObj(ko, "tf", tf, err) || !readTf(tf, k.tf, err)
            || !readNum(ko, "volume", k.volume, err) || !readEase(ko, k, err))
            return false;
        keys.push_back(k);
    }
    std::stable_sort(keys.begin(), keys.end(), [](const Keyframe& a, const Keyframe& b) { return a.t < b.t; });   // tfAt needs them sorted
    return true;
}

bool readCurve(const QJsonObject& o, std::vector<SpeedPoint>& curve, QString& err) {
    const QJsonValue v = o.value("speedCurve");
    if (v.isUndefined()) return true;
    const QJsonArray arr = v.toArray();
    for (const QJsonValue& p : arr) {
        const SpeedPoint q{p.toArray().at(0).toDouble(-1), p.toArray().at(1).toDouble()};
        if (!(q.s >= 0 && q.s < 1e9 && q.v >= 0.01 && q.v <= 100) || (!curve.empty() && q.s <= curve.back().s)) {
            err = "'speedCurve' must hold [source time, speed] pairs in order, with speeds of 0.01..100";
            return false;
        }
        curve.push_back(q);
    }
    return true;
}

bool parseTimeline(const QJsonObject& o, Timeline& t, QString& err, int depth = 0);

bool readNested(const QJsonObject& o, Clip& c, QString& err, int depth) {
    if (c.kind != ClipKind::Compound) return true;
    const QJsonValue v = o.value("timeline");
    if (!v.isObject() || depth > 100) { err = "a compound clip needs a 'timeline'"; return false; }
    auto t = std::make_shared<Timeline>();
    if (!parseTimeline(v.toObject(), *t, err, depth + 1)) return false;
    c.nested = std::move(t);
    return true;
}

// A name this version does not know (a newer file) means no animation, not a broken file.
bool readAnim(const QJsonObject& o, const char* key, Anim& v, QString& err) {
    const QJsonValue x = o.value(key);
    if (x.isUndefined()) return true;
    if (!x.isString()) { err = QString("'%1' must be a string").arg(key); return false; }
    if (!parseEnum(x.toString(), kAnims, v)) v = Anim::None;
    return true;
}

// Same for the newer enums: an unknown name (a newer file) gives the default.
template <typename E, std::size_t N>
bool readEnumOr(const QJsonObject& o, const char* key, E& v, const std::pair<const char*, E> (&table)[N], QString& err) {
    const QJsonValue x = o.value(key);
    if (x.isUndefined()) return true;
    if (!x.isString()) { err = QString("'%1' must be a string").arg(key); return false; }
    if (!parseEnum(x.toString(), table, v)) v = table[0].second;
    return true;
}

bool parseClip(const QJsonObject& o, Clip& c, QString& err, int depth) {
    QJsonObject tf, color, fx, style, anim, mask;
    return readEnum(o, "kind", c.kind, kClipKinds, err)
        && readStr(o, "path", c.path, err)
        && readNum(o, "in", c.in, err) && readNum(o, "out", c.out, err)
        && readNum(o, "start", c.start, err) && readInt(o, "track", c.track, err)
        && readBool(o, "enabled", c.enabled, err) && readInt(o, "group", c.group, err)
        && readNum(o, "srcDur", c.srcDur, err) && readNum(o, "speed", c.speed, err)
        && readBool(o, "still", c.still, err)
        && readNum(o, "volume", c.volume, err) && readBool(o, "muted", c.muted, err)
        && readNum(o, "fadeIn", c.fadeIn, err) && readNum(o, "fadeOut", c.fadeOut, err)
        && readNum(o, "denoise", c.denoise, err) && readBool(o, "reversed", c.reversed, err)
        && readObj(o, "tf", tf, err)
        && readTf(tf, c.tf, err)
        && readKeys(o, c.keys, err)
        && readCurve(o, c.curve, err) && readNested(o, c, err, depth)
        && readObj(o, "color", color, err)
        && readNum(color, "brightness", c.color.brightness, err)
        && readNum(color, "contrast", c.color.contrast, err)
        && readNum(color, "saturation", c.color.saturation, err)
        && readNum(color, "temperature", c.color.temperature, err)
        && readObj(o, "fx", fx, err)
        && readNum(fx, "blur", c.fx.blur, err) && readNum(fx, "sharpen", c.fx.sharpen, err)
        && readNum(fx, "vignette", c.fx.vignette, err) && readBool(fx, "chromaKey", c.fx.chromaKey, err)
        && readColor(fx, "keyColor", c.fx.keyColor, err)
        && readNum(fx, "keySimilarity", c.fx.keySimilarity, err) && readNum(fx, "keyBlend", c.fx.keyBlend, err)
        && readStr(fx, "lut", c.fx.lut, err) && readNum(fx, "lutStrength", c.fx.lutStrength, err)
        && readEnum(o, "transition", c.transition, kTransitions, err)
        && readNum(o, "transitionDur", c.transitionDur, err)
        && readObj(o, "anim", anim, err)
        && readAnim(anim, "in", c.anim.in, err) && readNum(anim, "inDur", c.anim.inDur, err)
        && readAnim(anim, "out", c.anim.out, err) && readNum(anim, "outDur", c.anim.outDur, err)
        && readEnumOr(o, "fill", c.fill, kFills, err) && readColor(o, "fillColor", c.fillColor, err)
        && readNum(o, "fillBlur", c.fillBlur, err) && readEnumOr(o, "blend", c.blend, kBlends, err)
        && readObj(o, "mask", mask, err)
        && readEnumOr(mask, "shape", c.mask.shape, kShapes, err)
        && readNum(mask, "cx", c.mask.cx, err) && readNum(mask, "cy", c.mask.cy, err)
        && readNum(mask, "w", c.mask.w, err) && readNum(mask, "h", c.mask.h, err)
        && readNum(mask, "angle", c.mask.angle, err) && readNum(mask, "feather", c.mask.feather, err)
        && readBool(mask, "invert", c.mask.invert, err)
        && readStr(o, "text", c.text, err)
        && readObj(o, "style", style, err)
        && readStr(style, "font", c.style.font, err)
        && readNum(style, "size", c.style.size, err)
        && readColor(style, "color", c.style.color, err)
        && readBool(style, "bold", c.style.bold, err)
        && readColor(style, "outline", c.style.outline, err)
        && readNum(style, "outlineWidth", c.style.outlineWidth, err)
        && readColor(style, "box", c.style.box, err);
}

// Parses into a temporary Timeline, so a failure never touches the caller's data.
// Sizes that the renderer turns into pixels: a wrong file must not ask for a picture of a million pixels.
void limitValues(Clip& c) {
    const auto unit = [](double& v) { v = std::clamp(v, 0.0, 1.0); };
    for (double* v : {&c.fx.blur, &c.fx.sharpen, &c.fx.vignette, &c.fx.keySimilarity, &c.fx.keyBlend, &c.fx.lutStrength, &c.fillBlur, &c.mask.feather,
                      &c.style.outlineWidth}) unit(*v);
    c.style.size = std::clamp(c.style.size, 0.0, 4.0);
    for (double* v : {&c.mask.w, &c.mask.h}) *v = std::clamp(*v, 0.0, 100.0);
    const auto limit = [&](Transform& t) {
        t.scale = std::clamp(t.scale, 0.0, 100.0);
        for (double* v : {&t.opacity, &t.cropL, &t.cropT, &t.cropR, &t.cropB}) unit(*v);
        for (double* v : {&t.x, &t.y}) *v = std::clamp(*v, -100.0, 100.0);
    };
    limit(c.tf);
    for (Keyframe& k : c.keys) limit(k.tf);
}

bool parseTimeline(const QJsonObject& o, Timeline& t, QString& err, int depth) {
    const QJsonValue version = o.value("version");
    if (!version.isDouble() || version.toDouble() != 1) { err = "'version' must be 1"; return false; }
    if (!readInt(o, "width", t.width, err) || !readInt(o, "height", t.height, err)
        || !readNum(o, "fps", t.fps, err) || !readColor(o, "background", t.background, err))
        return false;
    if (t.width < 2 || t.height < 2 || t.width > 16384 || t.height > 16384) { err = "canvas size must be 2..16384 pixels"; return false; }
    if (!(t.fps > 0 && t.fps <= 240)) { err = "fps must be between 0 and 240"; return false; }

    if (!readBool(o, "magnetMain", t.magnetMain, err) || !readBool(o, "linkMain", t.linkMain, err) || !readNum(o, "rangeIn", t.rangeIn, err)
        || !readNum(o, "rangeOut", t.rangeOut, err)) return false;
    for (const char* key : {"rangeIn", "rangeOut"})
        if (o.contains(key) && !(std::isfinite(o.value(key).toDouble()) && o.value(key).toDouble() >= 0)) {
            err = QString("'%1' must be a finite number, not negative").arg(key);
            return false;
        }
    if (t.rangeIn >= 0 && t.rangeOut >= 0 && t.rangeIn >= t.rangeOut) { err = "the range start must be before its end"; return false; }
    if (o.contains("markers")) {
        const QJsonValue m = o.value("markers");
        if (!m.isArray()) { err = "'markers' must be an array"; return false; }
        t.markers.clear();
        const QJsonArray arr = m.toArray();
        for (const QJsonValue& v : arr) {
            if (!v.isDouble()) { err = "'markers' must contain numbers"; return false; }
            t.markers.push_back(v.toDouble());
        }
        const QJsonArray colors = o.value("markerColors").toArray();
        for (int i = 0; i < std::min(int(t.markers.size()), int(colors.size())); ++i) t.markers[i].color = std::max(0, colors[i].toInt());
    }

    if (o.contains("tracks")) {
        const QJsonValue v = o.value("tracks");
        if (!v.isArray()) { err = "'tracks' must be an array"; return false; }
        t.tracks.clear();
        const QJsonArray arr = v.toArray();
        for (const QJsonValue& item : arr) {
            if (!item.isObject()) { err = "each track must be an object"; return false; }
            Track tr;
            if (!parseTrack(item.toObject(), tr, err)) return false;
            t.tracks.push_back(tr);
        }
        if (t.tracks.empty() || t.tracks[0].kind != TrackKind::Visual) { err = "the first track must be a video track"; return false; }
    }

    if (o.contains("clips")) {
        const QJsonValue v = o.value("clips");
        if (!v.isArray()) { err = "'clips' must be an array"; return false; }
        t.clips.clear();
        const QJsonArray arr = v.toArray();
        for (int i = 0; i < arr.size(); ++i) {
            if (!arr[i].isObject()) { err = QString("clips[%1] must be an object").arg(i); return false; }
            Clip c;
            if (!parseClip(arr[i].toObject(), c, err, depth)) { err = QString("clips[%1]: %2").arg(i).arg(err); return false; }
            t.clips.push_back(c);
        }
    }

    for (int i = 0; i < int(t.clips.size()); ++i) {
        const Clip& c = t.clips[i];
        if (c.track < 0 || c.track >= t.trackCount()) {
            err = QString("clips[%1]: track %2 is not a track index (0..%3)").arg(i).arg(c.track).arg(t.trackCount() - 1);
            return false;
        }
        if ((t.tracks[c.track].kind == TrackKind::Audio) != (c.kind == ClipKind::Audio)) {
            err = QString("clips[%1]: clip kind does not match the kind of track %2").arg(i).arg(c.track);
            return false;
        }
        if (!(c.denoise >= 0 && c.denoise <= 1)) { err = QString("clips[%1]: denoise must be 0..1").arg(i); return false; }
        if (c.group < 0 || c.group > 1000000000) { err = QString("clips[%1]: group must be 0..1000000000").arg(i); return false; }   // room for new ids
        limitValues(t.clips[i]);
        if (!(c.speed > 0)) { err = QString("clips[%1]: speed must be greater than 0").arg(i); return false; }
        if (c.out < c.in) { err = QString("clips[%1]: out is before in").arg(i); return false; }
    }
    return true;
}

} // namespace

QJsonObject toJson(const Timeline& tl) {
    QJsonObject o;
    o["version"] = 1;
    o["width"] = tl.width;
    o["height"] = tl.height;
    o["fps"] = tl.fps;
    o["background"] = argb(tl.background);

    QJsonArray markers;
    QJsonArray colors;                                // apart from the times, so an older FrameDeck can open the file
    for (const Marker& m : tl.markers) { markers.append(m.t); colors.append(m.color); }
    o["markers"] = markers;
    o["markerColors"] = colors;
    o["linkMain"] = tl.linkMain;
    o["magnetMain"] = tl.magnetMain;
    if (tl.rangeIn >= 0) o["rangeIn"] = tl.rangeIn;
    if (tl.rangeOut >= 0) o["rangeOut"] = tl.rangeOut;

    QJsonArray tracks;
    for (const Track& t : tl.tracks) {
        QJsonObject j;
        j["kind"] = enumName(t.kind, kTrackKinds);
        j["muted"] = t.muted;
        j["hidden"] = t.hidden;
        j["locked"] = t.locked;
        tracks.append(j);
    }
    o["tracks"] = tracks;

    QJsonArray clips;
    for (const Clip& c : tl.clips) clips.append(clipJson(c));
    o["clips"] = clips;
    return o;
}

bool fromJson(const QJsonObject& o, Timeline& tl, QString* error) {
    Timeline t;
    QString err;
    if (!parseTimeline(o, t, err)) {
        if (error) *error = err;
        return false;
    }
    tl = t;
    return true;
}

bool saveProject(const Timeline& tl, const QString& path, QString* error) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = QString("cannot write %1: %2").arg(path, f.errorString());
        return false;
    }
    const QByteArray bytes = QJsonDocument(toJson(tl)).toJson(QJsonDocument::Indented);
    if (f.write(bytes) != bytes.size() || !f.commit()) {
        if (error) *error = QString("cannot save %1: %2").arg(path, f.errorString());
        return false;
    }
    return true;
}

bool loadProject(const QString& path, Timeline& tl, QString* error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QString("cannot read %1: %2").arg(path, f.errorString());
        return false;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError) {
        if (error) *error = QString("%1: JSON parse error at offset %2: %3").arg(path).arg(pe.offset).arg(pe.errorString());
        return false;
    }
    if (!doc.isObject()) {
        if (error) *error = QString("%1: top level is not a JSON object").arg(path);
        return false;
    }
    return fromJson(doc.object(), tl, error);
}
