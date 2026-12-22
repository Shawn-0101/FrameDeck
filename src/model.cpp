#include "model.h"
#include <algorithm>
#include <cmath>
#include <map>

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
        if (int i = clipAt(tr, t); i >= 0 && clips[i].visual() && clips[i].enabled) out.push_back(i);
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

static double progress(double ease1, double ease2, double w) {
    const double v = 1 - w;
    return 3 * v * v * w * ease1 + 3 * v * w * w * ease2 + w * w * w;
}

// The animated values at `rel` seconds from the clip start; keys must not be empty. The curve is the segment's own.
static Keyframe sample(const std::vector<Keyframe>& k, double rel) {
    auto it = std::upper_bound(k.begin(), k.end(), rel, [](double v, const Keyframe& e) { return v < e.t; });
    if (it == k.begin()) { Keyframe r = k.front(); r.t = rel; return r; }         // before the first: hold
    const Keyframe& a = *(it - 1);
    if (it == k.end()) { Keyframe r = a; r.t = rel; return r; }                   // after the last: hold
    const Keyframe& b = *it;
    const double u = progress(a.ease1, a.ease2, (rel - a.t) / (b.t - a.t));       // b.t > rel >= a.t
    const auto mix = [u](double p, double q) { return p + (q - p) * u; };
    Keyframe r = a;
    r.t = rel;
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

// Cuts the timing curve (0, e1, e2, 1) at w with de Casteljau and rescales each half to run 0..1 again.
// The x controls stay evenly spaced because x is linear in time, so only the y values change.
static void cutEase(double e1, double e2, double w, double* left, double* right) {
    const auto lerp = [w](double p, double q) { return p + (q - p) * w; };
    const double b0 = lerp(0, e1), b1 = lerp(e1, e2), b2 = lerp(e2, 1), c0 = lerp(b0, b1), c1 = lerp(b1, b2), d = lerp(c0, c1);
    if (std::abs(d) < 1e-9 || std::abs(1 - d) < 1e-9) {   // a half with no progress has no curve to rescale: run it linear
        left[0] = right[0] = 1.0 / 3;
        left[1] = right[1] = 2.0 / 3;
        return;
    }
    left[0] = b0 / d; left[1] = c0 / d;
    right[0] = (c1 - d) / (1 - d); right[1] = (b2 - d) / (1 - d);
}

// Both halves get a keyframe at the cut (keys are relative to the clip start); `right` starts as a copy of `left`.
static void cutKeys(std::vector<Keyframe>& left, std::vector<Keyframe>& right, double cut) {
    Keyframe at = sample(left, cut);
    const auto it = std::upper_bound(left.begin(), left.end(), cut, [](double v, const Keyframe& e) { return v < e.t; });
    const bool inside = it != left.begin() && it != left.end() && cut - (it - 1)->t > 1e-9;
    double l[2], r[2];
    if (inside) cutEase((it - 1)->ease1, (it - 1)->ease2, (cut - (it - 1)->t) / (it->t - (it - 1)->t), l, r);
    left.erase(std::remove_if(left.begin(), left.end(), [cut](const Keyframe& k) { return k.t >= cut - 1e-9; }), left.end());
    right.erase(std::remove_if(right.begin(), right.end(), [cut](const Keyframe& k) { return k.t <= cut + 1e-9; }), right.end());
    for (Keyframe& k : right) k.t -= cut;
    if (inside) {
        left.back().ease1 = l[0]; left.back().ease2 = l[1];
        at.ease1 = r[0]; at.ease2 = r[1];
    }
    left.push_back(at);
    at.t = 0;
    right.insert(right.begin(), at);
}

void Clip::moveEdge(double t, bool left) {
    const bool endless = still || srcDur <= 0;
    const double least = std::min(0.1, length());
    if (left) {
        const double room = still ? start : (reversed ? (endless ? start * speed : srcDur - out) : in) / speed;
        const double lo = std::max(0.0, start - room), d = std::clamp(t, lo, std::max(lo, end() - least)) - start;
        if (d > 0 && !keys.empty()) { std::vector<Keyframe> gone = keys; cutKeys(gone, keys, d); }
        else for (Keyframe& k : keys) k.t -= d;
        if (still) out -= d; else if (reversed) out -= d * speed; else in += d * speed;
        start += d;
    } else {
        const double lo = start + least, room = (reversed ? in : srcDur - out) / speed;
        const double e = std::max(t, lo), d = (still || (endless && !reversed) ? e : std::min(e, std::max(lo, end() + room))) - end();
        if (still) out += d; else if (reversed) in -= d * speed; else out += d * speed;
    }
}

bool Timeline::split(int index, double t, double minPiece) {
    if (index < 0 || index >= int(clips.size())) return false;
    Clip& a = clips[index];
    if (t < a.start + minPiece - 1e-9 || t > a.end() - minPiece + 1e-9) return false;
    Clip b = a;
    if (!a.keys.empty()) cutKeys(a.keys, b.keys, t - a.start);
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
    a.fadeOut = 0;
    b.anim.in = Anim::None;
    b.fadeIn = 0;
    b.transition = Transition::None;     // the cut between the halves is a plain cut
    clips.push_back(b);
    return true;
}

bool Timeline::trim(int index, double t, bool left, double minPiece) {
    if (index < 0 || index >= int(clips.size())) return false;
    const Clip orig = clips[index];
    if (!split(index, t, minPiece)) return false;
    if (left) clips[index] = clips.back();
    Clip& kept = clips[index];
    kept.anim = orig.anim;                           // split cleared what belongs to the cut
    kept.fadeIn = orig.fadeIn;
    kept.fadeOut = orig.fadeOut;
    kept.transition = orig.transition;
    clips.pop_back();
    return true;
}

int Timeline::newGroup() const {
    int g = 0;
    for (const Clip& c : clips) g = std::max(g, c.group);
    return g + 1;
}

void Timeline::regroup(size_t first) {
    std::map<int, int> ids;
    int next = newGroup();
    for (size_t i = first; i < clips.size(); ++i) {
        if (!clips[i].group) continue;
        const auto [it, added] = ids.emplace(clips[i].group, next);
        next += added;
        clips[i].group = it->second;
    }
}

bool Timeline::splitLinked(int index, double t) {
    if (!split(index, t)) return false;
    const int g = clips[index].group;
    if (!g) return true;
    for (size_t i = 0, n = clips.size(); i < n; ++i)
        if (clips[i].group == g && !tracks[clips[i].track].locked) split(int(i), t);
    const int right = newGroup();
    for (Clip& c : clips)
        if (c.group == g && c.start >= t - 1e-6 && !tracks[c.track].locked) c.group = right;
    return true;
}

std::vector<double> Timeline::starts() const {
    std::vector<double> s;
    for (const Clip& c : clips) s.push_back(c.start);
    return s;
}

void Timeline::syncGroups(const std::vector<double>& was) {
    std::map<int, std::vector<int>> groups;          // members, visual clips from the lowest track up, then sounds
    for (size_t i = 0; i < clips.size(); ++i) if (clips[i].group) groups[clips[i].group].push_back(int(i));
    std::vector<double> moved(clips.size());
    for (size_t i = 0; i < clips.size(); ++i) moved[i] = clips[i].start - was[i];
    // The source time at timeline time 0: equal for a video and its own sound.
    const auto origin = [&](int i) { const Clip& c = clips[i]; return c.reversed ? c.out + was[i] * c.speed : c.in - was[i] * c.speed; };
    std::vector<int> partners;
    for (auto& [id, members] : groups) {
        std::stable_sort(members.begin(), members.end(), [this](int a, int b) {
            const Clip &x = clips[a], &y = clips[b];
            return x.visual() != y.visual() ? x.visual() : x.track < y.track;
        });
        for (int p : members) {
            const Clip& c = clips[p];
            if (tracks[c.track].locked) continue;
            int lead = -1;
            double best = 0;
            for (int l : members) {
                const Clip& o = clips[l];
                if (!o.visual() || (c.visual() && o.track >= c.track)) break;
                double score = std::min(was[p] + c.length(), was[l] + o.length()) - std::max(was[p], was[l]);   // overlap, or minus the gap
                if (!c.path.isEmpty() && c.path == o.path && c.reversed == o.reversed && std::abs(origin(p) - origin(l)) < 0.01) score += 1e6;
                if (lead < 0 || score > best + 1e-9) { lead = l; best = score; }
            }
            if (lead < 0) continue;
            partners.push_back(p);
            if (c.visual() && std::abs(moved[lead]) < 1e-9) continue;   // a picture that the edit itself moved stays there when the one below did not move
            const double d = moved[p] = moved[lead], to = was[p] + d;
            if (std::abs(to - clips[p].start) < 1e-9) continue;
            clips[p].start = was[p];
            if (to < 0) trim(p, -d, true);           // -d is the time that lands on 0
            clips[p].start = std::max(0.0, clips[p].start + d);
        }
    }
    for (int i : partners) {
        const Clip c = clips[i];
        if (overlaps(c.track, c.start, c.end(), i)) clips[i].track = freeTrack(tracks[c.track].kind, c.visual() ? 1 : 0, c.start, c.end());
    }
}

bool Timeline::packMain(bool keepOrder) {
    if (tracks.empty() || tracks[0].locked) return false;
    const std::vector<double> was = starts();
    std::vector<int> ids;
    for (size_t i = 0; i < clips.size(); ++i) if (clips[i].track == 0) ids.push_back(int(i));
    // Centre order: a clip dropped past a neighbour's middle goes behind it.
    std::stable_sort(ids.begin(), ids.end(), [&](int a, int b) {
        if (keepOrder) return clips[a].start < clips[b].start;
        return clips[a].start + clips[a].length() / 2 < clips[b].start + clips[b].length() / 2;
    });
    bool moved = false;
    double t = 0;
    for (int i : ids) {
        moved |= std::abs(clips[i].start - t) > 1e-9;
        clips[i].start = t;
        t += clips[i].length();
    }
    syncGroups(was);
    return moved;
}

void Timeline::rippleDelete(int index) {
    if (index < 0 || index >= int(clips.size())) return;
    const Clip gone = clips[index];
    clips.erase(clips.begin() + index);
    for (Clip& c : clips)
        if (c.track == gone.track && c.start >= gone.end() - 1e-6) c.start -= gone.length();
}

int Timeline::freeTrack(TrackKind kind, int from, double s, double e) {
    for (int tr = from; tr < trackCount(); ++tr)
        if (tracks[tr].kind == kind && !tracks[tr].locked && !overlaps(tr, s, e, -1)) return tr;
    tracks.push_back(Track{kind});
    return trackCount() - 1;
}

int Timeline::addText(double t) {
    Clip c;
    c.kind = ClipKind::Text;
    c.text = "Your text";
    c.still = true;
    c.out = 3;
    c.start = t;
    c.track = freeTrack(TrackKind::Visual, 1, t, t + 3);
    clips.push_back(c);
    return int(clips.size()) - 1;
}

bool Timeline::freezeFrame(int index, double t, double len) {
    if (index < 0 || index >= int(clips.size()) || clips[index].kind != ClipKind::Video || clips[index].still ||
        tracks[clips[index].track].locked) return false;
    Clip frame = clips[index];
    frame.in = frame.origAt(t);
    frame.reversed = false;
    if (!splitLinked(index, t)) return false;
    frame.out = frame.in + len;
    frame.start = t;
    frame.still = true;
    frame.speed = 1;
    frame.muted = true;
    frame.fadeIn = frame.fadeOut = 0;
    frame.transition = Transition::None;
    frame.anim = ClipAnim{};
    const std::vector<double> was = starts();
    for (Clip& c : clips)
        if (c.track == frame.track && c.start >= t - 1e-6) c.start += len;
    syncGroups(was);
    clips.push_back(frame);
    return true;
}

int Timeline::detachAudio(int index) {
    if (index < 0 || index >= int(clips.size()) || clips[index].kind != ClipKind::Video || clips[index].still ||
        tracks[clips[index].track].locked) return -1;
    Clip a = clips[index];
    a.kind = ClipKind::Audio;
    a.group = 0;
    a.transition = Transition::None;
    a.tf = Transform{};
    a.color = ColorAdjust{};
    a.track = freeTrack(TrackKind::Audio, 0, a.start, a.end());
    clips[index].muted = true;
    clips.push_back(a);
    return int(clips.size()) - 1;
}
