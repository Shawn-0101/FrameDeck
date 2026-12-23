#include "timeline.h"
#include "library.h"
#include "theme.h"
#include <QFileInfo>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>

static const char* kMime = "application/x-framedeck-media";

static QString fmtTime(double t) {
    int cs = int(std::round(t * 100));
    return QString("%1:%2.%3").arg(cs / 6000, 2, 10, QChar('0'))
                              .arg(cs / 100 % 60, 2, 10, QChar('0'))
                              .arg(cs % 100, 2, 10, QChar('0'));
}

static QColor kindColor(ClipKind k) {
    switch (k) {
        case ClipKind::Video: return theme::clipVideo;
        case ClipKind::Image: return theme::clipImage;
        case ClipKind::Audio: return theme::clipAudio;
        case ClipKind::Adjust: return theme::clipAdjust;
        case ClipKind::Compound: return theme::clipCompound;
        default: return theme::clipText;
    }
}

TimelineView::TimelineView(Timeline* tl, MediaLibrary* lib, QWidget* parent)
    : QWidget(parent), tl(tl), lib(lib) {
    setAcceptDrops(true);
    setMouseTracking(true);
    setFocusPolicy(Qt::ClickFocus);
    setMinimumHeight(R + 3 * H);
    rows = new QScrollBar(Qt::Vertical, this);
    rows->setSingleStep(H / 2);
    rows->setCursor(Qt::ArrowCursor);
    connect(rows, &QScrollBar::valueChanged, this, [this] { update(); });
    fitRows();
    glideAnim.setStartValue(1.0);
    glideAnim.setEndValue(0.0);
    glideAnim.setDuration(160);
    glideAnim.setEasingCurve(theme::easeOut());
    connect(&glideAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { glideK = v.toDouble(); update(); });
    connect(&glideAnim, &QVariantAnimation::finished, this, [this] { glideOff.clear(); update(); });
    scrollAnim.setDuration(200);
    scrollAnim.setEasingCurve(theme::easeOut());
    connect(&scrollAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { scroll = v.toDouble(); update(); });
    connect(lib, &MediaLibrary::scrubReady, this, [this](const QString& path) { filmstrips.remove(path); update(); });
}

int filmstripFrame(const Clip& c, double u, double dur) {
    if (dur <= 0) return 0;
    const double s = c.origAt(c.start + std::clamp(u, 0.0, c.length()));
    return std::clamp(int(std::floor(s / dur * kScrubFrames)), 0, kScrubFrames - 1);
}

double TimelineView::shownStart(int i) const {
    const double off = gliding() && i < int(glideOff.size()) ? glideOff[i] * glideK : 0;
    return tl->clips[i].start + off;
}

// Offsets are measured from the new place; a glide that is still running is retargeted, never restarted from the end.
void TimelineView::packAndGlide(const std::vector<double>& from, bool keepOrder, const std::vector<int>* ride) {
    if (ride) tl->packMain(keepOrder, *ride); else tl->packMain(keepOrder);
    if (theme::reducedMotion() || from.size() != tl->clips.size()) return;
    std::vector<double> off(from.size());
    bool any = false;
    for (size_t i = 0; i < off.size(); ++i) {
        const double now = i < glideOff.size() && gliding() ? glideOff[i] * glideK : 0;
        off[i] = from[i] - tl->clips[i].start + now;
        any |= std::abs(off[i]) > 1e-6;
    }
    glideAnim.stop();
    if (!any) return;
    glideOff = std::move(off);
    glideK = 1;
    glideAnim.start();
}

// Playback follow: a small step glides, a jump (Home, End, a click) lands at once.
void TimelineView::scrollTo(double target) {
    scrollAnim.stop();
    if (theme::reducedMotion() || std::abs(target - scroll) > 3 * width()) { scroll = target; return; }
    scrollAnim.setStartValue(scroll);
    scrollAnim.setEndValue(target);
    scrollAnim.start();
}

void TimelineView::setMagnet(bool on) {
    if (tl->magnetMain == on) return;
    Timeline b = *tl;
    tl->magnetMain = on;
    if (on && tl->packMain()) finish(b);
    update();
}

void TimelineView::setPlayhead(double t, bool follow) {
    const bool step = std::abs(t - ph) < 1;
    const int oldX = int(tToX(ph));
    const double oldScroll = scroll;
    ph = t;
    if (follow && (tToX(t) > width() - 40 || tToX(t) < HDR)) {
        const double target = std::max(0.0, t * pps - 40);
        if (step) scrollTo(target); else { scrollAnim.stop(); scroll = target; }
    }
    if (scroll != oldScroll || scrollAnim.state() == QAbstractAnimation::Running) { update(); return; }
    updatePlayhead(oldX);
}

// Only the playhead moved: repaint its old and new place (pole 1 px, pin x-5..x+6).
void TimelineView::updatePlayhead(int oldX) {
    QWidget::update(oldX - 7, 0, 16, height());
    QWidget::update(int(tToX(ph)) - 7, 0, 16, height());
}

void TimelineView::zoomToFit() {
    double d = tl->duration();
    if (d > 0) pps = std::clamp((width() - HDR - 60) / d, kMinZoom, kMaxZoom);
    scrollAnim.stop();
    scroll = 0;
    update();
    emit zoomChanged(pps);
}

void TimelineView::zoomAt(double factor, double x) {
    double tAt = xToT(x);
    pps = std::clamp(pps * factor, kMinZoom, kMaxZoom);
    scrollAnim.stop();                            // zoom is immediate
    scroll = std::max(0.0, tAt * pps - (x - HDR));
    update();
    emit zoomChanged(pps);
}

void TimelineView::setZoom(double p) {
    if (p != pps) zoomAt(p / pps, HDR + (width() - HDR) / 2.0);
}

// Overlay tracks on top (highest index first), then Main, then the audio tracks.
std::vector<int> TimelineView::order() const {
    std::vector<int> o;
    for (int t = tl->trackCount() - 1; t >= 0; --t) if (tl->tracks[t].kind == TrackKind::Visual) o.push_back(t);
    for (int t = 0; t < tl->trackCount(); ++t) if (tl->tracks[t].kind == TrackKind::Audio) o.push_back(t);
    return o;
}

int TimelineView::rowScroll() const { return rows->value(); }

void TimelineView::fitRows() {
    const int w = rows->sizeHint().width(), hidden = std::max(0, rowsHeight() - height());
    rows->setGeometry(width() - w, R, w, std::max(0, height() - R));
    rows->setPageStep(std::max(1, height() - R));
    rows->setRange(0, hidden);
    rows->setVisible(hidden > 0);
}

void TimelineView::reveal(int clip) {
    if (clip < 0 || clip >= int(tl->clips.size())) return;
    const int y = rowY(tl->clips[clip].track);
    if (y < R) rows->setValue(rows->value() - (R - y));
    else if (y + H > height()) rows->setValue(rows->value() + y + H - height());
}

int TimelineView::rowY(int track) const {
    auto o = order();
    return R - rowScroll() + int(std::find(o.begin(), o.end(), track) - o.begin()) * H;
}

int TimelineView::trackAtY(int y) const {
    if (y < R) return -1;
    auto o = order();
    size_t row = size_t(y - R + rowScroll()) / H;
    return row < o.size() ? o[row] : -1;
}

QString TimelineView::trackName(int track) const {
    if (track == 0) return "Main";
    bool visual = tl->tracks[track].kind == TrackKind::Visual;
    int n = 0;
    for (int t = 0; t <= track; ++t) n += tl->tracks[t].kind == tl->tracks[track].kind;
    return visual ? QString("Video %1").arg(n) : QString("Audio %1").arg(n);
}

QRect TimelineView::headerButton(int track, int k) const { return QRect(6 + k * 28, rowY(track) + H - 24, 24, 18); }
QRect TimelineView::addButton(int k) const { return QRect(6, R - rowScroll() + tl->trackCount() * H + 4 + k * 24, HDR - 12, 20); }

int TimelineView::markerAt(double x) const {
    for (size_t i = 0; i < tl->markers.size(); ++i)
        if (std::abs(tToX(tl->markers[i].t) - x) < 6) return int(i);
    return -1;
}

QPoint TimelineView::keyPos(double start, const Keyframe& k, int track) const {
    return QPoint(int(tToX(start + k.t)), rowY(track) + H / 2);
}

