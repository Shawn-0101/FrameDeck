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
const std::vector<SpeedPreset>& speedPresets() {
    static const std::vector<SpeedPreset> p = {
        {"None", {}},
        {"Montage", {{0, 1}, {0.2, 4}, {0.45, 0.5}, {0.6, 0.5}, {0.8, 4}, {1, 1}}},
        {"Hero", {{0, 4}, {0.35, 4}, {0.45, 0.4}, {0.6, 0.4}, {0.7, 4}, {1, 4}}},
        {"Bullet", {{0, 5}, {0.4, 5}, {0.48, 0.3}, {0.55, 0.3}, {0.63, 5}, {1, 5}}},
        {"Jump cut", {{0, 1}, {0.4, 1}, {0.45, 6}, {0.55, 6}, {0.6, 1}, {1, 1}}},
        {"Flash in", {{0, 6}, {0.45, 6}, {0.7, 1}, {1, 1}}},
        {"Flash out", {{0, 1}, {0.3, 1}, {0.55, 6}, {1, 6}}}};
    return p;
}

// Seconds from point a to source time s, when the speed goes evenly from a to b.
static double segmentTime(const SpeedPoint& a, const SpeedPoint& b, double s) {
    const double k = (b.v - a.v) / (b.s - a.s);
    return std::abs(b.v - a.v) < 1e-9 ? (s - a.s) / a.v : std::log1p(k * (s - a.s) / a.v) / k;
}

// Playing time from the first point to source time s (negative before it), and back.
static double curveTime(const std::vector<SpeedPoint>& c, double s) {
    if (s <= c[0].s) return (s - c[0].s) / c[0].v;
    double t = 0;
    for (size_t i = 0; i + 1 < c.size(); ++i) {
        if (s <= c[i + 1].s) return t + segmentTime(c[i], c[i + 1], s);
        t += segmentTime(c[i], c[i + 1], c[i + 1].s);
    }
    return t + (s - c.back().s) / c.back().v;
}
static double curveSource(const std::vector<SpeedPoint>& c, double t) {
    if (t <= 0) return c[0].s + t * c[0].v;
    for (size_t i = 0; i + 1 < c.size(); ++i) {
        const SpeedPoint &a = c[i], &b = c[i + 1];
        const double len = segmentTime(a, b, b.s), k = (b.v - a.v) / (b.s - a.s);
        if (t <= len) return std::abs(b.v - a.v) < 1e-9 ? a.s + t * a.v : a.s + a.v * std::expm1(k * t) / k;
        t -= len;
    }
    return c.back().s + t * c.back().v;
}

double Clip::played(double a, double b) const { return curve.empty() ? (b - a) / speed : (curveTime(curve, b) - curveTime(curve, a)) / speed; }
double Clip::sourceAfter(double s, double d) const { return curve.empty() ? s + d * speed : curveSource(curve, curveTime(curve, s) + d * speed); }

double Clip::speedAt(double t) const {
    if (curve.empty()) return speed;
    const double s = origAt(t);
    const auto it = std::upper_bound(curve.begin(), curve.end(), s, [](double x, const SpeedPoint& p) { return x < p.s; });
    if (it == curve.begin()) return speed * curve.front().v;
    if (it == curve.end()) return speed * curve.back().v;
    const SpeedPoint &a = *(it - 1), &b = *it;
    return speed * (a.v + (b.v - a.v) * (s - a.s) / (b.s - a.s));
}

double Clip::volumeAt(double timelineT) const { return keys.empty() ? volume : sample(keys, timelineT - start).volume; }

int sharedAttributes(const Clip& a, const Clip& b) {
    const auto has = [](const Clip& c) {
        int m = 0;
        const bool picture = c.kind == ClipKind::Video || c.kind == ClipKind::Image || c.kind == ClipKind::Compound;
        if (picture || c.kind == ClipKind::Text) m |= AttrTransform | AttrBlend | AttrAnimation;
        if (picture || c.kind == ClipKind::Adjust) m |= AttrColour | AttrEffects | AttrMask;
        if (picture) m |= AttrBackground;
        if (c.kind == ClipKind::Video || c.kind == ClipKind::Audio || c.kind == ClipKind::Compound) m |= AttrAudio;
        if (c.kind == ClipKind::Text) m |= AttrTextStyle;
        return m;
    };
    return has(a) & has(b);
}

