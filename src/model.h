#pragma once
#include <QColor>
#include <QString>
#include <functional>
#include <memory>
#include <vector>

// The project data. Everything the preview shows and the export renders comes from here.
// Times are seconds. Canvas positions are fractions of the canvas size.

struct Timeline;
// Adjust = its colour, effects and mask apply to everything below it; Compound = a timeline of its own, played as one clip.
enum class ClipKind { Video, Image, Audio, Text, Adjust, Compound };
enum class TrackKind { Visual, Audio };
enum class Transition { None, Crossfade, FadeBlack, WipeLeft, SlideLeft };
// Clip in / out animations. Slides enter from (and leave to) that side; Wipe and Typewriter reveal left to right.
enum class Anim { None, Fade, SlideLeft, SlideRight, SlideUp, SlideDown, Zoom, Pop, Spin, Wipe, Typewriter };

// Identity = media fitted inside the canvas (keep aspect) and centred.
struct Transform {
    double x = 0, y = 0;                              // centre offset, fraction of canvas width / height
    double scale = 1, rotation = 0, opacity = 1;      // rotation in degrees, clockwise
    double cropL = 0, cropT = 0, cropR = 0, cropB = 0; // fraction of the source cut off each side
};

struct ColorAdjust {
    double brightness = 0;   // -1..1, 0 = none
    double contrast = 1;     // 0..2
    double saturation = 1;   // 0..2, 0 = grey
    double temperature = 0;  // -1 (cool) .. 1 (warm)
    bool isIdentity() const { return brightness == 0 && contrast == 1 && saturation == 1 && temperature == 0; }
};

// Colour presets, shared by the inspector's Look menu and the Effects panel.
struct ColorLook { const char* name; ColorAdjust c; };
inline const ColorLook kColorLooks[] = {
    {"None", {0, 1, 1, 0}}, {"B&W", {0, 1.1, 0, 0}}, {"Warm", {0, 1, 1.1, 0.4}},
    {"Cool", {0, 1, 1.05, -0.4}}, {"Vivid", {0, 1.2, 1.5, 0}}, {"Faded", {0.1, 0.8, 0.7, 0}}};
inline ColorAdjust colorLook(const char* name) {
    for (const ColorLook& l : kColorLooks) if (QString(l.name) == name) return l.c;
    return {};
}

// Filters applied after colour adjust, with FFmpeg libavfilter. Sizes are relative to the canvas, so the
// small preview and the full-size export look the same.
struct Effects {
    double blur = 0;                    // 0..1, 1 = radius of 2 % of the canvas height
    double sharpen = 0;                 // 0..1
    double vignette = 0;                // 0..1
    bool chromaKey = false;             // green screen: pixels near keyColor become transparent
    QColor keyColor = QColor(0, 255, 0);
    double keySimilarity = 0.3;         // 0..1, how far from keyColor still counts as key
    double keyBlend = 0.1;              // 0..1, soft edge
    QString lut;                        // .cube colour preset file, empty = none
    double lutStrength = 1;             // 0..1, mix with the original
    bool isIdentity() const { return blur == 0 && sharpen == 0 && vignette == 0 && !chromaKey && lut.isEmpty(); }
};

struct TextStyle {
    QString font = "Segoe UI";
    double size = 0.08;                 // fraction of canvas height
    QColor color = Qt::white;
    bool bold = true;
    QColor outline = Qt::black;
    double outlineWidth = 0.004;        // fraction of canvas height, 0 = none
    QColor box = QColor(0, 0, 0, 0);    // background box, alpha 0 = none
};

// A snapshot of the animatable values at time `t` (seconds from the clip's start on the timeline).
struct ClipAnim {
    Anim in = Anim::None;  double inDur = 0.5;     // seconds; in + out are scaled down together if longer than the clip
    Anim out = Anim::None; double outDur = 0.5;
};