double TimelineView::keyTimeAt(QPoint pos) const {
    if (sel < 0 || sel >= int(tl->clips.size())) return -1;
    const Clip& c = tl->clips[sel];
    for (const Keyframe& k : c.keys) {
        const QPoint d = pos - keyPos(shownStart(sel), k, c.track);
        if (k.t <= c.length() && std::abs(d.x()) <= 6 && std::abs(d.y()) <= 7) return c.start + k.t;
    }
    return -1;
}

double TimelineView::snap(double t) const {
    if (!snapOn) return t;
    double best = t, bestPx = 8;                 // snap distance in pixels
    auto test = [&](double c) {
        double d = std::abs(tToX(c) - tToX(t));
        if (d < bestPx) { bestPx = d; best = c; }
    };
    test(0);
    test(ph);
    for (const Marker& m : tl->markers) test(m.t);
    for (size_t i = 0; i < tl->clips.size(); ++i)
        if (std::find(dragIds.begin(), dragIds.end(), int(i)) == dragIds.end()) { test(tl->clips[i].start); test(tl->clips[i].end()); }
    return best;
}

void TimelineView::scrubTo(double x, bool exact) {
    const int oldX = int(tToX(ph));
    ph = std::max(0.0, xToT(x));
    updatePlayhead(oldX);
    emit seekRequested(ph, exact);
}

std::vector<int> TimelineView::withGroups(std::vector<int> v) const {
    std::set<int> groups;
    for (int i : v) if (i >= 0 && i < int(tl->clips.size()) && tl->clips[i].group) groups.insert(tl->clips[i].group);
    if (!groups.empty())
        for (size_t i = 0; i < tl->clips.size(); ++i)
            if (groups.count(tl->clips[i].group) && !tl->tracks[tl->clips[i].track].locked) v.push_back(int(i));
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
}

bool TimelineView::oneGroup() const {
    if (sel < 0 || sel >= int(tl->clips.size()) || !tl->clips[sel].group) return false;
    return std::all_of(selv.begin(), selv.end(), [this](int i) { return i < int(tl->clips.size()) && tl->clips[i].group == tl->clips[sel].group; });
}

void TimelineView::setSel(std::vector<int> v, int primary) {
    if (primary < 0 && !v.empty()) primary = *std::max_element(v.begin(), v.end());   // not a group member added below
    selv = withGroups(std::move(v));
    sel = std::binary_search(selv.begin(), selv.end(), primary) ? primary : selv.empty() ? -1 : selv.back();
    fitRows();                                    // an undo may have changed the track count
    update();
    emit selectionChanged(sel);
}

std::vector<int> TimelineView::editable() const {
    std::vector<int> out;
    for (int i : selv)
        if (i < int(tl->clips.size()) && !tl->tracks[tl->clips[i].track].locked) out.push_back(i);
    return out;
}

void TimelineView::finish(Timeline& b) {
    if (commit) commit(std::move(b));
    fitRows();
    emit edited();
    update();
}

// ---- edit commands ----

void TimelineView::toggleTrack(int track, int k) {
    if (track < 0 || track >= tl->trackCount()) return;
    Track& t = tl->tracks[track];
    if (k == 1 && t.kind != TrackKind::Visual) return;
    Timeline b = *tl;
    bool& flag = k == 0 ? t.muted : k == 1 ? t.hidden : t.locked;
    flag = !flag;
    if (k == 2 && flag) {                         // locked clips cannot stay selected
        std::vector<int> keep;
        for (int i : selv) if (tl->clips[i].track != track) keep.push_back(i);
        setSel(keep);
    }
    finish(b);
}

void TimelineView::addTrack(TrackKind kind) {
    Timeline b = *tl;
    tl->tracks.push_back(Track{kind});
    finish(b);
}

bool TimelineView::deleteTrack(int track) {
    if (track <= 0 || track >= tl->trackCount()) return false;
    for (const Clip& c : tl->clips) if (c.track == track) return false;
    Timeline b = *tl;
    tl->tracks.erase(tl->tracks.begin() + track);
    for (Clip& c : tl->clips) if (c.track > track) --c.track;
    finish(b);
    return true;
}

void TimelineView::deleteSelected() {
    std::vector<int> ids = editable();
    if (ids.empty()) return;
    Timeline b = *tl;
    for (auto it = ids.rbegin(); it != ids.rend(); ++it) tl->clips.erase(tl->clips.begin() + *it);   // high index first
    if (tl->magnetMain) tl->packMain();
    setSel({});
    finish(b);
}

void TimelineView::rippleDeleteSelected() {
    std::vector<int> ids = editable();
    if (ids.empty()) return;
    Timeline b = *tl;
    std::vector<double> was;
    for (size_t i = 0; i < b.clips.size(); ++i) if (!std::binary_search(ids.begin(), ids.end(), int(i))) was.push_back(b.clips[i].start);
    for (auto it = ids.rbegin(); it != ids.rend(); ++it) tl->rippleDelete(*it);
    tl->syncGroups(was);
    setSel({});
    finish(b);
}

void TimelineView::copySelected() {
    std::vector<int> ids = editable();
    if (ids.empty()) return;
    clipboard.clear();
    double first = 1e18;
    for (int i : ids) { clipboard.push_back(tl->clips[i]); first = std::min(first, tl->clips[i].start); }
    for (Clip& c : clipboard) c.start -= first;
}

bool TimelineView::addClip(Clip c) {
    if (c.track < 0 || c.track >= tl->trackCount() || tl->tracks[c.track].locked ||
        (tl->tracks[c.track].kind == TrackKind::Visual) != c.visual()) return false;
    const bool packed = tl->magnetMain && c.track == 0;      // Main packs itself: a taken slot is an insert
    if (!packed && tl->overlaps(c.track, c.start, c.end(), -1)) {
        if (c.group) c.track = tl->freeTrack(tl->tracks[c.track].kind, c.visual() ? 1 : 0, c.start, c.end());
        else c.start = tl->trackEnd(c.track);
    }
    tl->clips.push_back(c);
    return true;
}

void TimelineView::paste() {
    if (clipboard.empty()) return;
    Timeline b = *tl;
    size_t first = tl->clips.size();
    for (Clip c : clipboard) { c.start += ph; addClip(c); }
    if (tl->clips.size() == first) return;
    tl->regroup(first);
    if (tl->magnetMain) tl->packMain(false, tl->riders(tl->starts(), first));
    std::vector<int> added;
    for (size_t i = first; i < tl->clips.size(); ++i) added.push_back(int(i));
    setSel(added);
    reveal(sel);
    finish(b);
}

void TimelineView::duplicateSelected() {
    std::vector<int> ids = editable();
    if (ids.empty()) return;
    double lo = 1e18, hi = 0;
    for (int i : ids) { lo = std::min(lo, tl->clips[i].start); hi = std::max(hi, tl->clips[i].end()); }
    std::vector<Clip> copies;
    for (int i : ids) { copies.push_back(tl->clips[i]); copies.back().start += hi - lo; }
    Timeline b = *tl;
    size_t first = tl->clips.size();
    for (const Clip& c : copies) addClip(c);
    if (tl->clips.size() == first) return;
    tl->regroup(first);
    if (tl->magnetMain) tl->packMain(false, tl->riders(tl->starts(), first));
    std::vector<int> added;
    for (size_t i = first; i < tl->clips.size(); ++i) added.push_back(int(i));
    setSel(added);
    reveal(sel);
    finish(b);
}

void TimelineView::addMarker(bool newColor) {
    constexpr int colors = int(std::size(theme::markerColors));
    const auto here = std::find_if(tl->markers.begin(), tl->markers.end(), [this](const Marker& m) { return std::abs(m.t - ph) < 1e-3; });
    if (here != tl->markers.end() && !newColor) return;
    Timeline b = *tl;
    if (here != tl->markers.end()) here->color = markerColor = (here->color + 1) % colors;
    else {
        if (newColor) markerColor = (markerColor + 1) % colors;
        tl->markers.emplace_back(ph, markerColor);
        std::sort(tl->markers.begin(), tl->markers.end(), [](const Marker& x, const Marker& y) { return x.t < y.t; });
    }
    finish(b);
}

bool TimelineView::copyAttributes() {
    if (sel < 0 || sel >= int(tl->clips.size())) return false;
    attributes = {tl->clips[sel]};
    return true;
}

