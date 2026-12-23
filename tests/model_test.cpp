#include "../src/model.h"
#include <cmath>
#include <cstdio>

#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main() {
    Timeline tl;
    tl.clips.push_back(Clip::media(ClipKind::Video, "a", 10, 0, 0));   // main 0..10
    tl.clips.push_back(Clip::media(ClipKind::Video, "b", 8, 10, 0));   // main 10..18
    CHECK(tl.duration() == 18);
    CHECK(tl.trackEnd(0) == 18 && tl.trackEnd(1) == 0);
    CHECK(tl.prevAdjacent(1) == 0 && tl.prevAdjacent(0) == -1);

    // split, normal clip
    CHECK(tl.split(0, 4));
    CHECK(tl.clips.size() == 3);
    CHECK(tl.clips[0].out == 4 && tl.clips[2].in == 4 && tl.clips[2].start == 4);
    CHECK(!tl.split(0, 0.02));                         // less than one frame from the edge

    // speed: 2x clip of 10 s source lasts 5 s; split keeps source mapping
    Clip f = Clip::media(ClipKind::Video, "f", 10, 30, 0);
    f.speed = 2;
    tl.clips.push_back(f);
    CHECK(tl.clips[3].length() == 5 && tl.clips[3].srcAt(31) == 2);
    CHECK(tl.split(3, 32));
    CHECK(tl.clips[3].out == 4 && tl.clips[4].in == 4 && tl.clips[4].length() == 3);

    // still (image / freeze frame)
    Clip img = Clip::media(ClipKind::Image, "i.png", 0, 40, 0);
    CHECK(img.still && img.length() == 5 && img.srcAt(43) == 0);
    tl.clips.push_back(img);
    CHECK(tl.split(5, 42));
    CHECK(tl.clips[5].length() == 2 && tl.clips[6].length() == 3 && tl.clips[6].start == 42);

    // stacking: overlay on track 1 covers main; hidden track does not
    tl.clips.push_back(Clip::media(ClipKind::Video, "c", 3, 5, 1));   // 5..8
    int c = int(tl.clips.size()) - 1;
    CHECK(tl.topClipAt(6) == c);
    CHECK(tl.visualStackAt(6).size() == 2 && tl.visualStackAt(6)[0] == 2);
    tl.tracks[1].hidden = true;
    CHECK(tl.topClipAt(6) == 2);
    tl.tracks[1].hidden = false;
    tl.clips.push_back(Clip::media(ClipKind::Audio, "m.mp3", 60, 0, 3));
    CHECK(tl.topClipAt(1) == 0);                       // audio never in the picture

    CHECK(tl.overlaps(0, 3, 5, -1));
    CHECK(!tl.overlaps(0, 18, 19, -1));
    CHECK(!tl.overlaps(0, 0, 4, 0));                   // ignores itself

    // ripple delete pulls later clips on the same track only
    Timeline r;
    r.clips.push_back(Clip::media(ClipKind::Video, "a", 4, 0, 0));
    r.clips.push_back(Clip::media(ClipKind::Video, "b", 4, 4, 0));
    r.clips.push_back(Clip::media(ClipKind::Video, "c", 4, 6, 1));
    r.rippleDelete(0);
    CHECK(r.clips.size() == 2 && r.clips[0].start == 0 && r.clips[1].start == 6);

    {   // linkage: who rides on which Main clip
        Timeline l;
        const auto add = [&](ClipKind k, double s, double len, int track, int group = 0) {
            Clip c = Clip::media(k, "f", len, s, track);
            c.group = group;
            l.clips.push_back(c);
            return int(l.clips.size()) - 1;
        };
        const int a = add(ClipKind::Video, 0, 4, 0), b = add(ClipKind::Video, 4, 4, 0);
        const int over = add(ClipKind::Video, 5, 6, 1), edge = add(ClipKind::Video, 4, 1, 2), after = add(ClipKind::Video, 9, 1, 2);
        const int music = add(ClipKind::Audio, 0, 8, 3), hit = add(ClipKind::Audio, 6, 1, 4);
        const int g1 = add(ClipKind::Video, 5, 1, 2, 7), g2 = add(ClipKind::Audio, 9, 1, 3, 7);
        std::vector<int> r2 = l.riders(l.starts());
        CHECK(r2 == (std::vector<int>{-1, -1, b, b, -1, -1, b, b, b}));      // a long sound under both clips stays, a group goes together
        (void)a; (void)over; (void)edge; (void)after; (void)music; (void)hit;
        l.clips[a].out = 1;                                                 // 3 s shorter: b and what is on it close up
        CHECK(l.packMain(true));
        CHECK(l.clips[b].start == 1 && l.clips[over].start == 2 && l.clips[edge].start == 1 && l.clips[after].start == 9);
        CHECK(l.clips[music].start == 0 && l.clips[hit].start == 3 && l.clips[g1].start == 2 && l.clips[g2].start == 6);
        l.linkMain = false;
        r2 = l.riders(l.starts());
        CHECK(std::all_of(r2.begin(), r2.end(), [](int i) { return i == -1; }));
        // new clips pair among themselves: clip 3 is new and starts over both Main clips
        Timeline n;
        n.clips = {Clip::media(ClipKind::Video, "a", 4, 0, 0), Clip::media(ClipKind::Video, "t", 1, 1, 1),
                   Clip::media(ClipKind::Video, "p", 4, 0.5, 0), Clip::media(ClipKind::Video, "q", 1, 1.5, 2)};
        CHECK(n.riders(n.starts(), 2) == (std::vector<int>{-1, 0, -1, 2}));
    }
    {   // paste attributes
        Clip v = Clip::media(ClipKind::Video, "a", 4, 3, 0), t, s = Clip::media(ClipKind::Audio, "s", 1, 0, 3);
        t.kind = ClipKind::Text; t.still = true; t.out = 3;
        CHECK(sharedAttributes(v, v) == (AttrTransform | AttrBlend | AttrAnimation | AttrColour | AttrEffects | AttrMask | AttrBackground | AttrAudio));
        CHECK(sharedAttributes(v, t) == (AttrTransform | AttrBlend | AttrAnimation) && sharedAttributes(v, s) == AttrAudio && !sharedAttributes(t, s));
        v.tf.x = 0.3; v.tf.cropL = 0.2; v.color.contrast = 1.5; v.fx.blur = 0.4; v.volume = 0.5; v.fadeIn = 2; v.blend = Blend::Screen; v.muted = true;
        Clip w = Clip::media(ClipKind::Video, "b", 6, 10, 0);
        pasteAttributes(w, v, AttrColour);
        CHECK(w.color.contrast == 1.5 && w.tf.x == 0 && w.volume == 1 && w.fx.blur == 0 && w.blend == Blend::Normal);
        CHECK(w.path == "b" && w.start == 10 && w.out == 6);
        pasteAttributes(w, v, ~0);
        CHECK(w.tf.x == 0.3 && w.fx.blur == 0.4 && w.volume == 0.5 && w.fadeIn == 2 && w.blend == Blend::Screen && !w.muted);
        pasteAttributes(s, v, ~0);
        CHECK(s.volume == 0.5 && s.fadeIn == 1 && s.tf.x == 0);             // the fade fits the shorter clip
        pasteAttributes(t, v, ~0);
        CHECK(t.tf.x == 0.3 && t.tf.cropL == 0 && t.color.contrast == 1);
        // keyframes: position from one clip, volume from the other
        Keyframe k; k.t = 0; k.tf.x = 0; k.volume = 0.2; v.keys = {k}; k.t = 2; k.tf.x = 1; k.volume = 0.8; v.keys.push_back(k);
        Clip u = Clip::media(ClipKind::Video, "c", 6, 20, 0);
        u.volume = 1.5;
        pasteAttributes(u, v, AttrTransform);
        CHECK(u.keys.size() == 2 && u.tfAt(22).x == 1 && u.volumeAt(20) == 1.5 && u.volumeAt(22) == 1.5);
        Clip m = u;
        m.keys.clear(); m.tf.x = 0.7;
        k.t = 1; k.volume = 0.1; k.tf.x = 0.7; m.keys = {k};
        pasteAttributes(m, v, AttrTransform);
        CHECK(m.keys.size() == 3 && m.keys[1].t == 1 && m.volumeAt(20) == 0.1 && m.tfAt(20).x == 0 && m.tfAt(22).x == 1);
        v.keys.clear();
        pasteAttributes(m, v, AttrTransform | AttrAudio);
        CHECK(m.keys.empty() && m.tf.x == 0.3 && m.volume == 0.5);
    }

    {   // speed curves: length = integral of 1 / speed, the source time never jumps, cuts and trims keep the picture
        for (const SpeedPreset& p : speedPresets()) for (int rev = 0; rev < 2; ++rev) for (double sp : {1.0, 2.0}) {
            Timeline t;
            Clip c = Clip::media(ClipKind::Video, "a", 20, 3, 1);
            c.in = 2; c.out = 14; c.reversed = rev; c.speed = sp;
            for (const SpeedPoint& q : p.points) c.curve.push_back({c.in + q.s * 12, q.v});
            const auto v = [&](double s) {
                double x = 1;
                for (size_t i = 0; i + 1 < c.curve.size(); ++i)
                    if (s >= c.curve[i].s && s <= c.curve[i + 1].s) x = c.curve[i].v + (c.curve[i + 1].v - c.curve[i].v) * (s - c.curve[i].s) / (c.curve[i + 1].s - c.curve[i].s);
                return x * sp;
            };
            double len = 0;
            for (int i = 0; i < 60000; ++i) len += 12.0 / 60000 / v(2 + (i + 0.5) * 12 / 60000);
            CHECK(std::abs(c.length() - len) < 1e-4);
            CHECK(std::abs(c.origAt(c.start) - (rev ? 14 : 2)) < 1e-9 && std::abs(c.origAt(c.end()) - (rev ? 2 : 14)) < 1e-6);
            for (double x = 0.05; x < c.length() - 0.05; x += 0.1) {
                const double now = c.origAt(c.start + x), next = c.origAt(c.start + x + 1e-5);
                CHECK(std::abs(std::abs(next - now) / 1e-5 - c.speedAt(c.start + x)) < 0.01 && (next > now) == !rev);
                CHECK(std::abs(c.speedAt(c.start + x) - v(now)) < 1e-6);
            }
            t.clips = {c};
            const double cut = c.start + c.length() * 0.37;
            CHECK(t.split(0, cut) && std::abs(t.clips[0].end() - cut) < 1e-9 && std::abs(t.clips[1].end() - c.end()) < 1e-9);
            for (const Clip& k : t.clips) for (double x = k.start + 0.01; x < k.end(); x += 0.2) CHECK(std::abs(k.origAt(x) - c.origAt(x)) < 1e-6);
            Clip m = c;
            m.moveEdge(c.start + 0.5, true);
            CHECK(std::abs(m.start - c.start - 0.5) < 1e-9 && std::abs(m.end() - c.end()) < 1e-6 && std::abs(m.origAt(cut) - c.origAt(cut)) < 1e-6);
            m.moveEdge(c.end() - 0.3, false);
            CHECK(std::abs(m.end() - c.end() + 0.3) < 1e-6 && std::abs(m.origAt(cut) - c.origAt(cut)) < 1e-6);
            m.moveEdge(1e6, false); m.moveEdge(-1e6, true);
            CHECK(m.in > -1e-9 && m.out < 20 + 1e-6 && m.start >= 0);
        }
    }
    {   // compound clips: made and undone again, everything is where it was
        Timeline t;
        t.clips = {Clip::media(ClipKind::Video, "a", 4, 0, 0), Clip::media(ClipKind::Video, "b", 4, 4, 0), Clip::media(ClipKind::Video, "c", 4, 8, 0),
                   Clip::media(ClipKind::Video, "o", 2, 5, 2), Clip::media(ClipKind::Audio, "s", 3, 4.5, 4)};
        t.clips[3].group = t.clips[4].group = 3;
        CHECK(t.makeCompound({4}) < 0 && t.makeCompound({}) < 0 && t.makeCompound({9}) < 0 && t.clips.size() == 5);
        const int i = t.makeCompound({4, 1, 3});
        CHECK(i == 2 && t.clips.size() == 3 && t.clips[i].nested && t.clips[i].start == 4 && t.clips[i].length() == 4 && t.clips[i].track == 0);
        const Timeline& in = *t.clips[i].nested;
        CHECK(in.trackCount() == 3 && in.clips.size() == 3 && in.clips[0].start == 0 && in.clips[1].start == 1 && in.clips[2].start == 0.5);
        CHECK(in.clips[1].track == 1 && in.clips[2].track == 2 && in.tracks[2].kind == TrackKind::Audio && in.magnetMain);
        int seen = 0;
        visitClips(t, [&](const Clip&) { ++seen; });
        CHECK(seen == 6);
        Timeline copy = t;
        editClips(copy, [](Clip& c) { if (c.path == "o") c.path = "new"; });
        CHECK(copy.clips[i].nested->clips[1].path == "new" && t.clips[i].nested->clips[1].path == "o");
        Timeline part = t;                                  // trimmed: only what was left comes out
        part.clips[i].in = 1; part.clips[i].start = 5;
        CHECK(part.breakCompound(i) && part.clips[2].start == 5 && part.clips[2].in == 1 && part.clips[2].length() == 3);
        copy.clips[i].speed = 2;
        CHECK(!copy.breakCompound(i) && copy.clips.size() == 3);
        CHECK(t.breakCompound(i) && t.clips.size() == 5 && t.clips[2].path == "b" && t.clips[2].start == 4 && t.clips[2].track == 0);
        CHECK(t.clips[3].start == 5 && t.clips[3].track > 0 && t.clips[4].start == 4.5 && t.clips[3].group && t.clips[3].group == t.clips[4].group);
    }
    {   // an adjustment layer goes above what lies in its time
        Timeline t;
        t.clips = {Clip::media(ClipKind::Video, "a", 4, 0, 0), Clip::media(ClipKind::Video, "b", 4, 0, 1)};
        const int a = t.addAdjustment(1);
        CHECK(t.clips[a].track == 2 && t.clips[a].length() == 5 && t.clips[t.addAdjustment(20)].track == 1);
        CHECK(sharedAttributes(t.clips[a], t.clips[0]) == (AttrColour | AttrEffects | AttrMask));
    }

    // freeze frame: split at 4, 2 s still of source frame 4, later clips on that track move right, other tracks not
    Timeline z;
    z.linkMain = false;
    z.clips.push_back(Clip::media(ClipKind::Video, "a", 10, 0, 0));
    z.clips.push_back(Clip::media(ClipKind::Video, "b", 5, 10, 0));
    z.clips.push_back(Clip::media(ClipKind::Video, "o", 5, 12, 1));
    CHECK(z.freezeFrame(0, 4));
    CHECK(z.clips.size() == 5);
    CHECK(z.clips[0].end() == 4 && z.clips[3].start == 6 && z.clips[3].in == 4 && z.clips[1].start == 12);
    CHECK(z.clips[2].start == 12);
    const Clip& fz = z.clips[4];
    CHECK(fz.still && fz.in == 4 && fz.length() == 2 && fz.start == 4 && fz.track == 0 && fz.path == "a" && fz.muted);
    CHECK(z.duration() == 17);
    Timeline sp;                                       // 2x clip: frame at timeline 1 is source 2
    Clip fast = Clip::media(ClipKind::Video, "f", 10, 0, 0);
    fast.speed = 2;
    sp.clips.push_back(fast);
    CHECK(sp.freezeFrame(0, 1, 3) && sp.clips.back().in == 2 && sp.clips.back().length() == 3);
    CHECK(!sp.freezeFrame(0, 0.02) && sp.clips.size() == 3);   // too close to the edge, nothing changed
    sp.tracks[0].locked = true;
    CHECK(!sp.freezeFrame(0, 0.5) && sp.clips.size() == 3);

    // detach audio
    Timeline d;
    Clip v = Clip::media(ClipKind::Video, "v", 8, 3, 0);
    v.in = 1; v.speed = 2; v.volume = 0.5; v.fadeIn = 0.3; v.fadeOut = 0.4;
    d.clips.push_back(v);
    int ai = d.detachAudio(0);
    CHECK(ai == 1 && d.clips[0].muted && !d.clips[1].muted && d.clips[0].group == 0 && d.clips[1].group == 0);
    const Clip& au = d.clips[ai];
    CHECK(au.kind == ClipKind::Audio && au.track == 3 && au.path == "v" && au.in == 1 && au.out == 8);
    CHECK(au.start == 3 && au.speed == 2 && au.volume == 0.5 && au.fadeIn == 0.3 && au.fadeOut == 0.4);
    d.clips.push_back(v);                              // same range on an overlay: audio track 3 is taken
    d.clips.back().track = 1;
    CHECK(d.detachAudio(2) == 3 && d.clips[3].track == 4);
    d.clips.push_back(v);
    d.clips.back().track = 2;
    CHECK(d.detachAudio(4) == 5 && d.clips[5].track == 5 && d.trackCount() == 6 && d.tracks[5].kind == TrackKind::Audio);
    d.tracks[0].locked = true;
    CHECK(d.detachAudio(0) == -1 && d.clips.size() == 6);

    // add text: first free visual track above Main, a new track when all are busy, locked tracks skipped
    Timeline x;
    x.clips.push_back(Clip::media(ClipKind::Video, "a", 20, 0, 0));
    int ti = x.addText(2);
    CHECK(ti == 1 && x.clips[ti].track == 1 && x.clips[ti].kind == ClipKind::Text && x.clips[ti].length() == 3);
    CHECK(x.clips[ti].text == "Your text" && x.clips[ti].start == 2);
    CHECK(x.clips[x.addText(4)].track == 2);           // 4..7 overlaps 2..5 on track 1
    CHECK(x.clips[x.addText(4)].track == 5 && x.tracks[5].kind == TrackKind::Visual && x.trackCount() == 6);
    x.tracks[1].locked = true;
    CHECK(x.clips[x.addText(10)].track == 2);

    // packMain: Main clips back to back from 0, other tracks untouched
    Timeline m;
    m.linkMain = false;
    for (int i = 0; i < 3; ++i) m.clips.push_back(Clip::media(ClipKind::Video, "m", 4, i * 4, 0));   // 0..4, 4..8, 8..12
    m.clips.push_back(Clip::media(ClipKind::Video, "o", 2, 5, 1));
    CHECK(!m.packMain());
    m.clips.erase(m.clips.begin() + 1);                // delete: the gap closes
    CHECK(m.packMain() && m.clips[0].start == 0 && m.clips[1].start == 4 && m.clips[2].start == 5);
    m.clips[0].out = 3;                                // trim right: the next clip follows
    CHECK(m.packMain() && m.clips[1].start == 3 && m.clips[2].start == 5);
    m.clips[1].in = 1; m.clips[1].start = 4;           // trim left leaves a gap at 3..4
    CHECK(m.packMain() && m.clips[1].start == 3 && m.clips[1].length() == 3);
    m.clips[0].start = 9;                              // moved past the other clip's middle: reordered
    CHECK(m.packMain() && m.clips[1].start == 0 && m.clips[0].start == 3 && m.clips[0].start + m.clips[0].length() == 6);
    m.clips[0].start = 0.5;                            // centre 2.0 is behind the other clip's 1.5: keeps its place
    CHECK(m.packMain() && m.clips[0].start == 3 && m.clips[1].start == 0);
    m.clips[0].start = -1;                             // centre 0.5: now in front
    CHECK(m.packMain() && m.clips[0].start == 0 && m.clips[1].start == 3);
    CHECK(m.clips[2].track == 1 && m.clips[2].start == 5);   // overlay clip unchanged

    // keyframes
    {
        const auto kf = [](double t, double x, double vol, bool smooth) {
            Keyframe k; k.t = t; k.tf.x = x; k.tf.rotation = 90 * x; k.tf.scale = 1 + x; k.volume = vol;
            if (!smooth) { k.ease1 = kKeyEases[0].ease1; k.ease2 = kKeyEases[0].ease2; }
            return k;
        };
        const auto eq = [](double a, double b) { return std::abs(a - b) < 1e-9; };
        Clip c = Clip::media(ClipKind::Video, "k", 10, 5, 0);           // 5..15
        c.tf.x = 0.7; c.volume = 0.4;
        CHECK(c.tfAt(7).x == 0.7 && c.volumeAt(7) == 0.4);              // no keys: the plain values
        c.keys = {kf(0, 0, 1, true), kf(2, 1, 0, false), kf(4, 0, 1, false)};
        CHECK(c.tfAt(3).x == 0 && c.volumeAt(3) == 1);                  // before the clip: holds the first
        CHECK(eq(c.tfAt(5.5).x, 0.15625));  // smooth: smoothstep(0.25)
        CHECK(eq(c.tfAt(6).x, 0.5) && eq(c.tfAt(6).rotation, 45) && eq(c.tfAt(6).scale, 1.5) && eq(c.volumeAt(6), 0.5));
        CHECK(eq(c.tfAt(7).x, 1) && eq(c.volumeAt(7), 0));          // on a key
        CHECK(eq(c.tfAt(8).x, 0.5) && eq(c.tfAt(7.5).x, 0.75));     // linear segment (earlier key is not smooth)
        CHECK(c.tfAt(100).x == 0 && c.volumeAt(100) == 1);              // after the last: holds
        c.speed = 2;                                                    // keys are timeline seconds: speed does not move them
        CHECK(eq(c.tfAt(6).x, 0.5));
        c.speed = 1;

        // split: both halves look the same as the whole (linear segments exactly, smooth at the keys and the cut)
        Timeline s;
        Clip w = Clip::media(ClipKind::Video, "w", 10, 2, 0);          // 2..12
        w.keys = {kf(0, 0, 1, false), kf(4, 1, 0, false), kf(8, 0.5, 0.5, true)};
        s.clips = {w};
        CHECK(s.split(0, 5));                                           // cut at 3 s into the clip, inside the first segment
        const Clip &a = s.clips[0], &b = s.clips[1];
        CHECK(a.keys.size() == 2 && eq(a.keys[1].t, 3) && eq(a.keys[1].tf.x, 0.75) && eq(a.keys[1].volume, 0.25));
        CHECK(b.keys.size() == 3 && b.keys[0].t == 0 && eq(b.keys[0].tf.x, 0.75) && eq(b.keys[0].ease1, kKeyEases[0].ease1) && eq(b.keys[0].ease2, kKeyEases[0].ease2));
        CHECK(eq(b.keys[1].t, 1) && eq(b.keys[2].t, 5));
        for (double t : {2.0, 3.5, 4.9}) CHECK(eq(a.tfAt(t).x, w.tfAt(t).x) && eq(a.volumeAt(t), w.volumeAt(t)));
        for (double t : {5.0, 6.0, 6.5, 9.0, 11.0}) CHECK(eq(b.tfAt(t).x, w.tfAt(t).x) && eq(b.volumeAt(t), w.volumeAt(t)));
        s.clips = {w};
        CHECK(s.split(0, 6));                                           // cut exactly on the key at 4 s: no duplicate
        CHECK(s.clips[0].keys.size() == 2 && eq(s.clips[0].keys[1].t, 4) && s.clips[1].keys.size() == 2 && s.clips[1].keys[0].t == 0);
        CHECK(eq(s.clips[1].keys[0].tf.x, 1));
        s.clips = {w};
        CHECK(s.split(0, 11.5));                                        // cut after the last key: the second half holds its value
        CHECK(s.clips[1].keys.size() == 1 && eq(s.clips[1].keys[0].tf.x, 0.5) && eq(s.clips[1].tfAt(12).x, 0.5));
        s.clips = {w};
        s.clips[0].speed = 2;                                           // 5 s long: cut at 3 s of timeline, 6 s of source
        CHECK(s.split(0, 5) && eq(s.clips[0].keys.back().t, 3) && eq(s.clips[1].tfAt(5).x, w.tfAt(5).x));
        // every curve (presets and custom ones, also overshooting): the halves show exactly what the whole showed
        for (const auto& [e1, e2] : std::vector<std::pair<double, double>>{{kKeyEases[0].ease1, kKeyEases[0].ease2}, {kKeyEases[1].ease1, kKeyEases[1].ease2},
                                                                           {kKeyEases[2].ease1, kKeyEases[2].ease2}, {kKeyEases[3].ease1, kKeyEases[3].ease2},
                                                                           {0.8, 0.1}, {-0.4, 1.3}, {1.0, 0.0}, {0.2, 2.5}}) {
            for (double cut : {0.1, 0.5, 2.0, 3.0, 5.5, 7.9}) {
                Clip q = Clip::media(ClipKind::Video, "q", 10, 0, 0);
                q.keys = {kf(0, 0, 1, true), kf(8, 1, 0, true), kf(10, 0.5, 0.5, true)};
                q.keys[0].ease1 = e1; q.keys[0].ease2 = e2;
                Timeline t2;
                t2.clips = {q};
                CHECK(t2.split(0, cut));
                for (double u = 0; u <= 10; u += 0.25) {
                    const Clip& h = u < cut ? t2.clips[0] : t2.clips[1];
                    CHECK(eq(h.tfAt(u).x, q.tfAt(u).x) && eq(h.tfAt(u).scale, q.tfAt(u).scale) && eq(h.volumeAt(u), q.volumeAt(u)));
                }
                if (e1 >= 0 && e1 <= e2 && e2 <= 1)   // rising curves stay inside the range a project file accepts
                    for (const Clip& h : t2.clips) for (const Keyframe& k : h.keys) CHECK(std::isfinite(k.ease1) && std::isfinite(k.ease2));
            }
        }
        // the presets: linear is a straight line, ease in starts slow and ends at linear speed, ease out is its mirror
        {
            const auto at = [&](int preset, double w) {
                Clip z = Clip::media(ClipKind::Video, "z", 10, 0, 0);
                z.keys = {kf(0, 0, 1, true), kf(10, 1, 1, true)};
                z.keys[0].ease1 = kKeyEases[preset].ease1; z.keys[0].ease2 = kKeyEases[preset].ease2;
                return z.tfAt(w * 10).x;
            };
            CHECK(eq(at(0, 0.3), 0.3) && eq(at(3, 0.5), 0.5) && eq(at(3, 0.25), 0.15625));
            CHECK(eq(at(1, 0.1), 0.019) && eq(at(1, 0.5), 0.375));   // ease in: 2w^2 - w^3
            for (double w : {0.1, 0.35, 0.7}) CHECK(eq(at(1, w) + at(2, 1 - w), 1));
        }
        Clip n = Clip::media(ClipKind::Video, "n", 10, 0, 0);           // no keys stay no keys
        s.clips = {n};
        CHECK(s.split(0, 4) && s.clips[0].keys.empty() && s.clips[1].keys.empty());
    }

    // clip animations: a 4 s clip at 2..6, in / out 0.5 s; e = 1 - (1 - p)^3, p = 0.5 gives 0.875
    {
        const auto eq = [](double a, double b) { return std::abs(a - b) < 1e-9; };
        const auto mk = [](Anim in, Anim out, double len = 4, ClipKind k = ClipKind::Video) {
            Clip c = Clip::media(k, "m", len, 2, 0);
            c.anim.in = in; c.anim.out = out;
            return c;
        };
        double rv = 0;
        const Transform id;
        Clip c = mk(Anim::Fade, Anim::Fade);
        CHECK(eq(animate(c, id, 2, &rv).opacity, 0) && rv == 1);
        CHECK(eq(animate(c, id, 2.25, nullptr).opacity, 0.875) && eq(animate(c, id, 2.5, &rv).opacity, 1));
        CHECK(eq(animate(c, id, 4, &rv).opacity, 1) && eq(animate(c, id, 5.75, &rv).opacity, 0.875) && eq(animate(c, id, 6, &rv).opacity, 0));
        CHECK(eq(animate(c, {0, 0, 1, 0, 0.5}, 2.25, &rv).opacity, 0.4375));        // on top of the base value
        CHECK(activeAnim(c, 4) == Anim::None && activeAnim(c, 2.1) == Anim::Fade);
        c.anim = ClipAnim{};
        CHECK(eq(animate(c, id, 2, &rv).opacity, 1));                               // no animation: unchanged
        struct Slide { Anim a; double x, y; };
        for (Slide s : {Slide{Anim::SlideLeft, -1, 0}, {Anim::SlideRight, 1, 0}, {Anim::SlideUp, 0, -1}, {Anim::SlideDown, 0, 1}}) {
            c = mk(s.a, Anim::None);
            Transform t = animate(c, id, 2, &rv);
            CHECK(eq(t.x, s.x) && eq(t.y, s.y));
            t = animate(c, id, 2.25, &rv);
            CHECK(eq(t.x, s.x * 0.125) && eq(t.y, s.y * 0.125));
            t = animate(c, id, 2.5, &rv);
            CHECK(eq(t.x, 0) && eq(t.y, 0));
            c.anim = {Anim::None, 0.5, s.a, 0.5};                                    // out: leaves to that same side
            t = animate(c, id, 6, &rv);
            CHECK(eq(t.x, s.x) && eq(t.y, s.y) && eq(animate(c, id, 5.5, &rv).x, 0));
        }
        c = mk(Anim::Zoom, Anim::None);
        Transform t = animate(c, id, 2, &rv);
        CHECK(eq(t.scale, 0.6) && eq(t.opacity, 0) && eq(animate(c, id, 2.5, &rv).scale, 1));
        c = mk(Anim::Spin, Anim::None);
        t = animate(c, id, 2, &rv);
        CHECK(eq(t.rotation, -90) && eq(t.opacity, 0) && eq(animate(c, id, 2.5, &rv).rotation, 0));
        c = mk(Anim::Pop, Anim::None);
        double top = 0;
        for (double s = 2; s <= 2.5; s += 0.005) top = std::max(top, animate(c, id, s, &rv).scale);
        CHECK(eq(animate(c, id, 2, &rv).scale, 0.85) && eq(animate(c, id, 2.5, &rv).scale, 1) && top > 1.03 && top <= 1.04 + 1e-9);
        c = mk(Anim::Wipe, Anim::Wipe);
        animate(c, id, 2, &rv); CHECK(rv == 0);
        animate(c, id, 2.25, &rv); CHECK(eq(rv, 0.875));
        animate(c, id, 3, &rv); CHECK(rv == 1);
        animate(c, id, 5.75, &rv); CHECK(eq(rv, 0.875));
        c = mk(Anim::Typewriter, Anim::None, 3, ClipKind::Text);
        animate(c, id, 2.25, &rv); CHECK(eq(rv, 0.875) && activeAnim(c, 2.25) == Anim::Typewriter);
        c.kind = ClipKind::Image;                                                   // text only
        animate(c, id, 2.25, &rv); CHECK(rv == 1 && activeAnim(c, 2.25) == Anim::None);

        // in + out longer than the clip: both scaled down together
        c = mk(Anim::Fade, Anim::Fade, 1);                                          // 2..3, 0.5 + 0.5 fits exactly
        c.anim.inDur = c.anim.outDur = 0.8;                                         // 1.6 s asked for 1 s: 0.5 each
        double ai, ao;
        animSpans(c, &ai, &ao);
        CHECK(eq(ai, 0.5) && eq(ao, 0.5));
        CHECK(eq(animate(c, id, 2.25, &rv).opacity, 0.875) && eq(animate(c, id, 2.5, &rv).opacity, 1) && eq(animate(c, id, 3, &rv).opacity, 0));
        c.anim.out = Anim::None;                                                    // only `in` counts: not scaled
        animSpans(c, &ai, &ao);
        CHECK(eq(ai, 0.8) && ao == 0);

        // split: the first half keeps `in`, the second keeps `out`
        Timeline s;
        s.clips = {mk(Anim::Fade, Anim::Zoom)};
        CHECK(s.split(0, 4));
        CHECK(s.clips[0].anim.in == Anim::Fade && s.clips[0].anim.out == Anim::None);
        CHECK(s.clips[1].anim.in == Anim::None && s.clips[1].anim.out == Anim::Zoom);
        CHECK(eq(animate(s.clips[1], id, 4, &rv).opacity, 1) && eq(animate(s.clips[0], id, 3.99, &rv).opacity, 1));   // nothing replays at the cut
    }

    {   // a disabled clip is not in the picture but keeps its place
        Timeline t;
        t.clips = {Clip::media(ClipKind::Video, "a", 4, 0, 0), Clip::media(ClipKind::Video, "b", 4, 0, 1)};
        t.clips[1].enabled = false;
        CHECK(t.visualStackAt(1) == std::vector<int>{0} && t.topClipAt(1) == 0);
        CHECK(t.clipAt(1, 1) == 1 && t.overlaps(1, 1, 2, -1));
        t.clips[0].enabled = false;
        CHECK(t.topClipAt(1) == -1 && t.duration() == 4);
        CHECK(t.split(0, 2) && !t.clips[2].enabled);
    }
    // groups: two linked pairs, video on Main and its audio on track 3
    const auto pairs = [] {
        Timeline t;
        t.clips = {Clip::media(ClipKind::Video, "a", 4, 0, 0), Clip::media(ClipKind::Audio, "a", 4, 0, 3),
                   Clip::media(ClipKind::Video, "b", 4, 4, 0), Clip::media(ClipKind::Audio, "b", 4, 4, 3)};
        t.clips[0].group = t.clips[1].group = 1;
        t.clips[2].group = t.clips[3].group = 2;
        return t;
    };
    {   // split: the right halves and the members behind the cut form a new group
        Timeline t = pairs();
        t.clips.push_back(Clip::media(ClipKind::Image, "later", 0, 10, 1));
        t.clips[4].group = 1;
        CHECK(t.splitLinked(1, 1.5) && t.clips.size() == 7);
        CHECK(t.clips[0].group == 1 && t.clips[1].group == 1 && t.clips[0].length() == 1.5 && t.clips[1].length() == 1.5);
        CHECK(t.clips[5].group == 3 && t.clips[6].group == 3 && t.clips[4].group == 3 && t.clips[5].start == 1.5 && t.clips[6].start == 1.5);
        CHECK(t.clips[2].group == 2 && t.clips[2].length() == 4);
        CHECK(!t.splitLinked(0, 0.01) && t.clips.size() == 7);
        t = pairs();                                   // a locked partner is not cut and keeps its group
        t.tracks[3].locked = true;
        CHECK(t.splitLinked(0, 1) && t.clips.size() == 5 && t.clips[1].length() == 4 && t.clips[1].group == 1 && t.clips[4].group == 3);
    }
    {   // copies get their own groups
        Timeline t = pairs();
        for (int i = 0; i < 4; ++i) t.clips.push_back(t.clips[i]);
        t.clips.push_back(Clip::media(ClipKind::Video, "x", 1, 20, 0));
        t.regroup(4);
        CHECK(t.clips[4].group == 3 && t.clips[5].group == 3 && t.clips[6].group == 4 && t.clips[7].group == 4);
        CHECK(t.clips[0].group == 1 && t.clips[2].group == 2 && t.clips[8].group == 0);
    }
    {   // packing Main takes the partners along
        Timeline t = pairs();
        t.clips.erase(t.clips.begin(), t.clips.begin() + 2);
        CHECK(t.packMain() && t.clips[0].start == 0 && t.clips[1].start == 0);
        t = pairs();
        t.tracks[3].locked = true;                     // a locked partner stays
        t.clips.erase(t.clips.begin());
        CHECK(t.packMain() && t.clips[1].start == 0 && t.clips[2].start == 4);
        t = pairs();                                   // the partner starts 1 s before its video: that second is cut off at 0
        t.clips.erase(t.clips.begin(), t.clips.begin() + 2);
        t.clips[1].start = 3;
        CHECK(t.packMain() && t.clips[1].start == 0 && t.clips[1].in == 1 && t.clips[1].out == 4 && t.clips.size() == 2);
        t = pairs();                                   // a partner that would end before 0 stops there
        t.clips.erase(t.clips.begin(), t.clips.begin() + 2);
        t.clips[1].start = 0; t.clips[1].out = 2;
        CHECK(t.packMain() && t.clips[1].start == 0 && t.clips[1].length() == 2);
        t = pairs();                                   // its slot is taken by an ungrouped clip: next audio track
        t.clips[1].group = 0;
        t.clips.erase(t.clips.begin());
        CHECK(t.packMain() && t.clips[0].start == 0 && t.clips[0].track == 3 && t.clips[2].start == 0 && t.clips[2].track == 4);
        t = pairs();                                   // both on Main: each keeps its packed place
        t.clips[2].group = 1;
        t.clips[0].out = 3;
        CHECK(t.packMain() && t.clips[2].start == 3 && t.clips[1].start == 0);
    }
    {   // freeze frame: linked sound pauses with the picture, and the later pair follows
        Timeline t = pairs();
        CHECK(t.freezeFrame(0, 1) && t.clips.size() == 7);
        CHECK(t.clips[1].end() == 1 && t.clips[2].start == 6 && t.clips[3].start == 6);
        CHECK(t.clips[4].start == 3 && t.clips[5].start == 3 && t.clips[5].kind == ClipKind::Audio && t.clips[4].group == t.clips[5].group);
    }

    {   // two pairs in ONE group: each sound follows its own video
        Timeline t = pairs();
        t.clips[2].group = t.clips[3].group = 1;
        t.clips[0].out = t.clips[1].out = 2;
        CHECK(t.packMain() && t.clips[1].start == 0 && t.clips[2].start == 2 && t.clips[3].start == 2 && t.clips[3].track == 3);
        t = pairs();                                   // the same file twice: matched by source time and place
        for (Clip& c : t.clips) { c.path = "a"; c.group = 1; }
        t.clips[2].in = t.clips[3].in = 1; t.clips[2].out = t.clips[3].out = 5; t.clips[2].srcDur = t.clips[3].srcDur = 5;
        t.clips[0].out = t.clips[1].out = 2;
        CHECK(t.packMain() && t.clips[2].start == 2 && t.clips[3].start == 2 && t.clips[1].start == 0);
    }
    {   // a freeze frame of a grouped upper clip pushes that clip, the Main clip stays
        Timeline t;
        t.clips = {Clip::media(ClipKind::Video, "a", 5, 0, 0), Clip::media(ClipKind::Video, "b", 5, 0, 1)};
        t.clips[0].group = t.clips[1].group = 1;
        CHECK(t.freezeFrame(1, 2));
        for (size_t i = 0; i < t.clips.size(); ++i) CHECK(!t.overlaps(t.clips[i].track, t.clips[i].start, t.clips[i].end(), int(i)));
        CHECK(t.trackEnd(0) == 5 && t.trackEnd(1) == 7);
    }
    {   // a locked Main track is not packed; keepOrder ignores how long the clips are
        Timeline t;
        t.clips = {Clip::media(ClipKind::Video, "a", 9, 0, 0), Clip::media(ClipKind::Video, "b", 1, 3, 0)};
        t.tracks[0].locked = true;
        CHECK(!t.packMain() && t.clips[1].start == 3);
        t.tracks[0].locked = false;
        CHECK(t.packMain(true) && t.clips[0].start == 0 && t.clips[1].start == 9);
        Clip tiny = Clip::media(ClipKind::Video, "v", 6, 0, 0);
        tiny.in = 5.96;
        tiny.moveEdge(0.05, false);
        CHECK(tiny.out <= 6);
    }
    {   // moving an edge: the other edge stays and the picture keeps its time, at any speed
        const auto eq = [](double a, double b) { return std::abs(a - b) < 1e-6; };
        for (const double speed : {1.0, 2.0, 0.5}) for (const bool rev : {false, true}) {
            Clip o = Clip::media(ClipKind::Video, "v", 20, 10, 0);
            o.in = 6; o.out = 14; o.speed = speed; o.reversed = rev;
            const double end = o.end();
            for (const double t : {9.0, 11.0}) {
                Clip c = o;
                c.moveEdge(t, true);
                CHECK(eq(c.start, t) && eq(c.end(), end) && eq(c.origAt(11.5), o.origAt(11.5)));
            }
            for (const double d : {-1.0, 1.0}) {
                Clip c = o;
                c.moveEdge(end + d, false);
                CHECK(eq(c.start, 10) && eq(c.end(), end + d) && eq(c.origAt(11.5), o.origAt(11.5)));
            }
            Clip c = o;                                // the source ends, and 0.1 s stays
            c.moveEdge(-100, true); c.moveEdge(1000, false);
            CHECK(c.start >= 0 && c.in >= -1e-9 && c.out <= 20 + 1e-9 && eq(rev ? c.in : c.out, rev ? 0 : 20));
            c = o; c.moveEdge(1000, true);
            CHECK(eq(c.length(), 0.1) && eq(c.end(), end));
            c = o; c.moveEdge(-5, false);
            CHECK(eq(c.length(), 0.1) && eq(c.start, 10));
        }
        Clip img = Clip::media(ClipKind::Image, "i", 0, 10, 0);   // no source limit, but nothing before 0
        img.moveEdge(60, false);
        CHECK(eq(img.end(), 60) && img.in == 0);
        img.moveEdge(-3, true);
        CHECK(img.start == 0 && eq(img.end(), 60));
        Clip fr = Clip::media(ClipKind::Video, "v", 20, 10, 0);   // a freeze frame keeps its picture
        fr.still = true; fr.in = 5; fr.out = 7;
        fr.moveEdge(9, true);
        CHECK(fr.in == 5 && eq(fr.length(), 3) && eq(fr.end(), 12));
        Clip k = Clip::media(ClipKind::Video, "v", 20, 10, 0);    // keyframes stay on the picture
        k.in = 5; k.out = 15;
        for (const double t : {2.0, 6.0}) { Keyframe kf; kf.t = t; kf.tf.x = t / 10; k.keys.push_back(kf); }
        for (const double t : {8.0, 11.0, 14.0, 17.0}) {
            Clip c = k;
            c.moveEdge(t, true);
            CHECK(c.keys.front().t >= 0);
            for (const double at : {17.5, 18.5}) CHECK(eq(c.tfAt(at).x, k.tfAt(at).x));
            if (t < 15) CHECK(eq(c.tfAt(15).x, k.tfAt(15).x));
        }
    }

    std::puts("model_test OK");
    return 0;
}
