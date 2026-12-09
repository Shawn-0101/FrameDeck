#include "model.h"
#include <algorithm>
#include <cmath>

double Timeline::duration() const {
    double d = 0;
    for (const Clip& c : clips) d = std::max(d, c.end());
    return d;
}

double Timeline::trackEnd(int track) const {
    double d = 0;
    for (const Clip& c : clips) if (c.track == track) d = std::max(d, c.end());
    return d;
}

int Timeline::firstTrack(TrackKind kind) const {
    for (int tr = 0; tr < trackCount(); ++tr) if (tracks[tr].kind == kind) return tr;
    return -1;
}

int Timeline::clipAt(int track, double t) const {
    for (size_t i = 0; i < clips.size(); ++i) {
        const Clip& c = clips[i];
        if (c.track == track && t >= c.start && t < c.end()) return int(i);
    }
    return -1;
}

int Timeline::topClipAt(double t) const {
    auto stack = visualStackAt(t);
    return stack.empty() ? -1 : stack.back();
}

std::vector<int> Timeline::visualStackAt(double t) const {
    std::vector<int> out;
    for (int tr = 0; tr < trackCount(); ++tr) {
        if (tracks[tr].kind != TrackKind::Visual || tracks[tr].hidden) continue;
        if (int i = clipAt(tr, t); i >= 0 && clips[i].visual()) out.push_back(i);
    }
    return out;
}

int Timeline::prevAdjacent(int index) const {
    const Clip& b = clips[index];
    for (size_t i = 0; i < clips.size(); ++i)
        if (int(i) != index && clips[i].track == b.track && std::abs(clips[i].end() - b.start) < 1e-6) return int(i);
    return -1;
}

bool Timeline::overlaps(int track, double start, double end, int ignore) const {
    for (size_t i = 0; i < clips.size(); ++i) {
        const Clip& c = clips[i];
        if (int(i) != ignore && c.track == track && start < c.end() - 1e-6 && end > c.start + 1e-6) return true;
    }
    return false;
}

// The animated values at `rel` seconds from the clip start; keys must not be empty. smooth = the segment's own flag.
static Keyframe sample(const std::vector<Keyframe>& k, double rel) {
    auto it = std::upper_bound(k.begin(), k.end(), rel, [](double v, const Keyframe& e) { return v < e.t; });
    if (it == k.begin()) { Keyframe r = k.front(); r.t = rel; return r; }         // before the first: hold
    const Keyframe& a = *(it - 1);
    if (it == k.end()) { Keyframe r = a; r.t = rel; return r; }                   // after the last: hold
    const Keyframe& b = *it;
    double u = (rel - a.t) / (b.t - a.t);                                         // b.t > rel >= a.t
    if (a.smooth) u = u * u * (3 - 2 * u);
    const auto mix = [u](double p, double q) { return p + (q - p) * u; };
    Keyframe r;
    r.t = rel; r.smooth = a.smooth;
    r.tf = {mix(a.tf.x, b.tf.x), mix(a.tf.y, b.tf.y), mix(a.tf.scale, b.tf.scale), mix(a.tf.rotation, b.tf.rotation),
            mix(a.tf.opacity, b.tf.opacity), mix(a.tf.cropL, b.tf.cropL), mix(a.tf.cropT, b.tf.cropT),
            mix(a.tf.cropR, b.tf.cropR), mix(a.tf.cropB, b.tf.cropB)};
    r.volume = mix(a.volume, b.volume);
    return r;
}

Transform Clip::tfAt(double timelineT) const { return keys.empty() ? tf : sample(keys, timelineT - start).tf; }
double Clip::volumeAt(double timelineT) const { return keys.empty() ? volume : sample(keys, timelineT - start).volume; }

// How far the animation has entered at t: 0 = hidden .. 1 = at rest (ease-out cubic; the out animation is the
// in animation run backwards, i.e. ease-in over time). Returns the animation, None when at rest.
void animSpans(const Clip& c, double* in, double* out) {
    *in = c.anim.in == Anim::None ? 0 : std::max(0.0, c.anim.inDur);
    *out = c.anim.out == Anim::None ? 0 : std::max(0.0, c.anim.outDur);
    if (*in + *out > c.length()) { const double k = c.length() / (*in + *out); *in *= k; *out *= k; }
}

static Anim animPhase(const Clip& c, double t, double& e) {
    const double len = c.length();
    double in, out;
    animSpans(c, &in, &out);
    const double rel = t - c.start;
    double p;
    Anim a;
    if (in > 0 && rel < in) { a = c.anim.in; p = rel / in; }
    else if (out > 0 && rel > len - out) { a = c.anim.out; p = (len - rel) / out; }
    else return Anim::None;
    if (a == Anim::Typewriter && c.kind != ClipKind::Text) return Anim::None;
    p = std::clamp(p, 0.0, 1.0);
    e = 1 - (1 - p) * (1 - p) * (1 - p);
    return a;
}

Anim activeAnim(const Clip& c, double t) { double e; return animPhase(c, t, e); }