int TimelineView::pastableAttributes() const {
    int m = 0;
    if (hasAttributes()) for (int i : editable()) m |= sharedAttributes(attributes[0], tl->clips[i]);
    return m;
}

bool TimelineView::pasteAttributes(int what) {
    if (!(what & pastableAttributes())) return false;
    Timeline b = *tl;
    for (int i : editable()) ::pasteAttributes(tl->clips[i], attributes[0], what);
    finish(b);
    return true;
}

void TimelineView::selectAll() {
    std::vector<int> all;
    for (size_t i = 0; i < tl->clips.size(); ++i) if (!tl->tracks[tl->clips[i].track].locked) all.push_back(int(i));
    setSel(all);
}

void TimelineView::cutSelected() { copySelected(); deleteSelected(); }

// True when the playhead is on the clip, so a refused cut there was refused for being too close to an edge.
bool TimelineView::onClip(const Clip& c) const { return ph >= c.start - 1e-9 && ph <= c.end() + 1e-9; }

bool TimelineView::splitAllAtPlayhead() {
    Timeline b = *tl;
    bool any = false;
    refusedClose = false;
    for (size_t i = 0, n = tl->clips.size(); i < n; ++i) {    // split() appends: only the clips that were here
        if (tl->tracks[tl->clips[i].track].locked) continue;
        const bool on = onClip(tl->clips[i]);
        if (tl->splitLinked(int(i), ph)) any = true; else refusedClose |= on;
    }
    if (!any) return false;
    finish(b);
    return true;
}

bool TimelineView::trimToPlayhead(bool left) {
    const std::vector<int> ids = selv.empty() ? withGroups({tl->clipAt(0, ph)}) : editable();
    Timeline b = *tl;
    bool any = false;
    refusedClose = false;
    for (int i : ids) {
        if (i < 0 || tl->tracks[tl->clips[i].track].locked) continue;
        const bool on = onClip(tl->clips[i]);
        if (tl->trim(i, ph, left)) any = true; else refusedClose |= on;
    }
    if (!any) return false;
    if (tl->magnetMain) tl->packMain();
    finish(b);
    return true;
}

// True when no clip start differs from the snapshot.
// No clip was moved or trimmed between a and b, which have the same clips.
static bool samePlaces(const Timeline& a, const Timeline& b) {
    for (size_t i = 0; i < a.clips.size(); ++i) {
        const Clip &c = a.clips[i], &d = b.clips[i];
        if (std::abs(c.start - d.start) > 1e-9 || c.track != d.track || std::abs(c.in - d.in) > 1e-9 || std::abs(c.out - d.out) > 1e-9) return false;
    }
    return true;
}

bool TimelineView::toggleSelected() {
    const std::vector<int> ids = editable();
    if (ids.empty()) return false;
    Timeline b = *tl;
    const bool on = std::none_of(ids.begin(), ids.end(), [this](int i) { return tl->clips[i].enabled; });
    for (int i : ids) tl->clips[i].enabled = on;
    finish(b);
    return true;
}

bool TimelineView::canGroup() const { return editable().size() >= 2 && !oneGroup(); }

bool TimelineView::canUngroup() const {
    const std::vector<int> ids = editable();
    return std::any_of(ids.begin(), ids.end(), [this](int i) { return tl->clips[i].group; });
}

bool TimelineView::compoundSelected() {
    Timeline b = *tl;
    const int i = tl->makeCompound(editable());
    if (i < 0) return false;
    if (tl->magnetMain) tl->packMain();
    setSel({i});
    finish(b);
    reveal(i);
    return true;
}

bool TimelineView::breakSelected() {
    if (sel < 0 || sel >= int(tl->clips.size())) return false;
    Timeline b = *tl;
    const size_t first = tl->clips.size() - 1;
    if (!tl->breakCompound(sel)) return false;
    if (tl->magnetMain) tl->packMain();
    std::vector<int> parts;
    for (size_t i = first; i < tl->clips.size(); ++i) parts.push_back(int(i));
    setSel(parts);
    finish(b);
    return true;
}

int TimelineView::addAdjustment() {
    Timeline b = *tl;
    const int i = tl->addAdjustment(ph);
    setSel({i});
    finish(b);
    reveal(i);
    return i;
}

bool TimelineView::groupSelected() {
    if (!canGroup()) return false;
    const std::vector<int> ids = editable();
    Timeline b = *tl;
    const int g = tl->newGroup();
    for (int i : ids) tl->clips[i].group = g;
    finish(b);
    return true;
}

bool TimelineView::ungroupSelected() {
    if (!canUngroup()) return false;
    Timeline b = *tl;
    for (int i : editable()) tl->clips[i].group = 0;
    finish(b);
    return true;
}

std::vector<int> TimelineView::withRiders(std::vector<int> ids, const std::vector<int>& on) const {
    const size_t n = ids.size();
    for (size_t i = 0; i < on.size(); ++i)
        if (on[i] >= 0 && !tl->tracks[tl->clips[i].track].locked && std::find(ids.begin(), ids.begin() + n, on[i]) != ids.begin() + n
            && std::find(ids.begin(), ids.begin() + n, int(i)) == ids.begin() + n) ids.push_back(int(i));
    return ids;
}

bool TimelineView::nudgeSelected(int frames) {
    const std::vector<int> ids = tl->magnetMain ? editable() : withRiders(editable(), tl->riders(tl->starts()));
    if (ids.empty()) return false;
    Timeline b = *tl;
    double lo = 1e18;
    for (int i : ids) lo = std::min(lo, tl->clips[i].start);
    const double dt = std::max(frames / tl->fps, -lo);        // stays right of 0
    for (int i : ids) tl->clips[i].start += dt;
    for (int i : ids) {
        const Clip& c = tl->clips[i];
        if (!(tl->magnetMain && c.track == 0) && tl->overlaps(c.track, c.start, c.end(), i)) { *tl = b; return false; }
    }
    if (tl->magnetMain) tl->packMain(false, std::vector<int>(tl->clips.size(), -1));   // Main stays packed: a nudge there changes nothing
    if (samePlaces(*tl, b)) { *tl = std::move(b); return false; }   // without the rounding differences
    finish(b);
    return true;
}

bool TimelineView::moveSelectedTracks(int up) {
    const std::vector<int> ids = oneGroup() ? std::vector<int>{sel} : editable(), ord = order();   // video and audio cannot go the same way
    if (ids.empty()) return false;
    const std::vector<int> on = tl->riders(tl->starts());
    Timeline b = *tl;
    for (int i : ids) {
        Clip& c = tl->clips[i];
        const int row = int(std::find(ord.begin(), ord.end(), c.track) - ord.begin()) - up;
        const bool ok = row >= 0 && row < int(ord.size()) && !tl->tracks[ord[row]].locked &&
                        (tl->tracks[ord[row]].kind == TrackKind::Visual) == c.visual();
        if (!ok) { *tl = b; return false; }
        c.track = ord[row];
    }
    for (int i : ids) {
        const Clip& c = tl->clips[i];
        if (!(tl->magnetMain && c.track == 0) && tl->overlaps(c.track, c.start, c.end(), i)) { *tl = b; return false; }
    }
    if (tl->magnetMain) tl->packMain(false, on);
    finish(b);
    reveal(sel);
    return true;
}

bool TimelineView::volumeStep(double db) {
    Timeline b = *tl;
    const double f = std::pow(10, db / 20);
    bool any = false;
    // from silence a step up starts at -60 dB; a step down stays silent
    const auto scale = [&](double& v) {
        const double n = std::clamp((v > 0 || f > 1 ? std::max(v, 0.001) : 0.0) * f, 0.0, 2.0);
        any |= std::abs(n - v) > 1e-12;
        v = n;
    };
    bool found = false;
    for (int i : editable()) {
        Clip& c = tl->clips[i];
        if (c.kind != ClipKind::Video && c.kind != ClipKind::Audio && c.kind != ClipKind::Compound) continue;
        found = true;
        scale(c.volume);
        for (Keyframe& k : c.keys) scale(k.volume);
    }
    if (!found || !any) return false;
    finish(b);
    return true;
}