enum class Fill { None, Blur, Color };          // what fills the canvas around a clip that does not cover it
enum class Blend { Normal, Multiply, Screen, Overlay, Darken, Lighten, Add, Difference };
enum class MaskShape { None, Rect, Ellipse, Heart, Star, Split };   // Split = linear (half-plane)
// Fractions of the clip's own frame (before the transform), so the mask moves with the clip.
// Split: the line goes through (cx, cy), the side left of it at angle 0 stays visible; w and h are unused.
struct Mask {
    MaskShape shape = MaskShape::None;
    double cx = 0.5, cy = 0.5, w = 0.6, h = 0.6, angle = 0, feather = 0;   // angle in degrees; feather = edge blur, fraction of the shorter side
    bool invert = false;
};

// Timing curve of the segment from one keyframe to the next: a cubic Bezier from (0,0) to (1,1) whose two inner
// control points sit at x = 1/3 and 2/3 with y = ease1 and ease2. With w the normalised time, the progress is
// p(w) = 3(1-w)^2 w ease1 + 3(1-w) w^2 ease2 + w^3. Values stay within [-2, 3].
struct KeyEase { const char* name; double ease1, ease2; };
inline constexpr KeyEase kKeyEases[] = {{"Linear", 1.0 / 3, 2.0 / 3}, {"Ease in", 0, 2.0 / 3},
                                        {"Ease out", 1.0 / 3, 1}, {"Ease in-out", 0, 1}};

struct Keyframe {
    double t = 0;
    Transform tf;           // position, scale, rotation, opacity, crop
    double volume = 1;
    double ease1 = 0, ease2 = 1;   // curve towards the next keyframe; (0, 1) = ease in-out (smoothstep)
};

// Speed at a source time (seconds); between two points it changes evenly, outside it stays.
struct SpeedPoint { double s = 0, v = 1; };
struct SpeedPreset { const char* name; std::vector<SpeedPoint> points; };   // s = 0..1 of the clip
const std::vector<SpeedPreset>& speedPresets();      // the first is "None", without points

struct Clip {
    ClipKind kind = ClipKind::Video;
    QString path;            // media file (empty for Text)
    double in = 0, out = 0;  // source range; for still clips out-in is the length and `in` is the frame shown
    double start = 0;        // position on the timeline
    int track = 0;           // index into Timeline::tracks
    bool enabled = true;     // off = not drawn and not heard, but it keeps its place
    int group = 0;           // clips with the same id are selected and moved together, 0 = none
    double srcDur = 0;       // source length (trim limit); 0 = unlimited (images, text)
    double speed = 1;        // Video / Audio / Compound; audio pitch follows the speed
    std::vector<SpeedPoint> curve;   // speed curve, sorted by s, multiplied with `speed`; empty = none. It belongs to the source, so cuts keep it.
    std::shared_ptr<const Timeline> nested;   // Compound: its timeline (`in`..`out` is the part that plays)
    bool still = false;      // freeze frame, image or text: show source time `in` for out-in seconds

    double volume = 1;       // audio of this clip (Video or Audio), 0..2
    bool muted = false;
    double fadeIn = 0, fadeOut = 0;   // audio fades, seconds
    double denoise = 0;      // noise reduction of the clip's audio, 0..1, 0 = off

    // Plays [in, out] of the source backwards, from a reversed copy of that range (made by MediaLibrary::reverse).
    // srcAt() is then the time in that copy, not in the source.
    bool reversed = false;

    Transform tf;
    ColorAdjust color;
    Effects fx;

    // Keyframes, sorted by t. Empty = tf and volume are constant. Otherwise tfAt()/volumeAt() interpolate
    // between them (before the first / after the last keyframe the value holds) and tf/volume are unused.
    std::vector<Keyframe> keys;
    Transform tfAt(double timelineT) const;
    double volumeAt(double timelineT) const;

    // Transition into this clip from the clip that ends at `start` on the same track,
    // centred on the cut (each side holds its edge frame if it has no media beyond the cut).
    Transition transition = Transition::None;
    double transitionDur = 0.5;

    ClipAnim anim;           // see animate()

    Fill fill = Fill::None;  // drawn over the whole canvas before the clip itself
    QColor fillColor = Qt::black;
    double fillBlur = 0.5;   // 0..1
    Blend blend = Blend::Normal;
    Mask mask;