Transform animate(const Clip& c, Transform tf, double t, double* reveal) {
    if (reveal) *reveal = 1;
    double e;
    switch (animPhase(c, t, e)) {
    case Anim::Fade: tf.opacity *= e; break;
    case Anim::SlideLeft: tf.x -= 1 - e; break;
    case Anim::SlideRight: tf.x += 1 - e; break;
    case Anim::SlideUp: tf.y -= 1 - e; break;
    case Anim::SlideDown: tf.y += 1 - e; break;
    case Anim::Zoom: tf.scale *= 0.6 + 0.4 * e; tf.opacity *= e; break;
    case Anim::Pop: tf.scale *= e < 0.7 ? 0.85 + 0.19 * e / 0.7 : 1.04 - 0.04 * (e - 0.7) / 0.3; tf.opacity *= e; break;
    case Anim::Spin: tf.rotation -= 90 * (1 - e); tf.opacity *= e; break;
    case Anim::Wipe: case Anim::Typewriter: if (reveal) *reveal = e; break;
    case Anim::None: break;
    }
    return tf;
}

bool Timeline::split(int index, double t) {
    if (index < 0 || index >= int(clips.size())) return false;
    Clip& a = clips[index];
    if (t <= a.start + 0.1 || t >= a.end() - 0.1) return false;   // no pieces shorter than 0.1 s
    Clip b = a;
    if (!a.keys.empty()) {   // both halves get a keyframe at the cut; keys are relative to each clip's start
        const double cut = t - a.start;
        Keyframe at = sample(a.keys, cut);
        a.keys.erase(std::remove_if(a.keys.begin(), a.keys.end(), [cut](const Keyframe& k) { return k.t >= cut - 1e-9; }), a.keys.end());
        a.keys.push_back(at);
        b.keys.erase(std::remove_if(b.keys.begin(), b.keys.end(), [cut](const Keyframe& k) { return k.t <= cut + 1e-9; }), b.keys.end());
        for (Keyframe& k : b.keys) k.t -= cut;
        at.t = 0;
        b.keys.insert(b.keys.begin(), at);
    }
    if (a.still) {                       // same frame, the length is divided
        a.out = a.in + (t - a.start);
        b.out = b.in + (b.end() - t);
    } else if (a.reversed) {             // the first half plays the end of the source range
        const double cut = a.origAt(t);
        a.in = cut;
        b.out = cut;
    } else {
        double cut = a.srcAt(t);
        a.out = cut;
        b.in = cut;
    }
    b.start = t;
    a.anim.out = Anim::None;             // nothing replays at the cut: the first half keeps `in`, the second `out`
    b.anim.in = Anim::None;
    b.transition = Transition::None;     // the cut between the halves is a plain cut
    clips.push_back(b);
    return true;
}

bool Timeline::packMain() {
    std::vector<int> ids;
    for (size_t i = 0; i < clips.size(); ++i) if (clips[i].track == 0) ids.push_back(int(i));
    // Centre order: a clip dropped past a neighbour's middle goes behind it.
    std::stable_sort(ids.begin(), ids.end(), [this](int a, int b) {
        return clips[a].start + clips[a].length() / 2 < clips[b].start + clips[b].length() / 2;
    });
    bool moved = false;
    double t = 0;
    for (int i : ids) {
        moved |= std::abs(clips[i].start - t) > 1e-9;
        clips[i].start = t;
        t += clips[i].length();
    }
    return moved;
}

void Timeline::rippleDelete(int index) {
    if (index < 0 || index >= int(clips.size())) return;
    const Clip gone = clips[index];
    clips.erase(clips.begin() + index);
    for (Clip& c : clips)
        if (c.track == gone.track && c.start >= gone.end() - 1e-6) c.start -= gone.length();
}

// First unlocked track of `kind` from index `from` that is free in [s, e); a new track is added if none.
static int freeTrack(Timeline& tl, TrackKind kind, int from, double s, double e) {
    for (int tr = from; tr < tl.trackCount(); ++tr)
        if (tl.tracks[tr].kind == kind && !tl.tracks[tr].locked && !tl.overlaps(tr, s, e, -1)) return tr;
    tl.tracks.push_back(Track{kind});
    return tl.trackCount() - 1;
}

int Timeline::addText(double t) {
    Clip c;
    c.kind = ClipKind::Text;
    c.text = "Your text";
    c.still = true;
    c.out = 3;
    c.start = t;
    c.track = freeTrack(*this, TrackKind::Visual, 1, t, t + 3);
    clips.push_back(c);
    return int(clips.size()) - 1;
}

bool Timeline::freezeFrame(int index, double t, double len) {
    if (index < 0 || index >= int(clips.size()) || clips[index].kind != ClipKind::Video || clips[index].still ||
        tracks[clips[index].track].locked) return false;
    Clip frame = clips[index];
    frame.in = frame.origAt(t);
    frame.reversed = false;
    if (!split(index, t)) return false;
    frame.out = frame.in + len;
    frame.start = t;
    frame.still = true;
    frame.speed = 1;
    frame.muted = true;
    frame.fadeIn = frame.fadeOut = 0;
    frame.transition = Transition::None;
    frame.anim = ClipAnim{};
    for (Clip& c : clips)
        if (c.track == frame.track && c.start >= t - 1e-6) c.start += len;
    clips.push_back(frame);
    return true;
}

int Timeline::detachAudio(int index) {
    if (index < 0 || index >= int(clips.size()) || clips[index].kind != ClipKind::Video || clips[index].still ||
        tracks[clips[index].track].locked) return -1;
    Clip a = clips[index];
    a.kind = ClipKind::Audio;
    a.transition = Transition::None;
    a.tf = Transform{};
    a.color = ColorAdjust{};
    a.track = freeTrack(*this, TrackKind::Audio, 0, a.start, a.end());
    clips[index].muted = true;
    clips.push_back(a);
    return int(clips.size()) - 1;
}