bool TimelineView::rotateSelected() {
    Timeline b = *tl;
    bool any = false;
    const auto turn = [](double& r) { r += 90; if (r > 180) r -= 360; };   // stays in the inspector's -180..180
    for (int i : editable()) {
        Clip& c = tl->clips[i];
        if (!c.visual()) continue;
        any = true;
        turn(c.tf.rotation);
        for (Keyframe& k : c.keys) turn(k.tf.rotation);
    }
    if (!any) return false;
    finish(b);
    return true;
}

bool TimelineView::slowZoom() {
    constexpr double zoom = 1.15;
    // 0 = none, 1 = in, 2 = out, -1 = keyframes of another kind
    const auto now = [&](const Clip& c) {
        if (c.keys.empty()) return 0;
        if (c.keys.size() != 2 || c.keys[0].t != 0) return -1;
        const double a = c.keys[0].tf.scale, b = c.keys[1].tf.scale;
        return std::abs(b - a * zoom) < 1e-6 ? 1 : std::abs(a - b * zoom) < 1e-6 ? 2 : -1;
    };
    std::vector<int> ids;
    for (int i : editable())
        if (const Clip& c = tl->clips[i]; (c.kind == ClipKind::Video || c.kind == ClipKind::Image || c.kind == ClipKind::Compound) && now(c) >= 0) ids.push_back(i);
    if (ids.empty()) return false;
    Timeline b = *tl;
    const int next = (now(tl->clips[ids[0]]) + 1) % 3;
    for (int i : ids) {
        Clip& c = tl->clips[i];
        if (now(c) == 2) { c.tf = c.keys[1].tf; c.volume = c.keys[1].volume; }
        else if (now(c) == 1) { c.tf = c.keys[0].tf; c.volume = c.keys[0].volume; }
        c.keys.clear();
        if (!next) continue;
        Keyframe k;
        k.tf = c.tf;
        k.volume = c.volume;
        k.ease1 = kKeyEases[0].ease1; k.ease2 = kKeyEases[0].ease2;   // an even speed
        c.keys = {k, k};
        c.keys[1].t = c.length();
        c.keys[next == 1].tf.scale *= zoom;
    }
    finish(b);
    return true;
}

bool TimelineView::resetTransform() {
    Timeline b = *tl;
    bool any = false;
    const auto reset = [&](Transform& t) {
        any |= t.x != 0 || t.y != 0 || t.rotation != 0 || t.scale != 1 || t.opacity != 1;
        t.x = t.y = t.rotation = 0;
        t.scale = t.opacity = 1;
    };
    for (int i : editable()) {
        Clip& c = tl->clips[i];
        if (!c.visual()) continue;
        reset(c.tf);
        for (Keyframe& k : c.keys) reset(k.tf);
    }
    if (!any) return false;
    finish(b);
    return true;
}

bool TimelineView::selectNeighbor(int dir) {
    if (sel < 0 || sel >= int(tl->clips.size())) {   // nothing selected: the clip under the playhead, Main first, then the other video tracks, then audio
        int first = -1;
        const auto rank = [this](int i) { return (tl->clips[i].visual() ? 0 : 1000) + tl->clips[i].track; };
        for (size_t i = 0; i < tl->clips.size(); ++i) {
            const Clip& c = tl->clips[i];
            if (ph >= c.start && ph < c.end() && (first < 0 || rank(int(i)) < rank(first))) first = int(i);
        }
        if (first < 0 || tl->tracks[tl->clips[first].track].locked) return false;   // a locked clip cannot be selected
        setSel({first});
        reveal(first);
        return true;
    }
    const Clip& c = tl->clips[sel];
    int best = -1;
    for (size_t i = 0; i < tl->clips.size(); ++i) {
        const Clip& o = tl->clips[i];
        if (o.track != c.track || tl->tracks[o.track].locked) continue;
        const bool side = dir > 0 ? o.start > c.start + 1e-6 : o.start < c.start - 1e-6;
        const bool nearer = best < 0 || (dir > 0 ? o.start < tl->clips[best].start : o.start > tl->clips[best].start);
        if (side && nearer) best = int(i);
    }
    if (best < 0) return false;
    setSel({best});
    reveal(best);
    return true;
}

void TimelineView::selectUnderPlayhead() {
    std::vector<int> v;
    for (size_t i = 0; i < tl->clips.size(); ++i) {
        const Clip& c = tl->clips[i];
        if (!tl->tracks[c.track].locked && ph >= c.start && ph < c.end()) v.push_back(int(i));
    }
    setSel(v);
}