void pasteAttributes(Clip& to, const Clip& from, int attributes) {
    const int what = attributes & sharedAttributes(from, to);
    if (what & (AttrTransform | AttrAudio)) {
        // Both are keyed together: every key time of either clip stays, each value comes from the clip that owns it now.
        const Clip old = to;
        const Clip &a = what & AttrTransform ? from : old, &b = what & AttrAudio ? from : old;
        to.tf = a.tf;
        to.volume = b.volume;
        to.keys = a.keys;
        if (&a != &b) {
            for (const Keyframe& k : b.keys)
                if (std::none_of(a.keys.begin(), a.keys.end(), [&](const Keyframe& o) { return std::abs(o.t - k.t) < 1e-6; })) to.keys.push_back(k);
            std::sort(to.keys.begin(), to.keys.end(), [](const Keyframe& x, const Keyframe& y) { return x.t < y.t; });
            for (Keyframe& k : to.keys) { k.tf = a.tfAt(a.start + k.t); k.volume = b.volumeAt(b.start + k.t); }
        }
        if (to.kind == ClipKind::Text) {             // a title has no crop
            const auto uncrop = [](Transform& t) { t.cropL = t.cropT = t.cropR = t.cropB = 0; };
            uncrop(to.tf);
            for (Keyframe& k : to.keys) uncrop(k.tf);
        }
    }
    if (what & AttrBlend) to.blend = from.blend;
    if (what & AttrColour) to.color = from.color;
    if (what & AttrEffects) to.fx = from.fx;
    if (what & AttrMask) to.mask = from.mask;
    if (what & AttrBackground) { to.fill = from.fill; to.fillColor = from.fillColor; to.fillBlur = from.fillBlur; }
    if (what & AttrAnimation) to.anim = from.anim;
    if (what & AttrTextStyle) to.style = from.style;
    if (what & AttrAudio) {
        to.fadeIn = std::min(from.fadeIn, to.length());
        to.fadeOut = std::min(from.fadeOut, to.length());
        to.denoise = from.denoise;
    }
}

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
        const double room = still || (reversed && endless) ? start : reversed ? played(out, srcDur) : played(0, in);
        const double lo = std::max(0.0, start - room), d = std::clamp(t, lo, std::max(lo, end() - least)) - start;
        if (d > 0 && !keys.empty()) { std::vector<Keyframe> gone = keys; cutKeys(gone, keys, d); }
        else for (Keyframe& k : keys) k.t -= d;
        if (still) out -= d; else if (reversed) out = sourceAfter(out, -d); else in = sourceAfter(in, d);
        start += d;
    } else {
        const double lo = start + least, room = reversed ? played(0, in) : played(out, srcDur);
        const double e = std::max(t, lo), d = (still || (endless && !reversed) ? e : std::min(e, std::max(lo, end() + room))) - end();
        if (still) out += d; else if (reversed) in = sourceAfter(in, -d); else out = sourceAfter(out, d);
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

std::vector<int> Timeline::riders(const std::vector<double>& at, size_t first) const {
    std::vector<int> ride(clips.size(), -1);
    if (!linkMain) return ride;
    std::vector<std::pair<double, int>> main[2];     // start and index, old and new clips
    std::map<int, int> lead;                         // of each group: its lowest picture, else its lowest sound; -1 = a member is on Main
    const auto rank = [this](int i) { return std::pair(!clips[i].visual(), clips[i].track); };
    for (int i = 0; i < int(clips.size()); ++i) {
        const Clip& c = clips[i];
        if (c.track == 0) main[size_t(i) >= first].emplace_back(at[i], i);
        if (!c.group) continue;
        const auto [it, added] = lead.emplace(c.group, i);
        if (c.track == 0) it->second = -1;
        else if (!added && it->second >= 0 && rank(i) < rank(it->second)) it->second = i;
    }
    for (auto& m : main) std::sort(m.begin(), m.end());
    for (int i = 0; i < int(clips.size()); ++i) {
        const int l = clips[i].group ? lead[clips[i].group] : i;
        if (l < 0 || clips[i].track == 0 || tracks[clips[l].track].locked) continue;
        const Clip& c = clips[l];
        const auto& m = main[size_t(l) >= first];
        auto it = std::upper_bound(m.begin(), m.end(), std::pair(at[l] + 1e-6, int(clips.size())));
        if (it == m.begin()) continue;
        const auto [s, under] = *--it;
        const double e = s + clips[under].length();
        if (at[l] < e - 1e-6 && (c.visual() || at[l] + c.length() <= e + 1e-6)) ride[i] = under;
    }
    return ride;
}

void Timeline::settle(const std::vector<int>& ids) {
    for (int i : ids) {
        const Clip c = clips[i];
        if (overlaps(c.track, c.start, c.end(), i)) clips[i].track = freeTrack(tracks[c.track].kind, c.visual() ? 1 : 0, c.start, c.end());
    }
}

void Timeline::syncGroups(const std::vector<double>& was, const std::vector<int>& ride) {
    std::vector<int> partners;
    const auto shift = [&](int i, double d) {
        clips[i].start = was[i];
        if (was[i] + d < 0) trim(i, -d, true);       // -d is the time that lands on 0
        clips[i].start = std::max(0.0, clips[i].start + d);
    };
    std::vector<char> rode(clips.size());
    for (size_t i = 0; i < clips.size(); ++i) {
        if (ride[i] < 0 || clips[i].track == 0 || tracks[clips[i].track].locked) continue;
        const double d = clips[ride[i]].start - was[ride[i]];
        if (std::abs(d) < 1e-9) continue;
        shift(int(i), d);
        rode[i] = 1;
        partners.push_back(int(i));
    }
    std::map<int, std::vector<int>> groups;          // members, visual clips from the lowest track up, then sounds
    for (size_t i = 0; i < clips.size(); ++i) if (clips[i].group) groups[clips[i].group].push_back(int(i));
    std::vector<double> moved(clips.size());
    for (size_t i = 0; i < clips.size(); ++i) moved[i] = clips[i].start - was[i];
    // The source time at timeline time 0: equal for a video and its own sound.
    const auto origin = [&](int i) { const Clip& c = clips[i]; return c.reversed ? c.out + was[i] * c.speed : c.in - was[i] * c.speed; };
    for (auto& [id, members] : groups) {
        std::stable_sort(members.begin(), members.end(), [this](int a, int b) {
            const Clip &x = clips[a], &y = clips[b];
            return x.visual() != y.visual() ? x.visual() : x.track < y.track;
        });
        for (int p : members) {
            const Clip& c = clips[p];
            if (rode[p] || tracks[c.track].locked) continue;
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
            shift(p, d);
        }
    }
    settle(partners);
}

bool Timeline::packMain(bool keepOrder, const std::vector<int>& ride) {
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
    syncGroups(was, ride);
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
    frame.curve.clear();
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

Timeline cropToRange(const Timeline& src, double in, double out) {
    Timeline t = src;
    t.rangeIn = t.rangeOut = -1;
    if (out <= in) { t.clips.clear(); t.markers.clear(); return t; }
    constexpr double eps = 1e-6;
    for (size_t i = t.clips.size(); i-- > 0;) {          // from the back: erasing keeps the lower indexes
        const Clip& c = t.clips[i];
        if (std::min(c.end(), out) - std::max(c.start, in) < 1 / t.fps - 1e-9) { t.clips.erase(t.clips.begin() + i); continue; }
        const bool cutLeft = c.start < in - eps, cutRight = c.end() > out + eps;
        if (cutLeft) t.trim(int(i), in, true, eps);
        if (cutRight) t.trim(int(i), out, false, eps);
        Clip& k = t.clips[i];                            // what was cut off must not play again at the new edge
        if (cutLeft) { k.anim.in = Anim::None; k.fadeIn = 0; k.transition = Transition::None; }
        if (cutRight) { k.anim.out = Anim::None; k.fadeOut = 0; }
    }
    for (Clip& c : t.clips) c.start = std::max(0.0, c.start - in);
    for (size_t i = 0; i < t.clips.size(); ++i)
        if (t.clips[i].transition != Transition::None && t.prevAdjacent(int(i)) < 0) t.clips[i].transition = Transition::None;
    std::vector<Marker> m;
    for (const Marker& x : t.markers) if (x.t >= in && x.t <= out) m.emplace_back(x.t - in, x.color);
    t.markers = m;
    return t;
}

int Timeline::addAdjustment(double t, double len) {
    Clip c;
    c.kind = ClipKind::Adjust;
    c.still = true;
    c.out = len;
    c.start = t;
    int from = 1;
    for (const Clip& o : clips) if (o.visual() && o.start < t + len && o.end() > t) from = std::max(from, o.track + 1);
    c.track = freeTrack(TrackKind::Visual, from, t, t + len);
    clips.push_back(c);
    return int(clips.size()) - 1;
}

static int depthOf(const Clip& c) {
    int d = 0;
    if (c.nested) for (const Clip& k : c.nested->clips) d = std::max(d, depthOf(k));
    return c.nested ? d + 1 : 0;
}

int Timeline::makeCompound(std::vector<int> ids) {
    std::sort(ids.begin(), ids.end());
    double t0 = 1e18;
    std::map<std::pair<bool, int>, int> place;       // pictures first, from the lowest track up
    for (int i : ids) {
        if (i < 0 || i >= int(clips.size()) || tracks[clips[i].track].locked || depthOf(clips[i]) >= 20) return -1;
        t0 = std::min(t0, clips[i].start);
        place[{!clips[i].visual(), clips[i].track}] = 0;
    }
    if (place.empty() || place.begin()->first.first) return -1;
    auto inner = std::make_shared<Timeline>();
    inner->width = width; inner->height = height; inner->fps = fps; inner->background = background;
    inner->linkMain = linkMain;
    inner->tracks.clear();
    for (auto& [from, to] : place) {
        to = inner->trackCount();
        inner->tracks.push_back(tracks[from.second]);
    }
    for (int i : ids) {
        Clip c = clips[i];
        c.track = place[{!c.visual(), c.track}];
        c.start -= t0;
        inner->clips.push_back(c);
    }
    Timeline packed = *inner;                         // the magnet stays on only when it would not move anything
    packed.linkMain = false;
    inner->magnetMain = magnetMain && !packed.packMain();
    Clip c;
    c.kind = ClipKind::Compound;
    c.out = c.srcDur = inner->duration();
    c.start = t0;
    c.track = place.begin()->first.second;
    c.nested = std::move(inner);
    for (auto it = ids.rbegin(); it != ids.rend(); ++it) clips.erase(clips.begin() + *it);
    if (!(magnetMain && c.track == 0) && overlaps(c.track, c.start, c.end(), -1)) c.track = freeTrack(TrackKind::Visual, 1, c.start, c.end());
    clips.push_back(c);
    return int(clips.size()) - 1;
}

bool Timeline::breakCompound(int index) {
    if (index < 0 || index >= int(clips.size())) return false;
    const Clip c = clips[index];
    if (c.kind != ClipKind::Compound || !c.nested || c.speed != 1 || !c.curve.empty() || tracks[c.track].locked) return false;
    const Timeline inner = cropToRange(*c.nested, c.in, c.out);
    clips.erase(clips.begin() + index);
    const size_t first = clips.size();
    std::vector<int> to(inner.tracks.size(), -1);
    to[0] = c.track;
    int above = c.track + 1;
    for (int tr = 1; tr < inner.trackCount(); ++tr) {
        const auto fits = [&](int k) {
            if (tracks[k].kind != inner.tracks[tr].kind || tracks[k].locked) return false;
            return std::none_of(inner.clips.begin(), inner.clips.end(), [&](const Clip& q) { return q.track == tr && overlaps(k, q.start + c.start, q.end() + c.start, -1); });
        };
        const bool picture = inner.tracks[tr].kind == TrackKind::Visual;
        for (int k = picture ? above : 0; k < trackCount() && to[tr] < 0; ++k)
            if (fits(k) && std::find(to.begin(), to.end(), k) == to.end()) to[tr] = k;
        if (to[tr] < 0) { to[tr] = trackCount(); tracks.push_back(Track{inner.tracks[tr].kind}); }
        if (picture) above = to[tr] + 1;
    }
    for (Clip q : inner.clips) {
        const Track& from = inner.tracks[q.track];
        q.muted |= from.muted || c.muted;
        q.volume = std::clamp(q.volume * c.volumeAt(q.start + c.start), 0.0, 2.0);
        for (Keyframe& k : q.keys) k.volume = std::clamp(k.volume * c.volumeAt(q.start + c.start + k.t), 0.0, 2.0);
        q.enabled = q.enabled && !from.hidden && c.enabled;
        q.track = to[q.track];
        q.start += c.start;
        clips.push_back(q);
    }
    regroup(first);
    return true;
}

void visitClips(const Timeline& tl, const std::function<void(const Clip&)>& fn, bool onlyEnabled) {
    for (const Clip& c : tl.clips) {
        if (onlyEnabled && !c.enabled) continue;
        fn(c);
        if (c.nested) visitClips(*c.nested, fn, onlyEnabled);
    }
}

void editClips(Timeline& tl, const std::function<void(Clip&)>& fn) {
    for (Clip& c : tl.clips) {
        fn(c);
        if (!c.nested) continue;
        Timeline inner = *c.nested;
        editClips(inner, fn);
        c.nested = std::make_shared<const Timeline>(std::move(inner));
    }
}