    QString text;            // Text clips
    TextStyle style;

    // Whole source file placed at `start`. Images get photoLength, unlimited trim.
    static inline double photoLength = 5;              // seconds, from the Preferences
    static Clip media(ClipKind kind, const QString& path, double dur, double start, int track) {
        Clip c;
        c.kind = kind; c.path = path; c.start = start; c.track = track;
        if (kind == ClipKind::Image) { c.still = true; c.out = photoLength; }
        else { c.out = dur; c.srcDur = dur; }
        return c;
    }

    double length() const { return still ? out - in : played(in, out); }
    double played(double a, double b) const;    // timeline seconds that source a..b takes
    double sourceAfter(double s, double d) const;   // source time d timeline seconds after source time s
    double speedAt(double t) const;             // at timeline time t
    double end() const { return start + length(); }
    // Moves the left / right edge to timeline time t, as far as the source and a minimum of 0.1 s allow. The other edge
    // stays, and the picture and its keyframes keep their time.
    void moveEdge(double t, bool left);
    double srcAt(double t) const { return still ? in : !reversed ? sourceAfter(in, t - start) : curve.empty() ? (t - start) * speed : out - origAt(t); }
    // Source time shown at t (the original file, also when reversed).
    double origAt(double t) const { return reversed && !still ? sourceAfter(out, -(t - start)) : srcAt(t); }
    // Names the reversed copy: the ReaderPool path map key and the cache file are made from it.
    QString reverseKey() const { return path + "|rev|" + QString::number(in, 'f', 3) + "|" + QString::number(out, 'f', 3); }
    bool visual() const { return kind != ClipKind::Audio; }
};

// In / out animation lengths in seconds (0 = none), scaled down together when they do not fit in the clip.
void animSpans(const Clip& c, double* in, double* out);
// The animation running at timelineT (None = at rest, or Typewriter on a non-text clip).
Anim activeAnim(const Clip& c, double timelineT);
// `base` (normally c.tfAt(t)) with the clip's in / out animation applied. *reveal (if given) is set to the
// fraction 0..1 of the clip or text shown, left to right: below 1 only for Wipe and Typewriter.
Transform animate(const Clip& c, Transform base, double timelineT, double* reveal);

// What pasteAttributes() copies. Audio = volume, fades and noise reduction.
enum Attribute { AttrTransform = 1, AttrBlend = 2, AttrColour = 4, AttrEffects = 8, AttrMask = 16, AttrBackground = 32,
                 AttrAnimation = 64, AttrTextStyle = 128, AttrAudio = 256 };
int sharedAttributes(const Clip& a, const Clip& b);                  // the attributes that both kinds of clip have
void pasteAttributes(Clip& to, const Clip& from, int attributes);    // keyframes come along with Transform and Audio

struct Marker {
    double t = 0;
    int color = 0;                                // index into theme::markerColors
    Marker(double t = 0, int color = 0) : t(t), color(color) {}
    bool operator==(const Marker& o) const { return t == o.t && color == o.color; }
};

struct Track {
    TrackKind kind = TrackKind::Visual;
    bool muted = false, hidden = false, locked = false;
};

struct Timeline {
    std::vector<Clip> clips;
    std::vector<Track> tracks{{TrackKind::Visual}, {TrackKind::Visual}, {TrackKind::Visual},
                              {TrackKind::Audio}, {TrackKind::Audio}};   // 0 = main video track
    int width = 1920, height = 1080;    // canvas = export size
    double fps = 30;
    QColor background = Qt::black;
    std::vector<Marker> markers;        // sorted by time
    double rangeIn = -1, rangeOut = -1;   // I/O range in seconds, -1 = not set
    bool magnetMain = true;             // Main track keeps its clips packed from 0 (the callers of packMain check this)
    bool linkMain = true;               // clips over a Main clip move with it, see riders()