// Two chevrons pointing at a line: "cut here".
static QCursor bladeCursor() {
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    for (const QColor c : {Qt::black, Qt::white}) {
        const bool top = c == Qt::white;
        p.setPen(QPen(c, top ? 1.5 : 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(16, 3, 16, 29);
        p.drawPolyline(QPolygon({{9, 11}, {13, 16}, {9, 21}}));
        p.drawPolyline(QPolygon({{23, 11}, {19, 16}, {23, 21}}));
    }
    return QCursor(pm, 16, 16);
}

void TimelineView::setPreviewAxis(bool on) {
    axisOn = on;
    if (!on) setAxis(-1);
}

void TimelineView::setAxis(double t) {
    if (t == axis) return;
    for (double a : {axis, t}) if (a >= 0) QWidget::update(int(tToX(a)) - 2, 0, 5, height());
    axis = t;
    emit hovered(t);
}

void TimelineView::setBlade(bool on) {
    bladeOn = on;
    setCursor(on ? bladeCursor() : QCursor(Qt::ArrowCursor));
}

std::pair<double, double> TimelineView::range() const {
    const double d = tl->duration();
    const double lo = std::clamp(tl->rangeIn >= 0 ? tl->rangeIn : 0.0, 0.0, d);
    return {lo, std::clamp(tl->rangeOut >= 0 ? tl->rangeOut : d, lo, d)};
}

bool TimelineView::setRangeIn(double t) {
    if (t < 0 || t >= tl->duration() - 1e-9 || (tl->rangeOut >= 0 && t >= tl->rangeOut - 1e-6)) return false;
    if (std::abs(t - tl->rangeIn) < 1e-6) return true;
    Timeline b = *tl;
    tl->rangeIn = t;
    finish(b);
    return true;
}

void TimelineView::clearRange() {
    if (!hasRange()) return;
    Timeline b = *tl;
    tl->rangeIn = tl->rangeOut = -1;
    finish(b);
}

bool TimelineView::setRangeOut(double t) {
    if (t <= std::max(tl->rangeIn, 0.0) + 1e-6) return false;
    if (std::abs(t - tl->rangeOut) < 1e-6) return true;
    Timeline b = *tl;
    tl->rangeOut = t;
    finish(b);
    return true;
}

QPixmap TimelineView::thumbFor(const QString& path, int h) {
    const QPixmap* it = thumbs.object(path);
    const qreal dpr = devicePixelRatioF();
    if (it && it->height() == qRound(h * dpr) && it->devicePixelRatio() == dpr) return *it;
    int i = lib->indexOf(path);
    if (i < 0 || lib->at(i).thumb.isNull()) return {};
    QPixmap p = QPixmap::fromImage(lib->at(i).thumb.scaledToHeight(qRound(h * dpr), Qt::SmoothTransformation));
    p.setDevicePixelRatio(dpr);
    thumbs.insert(path, new QPixmap(p), int(p.width() * p.height() * 4 / 1024) + 1);
    return p;
}

QPixmap TimelineView::stripFor(const QString& path, int tileW, int h) {
    const QPixmap* it = filmstrips.object(path);
    const qreal dpr = devicePixelRatioF();
    if (it && it->height() == qRound(h * dpr) && it->devicePixelRatio() == dpr) return *it;
    const QImage strip = lib->scrubStrip(path);
    if (strip.isNull()) { lib->requestScrub(path); return {}; }
    QPixmap p = QPixmap::fromImage(strip.scaled(qRound(tileW * kScrubFrames * dpr), qRound(h * dpr), Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    p.setDevicePixelRatio(dpr);
    filmstrips.insert(path, new QPixmap(p), int(p.width() * p.height() * 4 / 1024) + 1);
    return p;
}

// ---- painting ----

void TimelineView::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange || e->type() == QEvent::FontChange
        || e->type() == QEvent::EnabledChange || e->type() == QEvent::LanguageChange) update();
}

void TimelineView::paintEvent(QPaintEvent* e) {
    const qreal dpr = devicePixelRatioF();
    if (dirty || cache.devicePixelRatio() != dpr || cache.size() != size() * dpr) {
        if (cache.devicePixelRatio() != dpr || cache.size() != size() * dpr) {
            cache = QPixmap(size() * dpr);
            cache.setDevicePixelRatio(dpr);
        }
        QPainter sp(&cache);
        paintStatic(sp);
        dirty = false;
        ++rebuilds;
    }
    QPainter p(this);
    const QRect r = e->rect();
    const QRect dr = QRectF(r.x() * dpr, r.y() * dpr, r.width() * dpr, r.height() * dpr).toAlignedRect();
    p.drawPixmap(QPointF(dr.topLeft()) / dpr, cache, QRectF(dr));   // whole device pixels: no seam at 125 % / 150 %
    p.setRenderHint(QPainter::Antialiasing);
    p.setClipRect(HDR, 0, width() - HDR, height());              // the header column stays over a scrolled playhead
    if (axis >= 0) p.fillRect(int(tToX(axis)), 0, 1, height(), theme::warn);
    const int x = int(tToX(ph));
    p.fillRect(x, 0, 1, height(), theme::t0);
    QPainterPath pin;
    pin.addPolygon(QPolygonF({{x - 5.0, 0.0}, {x + 6.0, 0.0}, {x + 6.0, 8.0}, {x + 0.5, 13.0}, {x - 5.0, 8.0}}));
    p.fillPath(pin, theme::t0);
}

void TimelineView::paintStatic(QPainter& p) {
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), theme::bg0);
    const std::vector<int> ord = order();

    // track rows and clips, under the ruler when they are scrolled
    p.setClipRect(0, R, width(), height() - R);
    for (size_t row = 0; row < ord.size(); ++row) {
        int tr = ord[row];
        p.fillRect(QRect(0, rowY(tr) + 1, width(), H - 2), tr == 0 ? theme::bg2 : theme::bg1);
        if (tl->tracks[tr].locked) p.fillRect(QRect(0, rowY(tr) + 1, width(), H - 2), theme::withAlpha(theme::bg0, 90));
    }
    if (tl->clips.empty()) {                      // empty state: where the first clip goes
        const QRect slot(HDR + 10, rowY(0) + 7, width() - HDR - 20, H - 14);
        p.setPen(QPen(theme::t2, 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(slot).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
        p.drawText(slot, Qt::AlignCenter, "Drag clips here");
    }

    QFont small = p.font();
    small.setPixelSize(10);
    small.setBold(true);
    const QFont normal = p.font();

    // clips (only the visible ones)
    for (size_t i = 0; i < tl->clips.size(); ++i) {
        const Clip& c = tl->clips[i];
        const double sx = shownStart(int(i));
        double x0 = tToX(sx), x1 = tToX(sx + c.length());
        if (x1 < HDR || x0 > width()) continue;
        const int y0 = rowY(c.track);
        if (y0 + H <= R || y0 >= height()) continue;
        const bool locked = tl->tracks[c.track].locked;
        const bool isSel = std::binary_search(selv.begin(), selv.end(), int(i)) || int(i) == dropHot;
        const bool hot = int(i) == hoverClip && !isSel;
        const QRect r(int(x0), y0 + 5, std::max(2, int(x1) - int(x0)), H - 10);
        QPainterPath body;
        body.addRoundedRect(r, 4, 4);
        const QColor kc = kindColor(c.kind);

        p.save();
        p.setOpacity(!c.enabled ? 0.3 : locked ? 0.5 : 1);
        p.setClipPath(body, Qt::IntersectClip);
        p.fillRect(r, isSel ? kc.lighter(125) : kc);
        const bool video = c.kind == ClipKind::Video;
        const int th = r.height() - 2, tw = th * kScrubW / kScrubH;
        const QPixmap film = video ? stripFor(c.path, tw, th) : QPixmap();
        const QPixmap tp = film.isNull() && (video || c.kind == ClipKind::Image) ? thumbFor(c.path, th) : QPixmap();
        if ((!film.isNull() || !tp.isNull()) && r.width() > 6) {
            const int w = film.isNull() ? qRound(tp.width() / tp.devicePixelRatio()) : tw;
            const int mi = lib->indexOf(c.path);
            for (int x = r.left() + std::max(0, (HDR - r.left()) / w) * w; x < std::min(r.right(), width()); x += w) {
                if (film.isNull()) { p.drawPixmap(x, r.top() + 2, tp); continue; }
                const int f = filmstripFrame(c, (x + w / 2.0 - x0) / pps, mi >= 0 ? lib->at(mi).dur : 0);
                const qreal d = film.devicePixelRatio();
                p.drawPixmap(QRectF(x, r.top() + 2, tw, th), film, QRectF(f * tw * d, 0, tw * d, th * d));
            }
            p.fillRect(r, theme::withAlpha(Qt::black, 40));
        }
        if (const int mi = c.still ? -1 : lib->indexOf(c.path); mi >= 0 && (c.kind == ClipKind::Video || c.kind == ClipKind::Audio)) {
            const std::vector<float>& pk = lib->at(mi).peaks;
            const bool audio = c.kind == ClipKind::Audio;
            const int mid = audio ? r.top() + (r.height() - 14) / 2 + 2 : r.top() + r.height() * 3 / 4;
            const int amp = audio ? (r.height() - 14) / 2 - 3 : r.height() / 4 - 1;
            const int xa = std::max(r.left() + 1, HDR), xb = std::min(r.right(), width());
            if (!pk.empty() && !audio) p.fillRect(QRect(xa, r.top() + r.height() / 2, xb - xa, r.height() / 2 - 1), theme::withAlpha(theme::bg0, 110));
            p.setPen(theme::withAlpha(theme::t0, 190));
            std::vector<QLine> bars;
            for (int x = xa; x < xb && !pk.empty(); ++x) {
                const double at = c.start + xToT(x) - sx, a = c.origAt(at), b = c.origAt(at + 1 / pps), s = std::min(a, b), span = std::abs(b - a);
                const int i0 = std::max(0, int(s * 100)), i1 = std::min(int(pk.size()) - 1, int((s + span) * 100));
                float m = 0;
                for (int k = i0; k <= i1; k += std::max(1, (i1 - i0) / 8)) m = std::max(m, pk[k]);   // at most ~9 reads per pixel
                const int h = int(std::sqrt(m) * amp);   // sqrt: quiet audio stays visible
                bars.emplace_back(x, mid - h, x, mid + h + 1);
            }
            p.drawLines(bars.data(), int(bars.size()));              // one batch; antialiased so bars stay even at any scale
        }
        const QString words = c.kind == ClipKind::Text ? c.text : c.kind == ClipKind::Adjust ? "Adjustment" : c.kind == ClipKind::Compound ? "Compound clip" : "";
        if (!words.isEmpty() && r.width() > 20) {
            QFont f = normal;
            f.setBold(true);
            f.setPixelSize(15);
            p.setFont(f);
            p.setPen(theme::t0);
            p.drawText(r.adjusted(8, 4, -8, -16), Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(words, Qt::ElideRight, r.width() - 16));
            p.setFont(normal);
        }
        p.fillRect(QRect(r.left(), r.top(), r.width(), 2), kc.lighter(170));   // kind bar
        if (c.anim.in != Anim::None || c.anim.out != Anim::None) {            // in / out animation: a thin ramp at that edge
            double ain, aout;
            animSpans(c, &ain, &aout);
            p.setPen(Qt::NoPen);
            p.setBrush(theme::withAlpha(theme::accent, 130));
            const double y = r.top() + 3, hh = 6, wi = ain * pps, wo = aout * pps;
            if (wi > 0) p.drawPolygon(QPolygonF({{x0, y + hh}, {x0 + wi, y}, {x0 + wi, y + hh}}));
            if (wo > 0) p.drawPolygon(QPolygonF({{x1 - wo, y}, {x1, y + hh}, {x1 - wo, y + hh}}));
        }
        if (r.width() > 40) {
            QLinearGradient g(0, r.bottom() - 20, 0, r.bottom());
            g.setColorAt(0, theme::withAlpha(Qt::black, 0));
            g.setColorAt(1, theme::withAlpha(Qt::black, 120));
            p.fillRect(QRect(r.left(), r.bottom() - 20, r.width(), 21), g);
            const QString label = p.fontMetrics().elidedText((c.kind == ClipKind::Text ? "Text" : c.nested ? QString("%1 clips").arg(c.nested->clips.size()) : QFileInfo(c.path).fileName()) + "  " + fmtTime(c.length()),
                                                             Qt::ElideRight, r.width() - 10);
            const QRect lr = r.adjusted(5, 0, -5, -2);
            p.setPen(theme::withAlpha(Qt::black, 150));
            p.drawText(lr.translated(1, 1), Qt::AlignLeft | Qt::AlignBottom, label);   // soft shadow
            p.setPen(theme::t0);
            p.drawText(lr, Qt::AlignLeft | Qt::AlignBottom, label);
        }
        QStringList tags;                             // badges, top right
        if (!c.curve.empty()) tags << "curve";
        if (!c.still && c.speed != 1) tags << QString::number(c.speed, 'g', 3) + "x";
        if (c.reversed && !c.still) {
            const ReverseState rs = lib->reverseState(c);
            tags << (rs == ReverseState::Ready ? "↺" : rs == ReverseState::Failed ? "↺ failed" : "↺ Reversing…");
        }
        if (!c.fx.isIdentity() || !c.color.isIdentity()) tags << "fx";
        p.setFont(small);
        int bx = r.right() - 4;
        for (const QString& tag : tags) {
            const int w = p.fontMetrics().horizontalAdvance(tag) + 8;
            if (bx - w < r.left() + 4) break;
            const QRect b(bx - w, r.top() + 5, w, 13);
            p.setPen(Qt::NoPen);
            p.setBrush(theme::withAlpha(theme::bg0, 190));
            p.drawRoundedRect(b, 3, 3);
            p.setPen(theme::t0);
            p.drawText(b, Qt::AlignCenter, tag);
            bx -= w + 3;
        }
        p.setFont(normal);
        if (hot) p.fillRect(r, theme::withAlpha(Qt::white, 22));
        p.restore();

        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(isSel ? theme::accent : theme::withAlpha(theme::bg0, 200), isSel ? 2 : 1));
        p.drawRoundedRect(QRectF(r).adjusted(isSel ? 1 : 0.5, isSel ? 1 : 0.5, isSel ? -1 : -0.5, isSel ? -1 : -0.5), 4, 4);
        if ((hot || isSel) && !locked && r.width() > 24) {      // trim handles
            for (int side = 0; side < 2; ++side) {
                const QRectF hr(side ? r.right() - 6 : r.left() + 2, r.top() + 8, 5, r.height() - 16);
                p.setPen(Qt::NoPen);
                p.setBrush(isSel ? theme::accent : theme::withAlpha(theme::t0, 200));
                p.drawRoundedRect(hr, 2, 2);
                p.setPen(theme::withAlpha(theme::bg0, 190));
                p.drawLine(QPointF(hr.center().x(), hr.top() + 8), QPointF(hr.center().x(), hr.bottom() - 8));
            }
        }
        if (int(i) == sel) {                          // keyframe diamonds
            p.setPen(theme::bg0);
            p.setBrush(theme::accent);
            for (const Keyframe& k : c.keys) {
                if (k.t > c.length()) continue;
                const QPoint m = keyPos(sx, k, c.track);
                p.drawPolygon(QPolygon({m + QPoint(0, -6), m + QPoint(6, 0), m + QPoint(0, 6), m + QPoint(-6, 0)}));
            }
        }
        if (locked && r.width() > 24) {
            p.setPen(Qt::NoPen);
            p.setBrush(theme::withAlpha(theme::bg0, 190));
            p.drawRoundedRect(QRect(r.left() + 5, r.top() + 5, 16, 16), 3, 3);
            theme::icon("lock").paint(&p, QRect(r.left() + 7, r.top() + 7, 12, 12));
        }
        if (c.transition != Transition::None && tl->prevAdjacent(int(i)) >= 0) {   // bowtie on the cut
            int cx = int(x0), cy = r.center().y();
            p.setPen(theme::bg0);
            p.setBrush(theme::t0);
            p.drawPolygon(QPolygon({QPoint(cx - 6, cy - 6), QPoint(cx, cy), QPoint(cx - 6, cy + 6)}));
            p.drawPolygon(QPolygon({QPoint(cx + 6, cy - 6), QPoint(cx, cy), QPoint(cx + 6, cy + 6)}));
        }
    }

    if (!band.isNull()) {
        p.setPen(theme::accent);
        p.setBrush(theme::withAlpha(theme::accent, 40));
        p.drawRect(band);
    }
    p.setClipping(false);

    // ruler: pick a tick step that keeps labels ~80px apart
    static const double steps[] = {0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800};
    double step = steps[std::size(steps) - 1];
    for (double s : steps) if (s * pps >= 80) { step = s; break; }
    p.fillRect(0, 0, width(), R, theme::bg1);
    if (hasRange()) {                             // the in / out range
        const auto [a, b] = range();
        const double xa = tToX(a), xb = tToX(b);
        p.fillRect(QRectF(xa, 0, xb - xa, R), theme::withAlpha(theme::accent, 70));
        p.fillRect(QRectF(xa, 0, 2, R), theme::accent);
        p.fillRect(QRectF(xb - 2, 0, 2, R), theme::accent);
    }
    p.setPen(theme::t1);
    for (double t = std::floor(xToT(HDR) / step) * step; tToX(t) < width(); t += step) {
        int x = int(tToX(t));
        p.fillRect(x, R - 8, 1, 8, theme::t2);
        p.drawText(x + 4, R - 10, fmtTime(t));
    }

    // markers; the playhead (a 1 px pole on a whole pixel, a pin on top) is drawn over this in paintEvent
    for (const Marker& m : tl->markers) {
        const QColor color = theme::markerColors[m.color % std::size(theme::markerColors)];
        const int x = int(tToX(m.t));
        if (x < HDR || x > width()) continue;
        p.fillRect(x, R, 1, height() - R, theme::withAlpha(color, 50));
        p.fillRect(x, R - 17, 1, 17, color);
        QPainterPath flag;
        flag.addPolygon(QPolygonF({{x + 1.0, R - 17.0}, {x + 11.0, R - 17.0}, {x + 8.0, R - 12.5}, {x + 11.0, R - 8.0}, {x + 1.0, R - 8.0}}));
        p.fillPath(flag, color);
    }

    // header column, drawn last so it stays fixed over scrolled content
    p.fillRect(0, 0, HDR, height(), theme::bg1);
    p.fillRect(HDR - 1, 0, 1, height(), theme::bg3);
    p.setClipRect(0, R, HDR, height() - R);
    for (int tr : ord) {
        const Track& t = tl->tracks[tr];
        const int y = rowY(tr);
        const bool main = tr == 0;
        if (main) {
            p.fillRect(QRect(0, y + 1, HDR - 1, H - 2), theme::bg2);
            p.fillRect(QRect(0, y + 1, 3, H - 2), theme::accent);
        }
        theme::icon(t.kind == TrackKind::Visual ? "media" : "detach").paint(&p, QRect(8, y + 6, 14, 14), Qt::AlignCenter, main ? QIcon::Active : QIcon::Normal);
        QFont f = normal;
        f.setBold(main);
        p.setFont(f);
        p.setPen(main ? theme::t0 : theme::t1);
        p.drawText(QRect(27, y + 4, HDR - 33, 18), Qt::AlignLeft | Qt::AlignVCenter, trackName(tr));
        p.setFont(normal);
        const bool flags[] = {t.muted, t.hidden, t.locked};
        for (int k = 0; k < 3; ++k) {
            if (k == 1 && t.kind != TrackKind::Visual) continue;
            const QRect b = headerButton(tr, k);
            const bool hov = hoverTrack == tr && hoverBtn == k, on = flags[k];
            if (hov) { p.setPen(Qt::NoPen); p.setBrush(theme::bg3); p.drawRoundedRect(b, 4, 4); }
            const QRect ir(b.center().x() - 7, b.center().y() - 7, 14, 14);
            p.setOpacity(on && k != 2 ? 0.45 : k == 2 && !on && !hov ? 0.6 : 1);   // off = dimmed; an open lock rests quietly
            const char* name = k == 0 ? "volume" : k == 1 ? (on ? "eye-off" : "eye") : (on ? "lock" : "unlock");
            theme::icon(name).paint(&p, ir, Qt::AlignCenter, hov ? QIcon::Active : QIcon::Normal, k == 2 && on ? QIcon::On : QIcon::Off);
            if (k == 0 && on) {                       // crossed out
                p.setPen(QPen(theme::t1, 1.5, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(ir.left() + 1, ir.bottom() - 1, ir.right() - 1, ir.top() + 1);
            }
            p.setOpacity(1);
        }
    }
    for (int k = 0; k < 2; ++k) {
        p.setPen(Qt::NoPen);
        p.setBrush(theme::bg3);
        p.drawRoundedRect(addButton(k), 4, 4);
        p.setPen(theme::t0);
        p.drawText(addButton(k), Qt::AlignCenter, k ? "+ Audio track" : "+ Video track");
    }
}

// ---- mouse ----

void TimelineView::headerClick(QPointF pos) {
    for (int k = 0; k < 2; ++k)
        if (addButton(k).contains(pos.toPoint())) { addTrack(k ? TrackKind::Audio : TrackKind::Visual); return; }
    int tr = trackAtY(int(pos.y()));
    if (tr < 0) return;
    for (int k = 0; k < 3; ++k) if (headerButton(tr, k).contains(pos.toPoint())) { toggleTrack(tr, k); return; }
}

void TimelineView::headerMenu(QMouseEvent* e) {
    int tr = trackAtY(int(e->position().y()));
    if (tr < 0) return;
    QMenu m;
    QAction* del = m.addAction("Delete track");
    bool empty = tr > 0 && std::none_of(tl->clips.begin(), tl->clips.end(), [tr](const Clip& c) { return c.track == tr; });
    del->setEnabled(empty);
    if (m.exec(e->globalPosition().toPoint()) == del) deleteTrack(tr);
}

void TimelineView::mousePressEvent(QMouseEvent* e) {
    QPointF pos = e->position();
    setAxis(-1);
    if (e->button() == Qt::RightButton) {
        if (pos.x() < HDR) headerMenu(e);
        else if (int m = pos.y() < R ? markerAt(pos.x()) : -1; m >= 0) {
            Timeline b = *tl;
            tl->markers.erase(tl->markers.begin() + m);
            finish(b);
        } else if (const int tr = trackAtY(int(pos.y())); tr >= 0 && !tl->tracks[tr].locked) {
            const int hit = clipAtPos(tr, pos.x());
            if (hit < 0) return;
            setSel(std::binary_search(selv.begin(), selv.end(), hit) ? selv : std::vector<int>{hit}, hit);
            emit clipMenuRequested(e->globalPosition().toPoint());
        }
        return;
    }
    if (e->button() != Qt::LeftButton) return;
    if (pos.x() < HDR) { headerClick(pos); return; }
    if (pos.y() < R) {
        if (int m = markerAt(pos.x()); m >= 0) { ph = tl->markers[m].t; update(); emit seekRequested(ph, true); return; }
        drag = Scrub; scrubTo(pos.x(), false); return;
    }

    if (const double kt = keyTimeAt(pos.toPoint()); kt >= 0) { ph = kt; update(); emit seekRequested(ph, true); return; }
    int tr = trackAtY(int(pos.y()));
    const int hit = tr >= 0 && !tl->tracks[tr].locked ? clipAtPos(tr, pos.x()) : -1;
    if (bladeOn) {                                // blade: a click on a clip cuts it there, nothing else
        if (hit >= 0) {
            Timeline b = *tl;
            if (tl->splitLinked(hit, snap(xToT(pos.x())))) finish(b);
            else theme::toast(window(), "Too close to the clip edge");
        }
        return;
    }
    const bool ctrl = e->modifiers() & Qt::ControlModifier;
    if (hit < 0) {                                // empty area: rubber band, or a plain click that seeks
        bandBase = ctrl ? selv : std::vector<int>{};
        if (!ctrl) setSel({});
        drag = Band;
        bandFrom = pos.toPoint();
        band = QRect(bandFrom, bandFrom);
        return;
    }
    if (ctrl) {
        std::vector<int> v = selv;
        if (std::binary_search(v.begin(), v.end(), hit)) {
            const std::vector<int> off = withGroups({hit});
            v.erase(std::remove_if(v.begin(), v.end(), [&](int i) { return std::binary_search(off.begin(), off.end(), i); }), v.end());
        } else v.push_back(hit);
        setSel(v, hit);
        return;
    }
    if (!std::binary_search(selv.begin(), selv.end(), hit)) setSel({hit});
    else setSel(selv, hit);                       // pressing inside a group keeps the group

    orig = tl->clips[hit];
    prim = hit;
    before = *tl;
    changed = false;
    double x0 = tToX(orig.start), x1 = tToX(orig.end());
    drag = pos.x() - x0 < 7 ? TrimL : x1 - pos.x() < 7 ? TrimR : Move;
    if (drag != Move) setSel({hit});
    dragIds = selv;
    if (drag != Move)                             // partners from the same file that share the edge are trimmed with it
        dragIds.erase(std::remove_if(dragIds.begin(), dragIds.end(), [&](int i) {
            const Clip& c = tl->clips[i];
            return i != hit && (c.path.isEmpty() || c.path != orig.path ||
                                std::abs(drag == TrimL ? c.start - orig.start : c.end() - orig.end()) > 1e-6);
        }), dragIds.end());
    picked = dragIds.size();
    ride = tl->riders(tl->starts());
    if (drag == Move) dragIds = withRiders(std::move(dragIds), ride);
    origs.clear();
    for (int i : dragIds) origs.push_back(tl->clips[i]);
    grabOff = xToT(pos.x()) - orig.start;
    update();
}

void TimelineView::mouseDoubleClickEvent(QMouseEvent* e) {
    const QPointF pos = e->position();
    const int hit = e->button() == Qt::LeftButton && !bladeOn && pos.x() >= HDR && pos.y() >= R ? clipAtPos(trackAtY(int(pos.y())), pos.x()) : -1;
    if (hit >= 0 && tl->clips[hit].nested) emit compoundOpened(hit);
    else mousePressEvent(e);
}

void TimelineView::mouseMoveEvent(QMouseEvent* e) {
    QPointF pos = e->position();
    if (drag == Scrub) { scrubTo(pos.x(), false); return; }
    if (drag == Band) {
        band = QRect(bandFrom, pos.toPoint()).normalized();
        std::vector<int> v = bandBase;
        for (size_t i = 0; i < tl->clips.size(); ++i) {
            const Clip& c = tl->clips[i];
            if (tl->tracks[c.track].locked) continue;
            QRect r(int(tToX(c.start)), rowY(c.track) + 5, std::max(2, int(tToX(c.end()) - tToX(c.start))), H - 10);
            if (r.intersects(band)) v.push_back(int(i));
        }
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
        if (v != selv) setSel(v);
        update();
        return;
    }
    if (axisOn) setAxis(drag == None && pos.x() >= HDR && xToT(pos.x()) <= tl->duration() ? xToT(pos.x()) : -1);
    if (drag == None) {
        const int tr = trackAtY(int(pos.y()));
        const bool body = tr >= 0 && pos.x() >= HDR && !tl->tracks[tr].locked;
        const int hit = body ? clipAtPos(tr, pos.x()) : -1;
        int btn = -1;
        for (int k = 0; k < 3 && tr >= 0 && pos.x() < HDR; ++k)
            if (headerButton(tr, k).contains(pos.toPoint()) && !(k == 1 && tl->tracks[tr].kind != TrackKind::Visual)) btn = k;
        setHover(hit, btn >= 0 ? tr : -1, btn);
        bool edge = false;
        for (const Clip& c : tl->clips)
            if (body && c.track == tr && (std::abs(pos.x() - tToX(c.start)) < 7 || std::abs(pos.x() - tToX(c.end())) < 7)) edge = true;
        if (bladeOn) setCursor(btn >= 0 || pos.x() < HDR ? QCursor(Qt::ArrowCursor) : bladeCursor());
        else setCursor(edge ? Qt::SizeHorCursor : btn >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        return;
    }
    if (std::any_of(dragIds.begin(), dragIds.end(), [this](int i) { return i >= int(tl->clips.size()); })) { drag = None; return; }

    double t = xToT(pos.x());
    if (drag == Move) {
        double s = std::max(0.0, t - grabOff), len = orig.length();
        double s2 = snap(s);
        s = s2 != s ? s2 : snap(s + len) - len;
        double lo = 1e18;
        for (const Clip& o : origs) lo = std::min(lo, o.start);
        double dt = std::max(s - orig.start, -lo);   // the group keeps its offsets and stays right of 0
        for (size_t k = 0; k < dragIds.size(); ++k) tl->clips[dragIds[k]].start = origs[k].start + dt;
        if (picked == 1 || oneGroup()) {     // track change only for the pressed clip, kind must fit
            Clip& c = tl->clips[prim];
            int tr = trackAtY(int(pos.y()));
            bool ok = tr >= 0 && !tl->tracks[tr].locked && (tl->tracks[tr].kind == TrackKind::Visual) == c.visual();
            c.track = ok ? tr : orig.track;
            if (orig.track == 0 && c.track != 0)     // off Main: what rode on it stays behind
                for (size_t k = picked; k < dragIds.size(); ++k) tl->clips[dragIds[k]].start = origs[k].start;
        }
    } else for (size_t k = 0; k < dragIds.size(); ++k) {
        Clip c = origs[k];
        c.moveEdge(snap(t), drag == TrimL);
        tl->clips[dragIds[k]] = c;
    }
    changed = true;
    update();
}

void TimelineView::setHover(int clip, int trackBtn, int btn) {
    if (clip == hoverClip && trackBtn == hoverTrack && btn == hoverBtn) return;
    hoverClip = clip; hoverTrack = trackBtn; hoverBtn = btn;
    update();
}

void TimelineView::leaveEvent(QEvent*) { setHover(-1, -1, -1); setAxis(-1); }

void TimelineView::mouseReleaseEvent(QMouseEvent* e) {
    if (drag == Scrub) scrubTo(e->position().x(), true);
    else if (drag == Band) {
        if (band.width() < 4 && band.height() < 4) scrubTo(e->position().x(), true);   // a click, not a band
        band = QRect();
        update();
    } else if (drag != None && changed) {
        std::set<int> onMain;                     // groups dragged along Main: packing places their partners
        const std::vector<int> own(dragIds.begin(), dragIds.begin() + picked), riding(dragIds.begin() + picked, dragIds.end());
        for (int i : own) if (tl->magnetMain && tl->clips[i].track == 0 && tl->clips[i].group) onMain.insert(tl->clips[i].group);
        for (int i : own) if (ride[i] >= 0 && std::find(own.begin(), own.end(), ride[i]) == own.end()) ride[i] = -1;   // dragged away from its Main clip
        bool bad = false;
        for (int i : own) {
            const Clip& c = tl->clips[i];
            bad |= !(tl->magnetMain && c.track == 0) && !onMain.count(c.group) && tl->overlaps(c.track, c.start, c.end(), i);   // no overlaps on one track; Main reorders instead
        }
        if (bad) for (size_t k = 0; k < dragIds.size(); ++k) tl->clips[dragIds[k]] = origs[k];
        else {
            if (tl->magnetMain) {
                std::vector<double> from;
                for (const Clip& c : tl->clips) from.push_back(c.start);
                const bool trimMain = drag != Move && std::any_of(dragIds.begin(), dragIds.end(), [this](int i) { return tl->clips[i].track == 0; });
                if (trimMain) for (size_t k = 0; k < dragIds.size(); ++k) tl->clips[dragIds[k]].start = origs[k].start;   // its place in the row
                packAndGlide(from, drag != Move, &ride);
            }
            tl->settle(riding);
            if (samePlaces(*tl, before)) *tl = std::move(before);   // without the rounding differences
            else if (commit) commit(std::move(before));
            fitRows();                            // a partner may have got a new track
        }
        emit edited();
        update();
    } else if (drag == Move && selv.size() > 1) {
        setSel({prim});                           // a click on a group member selects just it
    }
    drag = None;
    dragIds.clear();
}

void TimelineView::wheelEvent(QWheelEvent* e) {
    if (e->modifiers() & Qt::ControlModifier) {
        zoomAt(std::pow(1.0015, e->angleDelta().y()), e->position().x());
    } else if (const int d = e->angleDelta().x() ? e->angleDelta().x() : e->angleDelta().y();
               !e->angleDelta().x() && !(e->modifiers() & (Qt::AltModifier | Qt::ShiftModifier)) && rows->maximum() > 0) {
        rows->setValue(rows->value() - d * H / 120);   // one notch = one track
    } else {
        scrollAnim.stop();
        scroll = std::max(0.0, scroll - d);
        update();
    }
}

int TimelineView::clipAtPos(int track, double x) const {
    for (int i = int(tl->clips.size()) - 1; i >= 0 && track >= 0; --i) {
        const Clip& c = tl->clips[i];
        if (c.track == track && x >= tToX(c.start) && x <= tToX(c.end())) return i;
    }
    return -1;
}

static const char* const kPresetTypes[] = {"text", "transition", "effect", "anim"};
static QString presetMime(const char* type) { return QString("application/x-framedeck-") + type; }
static const char* presetTypeOf(const QMimeData* m) {
    for (const char* t : kPresetTypes) if (m->hasFormat(presetMime(t))) return t;
    return nullptr;
}

void TimelineView::dragEnterEvent(QDragEnterEvent* e) { dragMoveEvent(e); }

void TimelineView::dragMoveEvent(QDragMoveEvent* e) {
    const char* type = presetTypeOf(e->mimeData());
    if (!type && !e->mimeData()->hasFormat(kMime) && !e->mimeData()->hasUrls()) return;
    const int hot = type && QByteArray(type) != "text"   // transition / effect: light the target clip
        ? clipAtPos(trackAtY(int(e->position().y())), e->position().x()) : -1;
    if (hot != dropHot) { dropHot = hot; update(); }
    e->acceptProposedAction();
}

void TimelineView::dropEvent(QDropEvent* e) {
    dropHot = -1;
    update();
    if (const char* type = presetTypeOf(e->mimeData())) {
        const QPointF p = e->position();
        const int hit = p.x() < HDR ? -1 : clipAtPos(trackAtY(int(p.y())), p.x());
        emit presetDropped(type, e->mimeData()->data(presetMime(type)).toInt(), hit, std::max(0.0, xToT(p.x())));
        e->acceptProposedAction();
        return;
    }
    if (!e->mimeData()->hasFormat(kMime)) {
        QStringList paths;
        for (const QUrl& u : e->mimeData()->urls()) if (u.isLocalFile()) paths << u.toLocalFile();
        emit filesDropped(paths);
        e->acceptProposedAction();
        return;
    }
    double t = std::max(0.0, xToT(e->position().x()));
    int tr = std::max(0, trackAtY(int(e->position().y())));
    Timeline old = *tl;
    bool added = false;
    const double dropT = t;
    const size_t n0 = tl->clips.size();
    const bool insert = tl->magnetMain && tr == 0;     // Main: insert before the first clip whose middle is right of the cursor
    if (insert) {
        t = tl->trackEnd(0);
        for (const Clip& c : tl->clips) if (c.track == 0 && c.start + c.length() / 2 > dropT) t = std::min(t, c.start);
    }
    const double ins = t;
    for (const QByteArray& id : e->mimeData()->data(kMime).split(',')) {
        int i = id.toInt();
        if (i < 0 || i >= lib->count() || !lib->at(i).ready) continue;
        const Media& m = lib->at(i);
        const int dest = m.kind == ClipKind::Audio ? tl->firstTrack(TrackKind::Audio) : tr;   // audio never on a visual row
        if (dest < 0 || !addClip(Clip::media(m.kind, m.path, m.dur, t, dest))) continue;      // wrong row kind or locked track
        t = tl->clips.back().end();
        added = true;
    }
    if (added) {
        std::vector<double> from;
        for (const Clip& c : tl->clips) from.push_back(c.start);
        if (insert) {
            double len = 0;
            for (size_t k = n0; k < tl->clips.size(); ++k) if (tl->clips[k].track == 0) { len += tl->clips[k].length(); from[k] = dropT; }
            const std::vector<double> was = tl->starts();
            const std::vector<int> on = tl->riders(was, n0);
            for (size_t k = 0; k < n0; ++k) if (tl->clips[k].track == 0 && tl->clips[k].start >= ins - 1e-6) tl->clips[k].start += len;
            tl->syncGroups(was, on);
        }
        if (tl->magnetMain) packAndGlide(from);
        finish(old);
    }
    e->acceptProposedAction();
}