    int trackCount() const { return int(tracks.size()); }
    double duration() const;
    double trackEnd(int track) const;
    int firstTrack(TrackKind kind) const;             // -1 if none
    int clipAt(int track, double t) const;            // -1 if none
    int topClipAt(double t) const;                    // highest visible visual track wins
    std::vector<int> visualStackAt(double t) const;   // visual clips covering t, bottom track first
    int prevAdjacent(int index) const;                // clip on the same track ending at clips[index].start, or -1
    bool overlaps(int track, double start, double end, int ignore) const;
    // false when a piece would be shorter than minPiece (default: one frame). A split clip's audio fades and
    // animations stay on the outer edges only; keyframe curves are cut exactly.
    bool split(int index, double t) { return split(index, t, 1 / fps); }
    bool split(int index, double t, double minPiece);
    // Cut at t and drop the left / right part; the clip keeps its index, no ripple, and keeps its fades,
    // animations and transition.
    bool trim(int index, double t, bool left) { return trim(index, t, left, 1 / fps); }
    bool trim(int index, double t, bool left, double minPiece);
    // split() for the clip and its group: members on unlocked tracks are cut at t too, and all members from t on
    // become a group of their own.
    bool splitLinked(int index, double t);
    int newGroup() const;                             // an unused group id
    void regroup(size_t first);                       // clips from index `first` on are copies: give their groups new ids
    std::vector<double> starts() const;               // of all clips, for syncGroups
    // For each clip the Main clip it moves with, or -1: with linkMain on, a picture or text that starts over a Main clip and
    // a sound that lies inside one. A group follows its lowest picture; one with a member on Main moves by its own rules.
    // `at` = clip starts. Clips from index `first` on are new: they and the old clips only pair among themselves.
    std::vector<int> riders(const std::vector<double>& at, size_t first = 0) const;
    // After an edit that moved clips along one track: riders move by as much as their Main clip, and the other members of their groups, on unlocked tracks, move from
    // their old start (`was`) by as much as the visual clip they belong to: the one they come from (same file and time),
    // else the one they lie over. What would lie before 0 is cut off; a taken slot moves the member to a free track.
    void syncGroups(const std::vector<double>& was) { syncGroups(was, riders(was)); }
    void syncGroups(const std::vector<double>& was, const std::vector<int>& ride);
    void settle(const std::vector<int>& ids);         // those that overlap a clip go to a free track
    int freeTrack(TrackKind kind, int from, double s, double e);   // first unlocked track from index `from` free in [s, e); adds one if none
    // Main clips back to back from 0, groups follow; true if any moved. Order: by clip centre, so a clip dropped past a
    // neighbour's middle goes behind it; keepOrder: by start, after a trim. A locked Main track stays as it is.
    bool packMain(bool keepOrder = false) { return packMain(keepOrder, riders(starts())); }
    bool packMain(bool keepOrder, const std::vector<int>& ride);
    void rippleDelete(int index);                     // remove and pull later clips on that track left
    // Each returns -1 / false and changes nothing when the clip's track is locked (or the clip does not fit).
    int addText(double t);                            // 3 s text on the first free visual track above Main; returns its index
    bool freezeFrame(int index, double t, double len = 2);   // split at t, insert a `len` s still of that frame, push later clips right
    int addAdjustment(double t, double len = 5);      // above everything that lies in that time; returns its index
    // The clips become one compound clip (at least one must be a picture; none on a locked track; at most 20 inside each other). Returns its index or -1.
    int makeCompound(std::vector<int> ids);
    bool breakCompound(int index);                    // its clips again; false when its speed was changed
    int detachAudio(int index);                       // ungrouped audio copy on the first free audio track, video muted; returns the new clip index
};

Timeline cropToRange(const Timeline& tl, double in, double out);   // only [in, out], moved to start at 0 (clips cut at the edges, markers shifted)
// Every clip, also those inside compound clips. editClips copies a nested timeline before it changes it.
void visitClips(const Timeline& tl, const std::function<void(const Clip&)>& fn, bool onlyEnabled = false);
void editClips(Timeline& tl, const std::function<void(Clip&)>& fn);
