#include "timeline.h"
#include "library.h"
#include "theme.h"
#include <QFileInfo>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <iterator>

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
        default: return theme::clipText;
    }
}

TimelineView::TimelineView(Timeline* tl, MediaLibrary* lib, QWidget* parent)
    : QWidget(parent), tl(tl), lib(lib) {
    setAcceptDrops(true);
    setMouseTracking(true);
    setFocusPolicy(Qt::ClickFocus);
    setMinimumHeight(R + H * tl->trackCount() + 56);
}

void TimelineView::setPlayhead(double t, bool follow) {
    ph = t;
    if (follow && (tToX(t) > width() - 40 || tToX(t) < HDR)) scroll = std::max(0.0, t * pps - 40);
    update();
}

void TimelineView::zoomToFit() {
    double d = tl->duration();
    if (d > 0) pps = std::clamp((width() - HDR - 60) / d, kMinZoom, kMaxZoom);
    scroll = 0;
    update();
    emit zoomChanged(pps);
}

void TimelineView::zoomAt(double factor, double x) {
    double tAt = xToT(x);
    pps = std::clamp(pps * factor, kMinZoom, kMaxZoom);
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

int TimelineView::rowY(int track) const {
    auto o = order();
    return R + int(std::find(o.begin(), o.end(), track) - o.begin()) * H;
}

int TimelineView::trackAtY(int y) const {
    if (y < R) return -1;
    auto o = order();
    size_t row = size_t(y - R) / H;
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
QRect TimelineView::addButton(int k) const { return QRect(6, R + tl->trackCount() * H + 4 + k * 24, HDR - 12, 20); }

int TimelineView::markerAt(double x) const {
    for (size_t i = 0; i < tl->markers.size(); ++i)
        if (std::abs(tToX(tl->markers[i]) - x) < 6) return int(i);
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
    for (double m : tl->markers) test(m);
    for (size_t i = 0; i < tl->clips.size(); ++i)
        if (std::find(dragIds.begin(), dragIds.end(), int(i)) == dragIds.end()) { test(tl->clips[i].start); test(tl->clips[i].end()); }
    return best;
}

void TimelineView::scrubTo(double x, bool exact) {
    ph = std::max(0.0, xToT(x));
    update();
    emit seekRequested(ph, exact);
}

void TimelineView::setSel(std::vector<int> v, int primary) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    selv = std::move(v);
    sel = std::binary_search(selv.begin(), selv.end(), primary) ? primary : selv.empty() ? -1 : selv.back();
    setMinimumHeight(R + H * tl->trackCount() + 56);   // an undo may have changed the track count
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
    setMinimumHeight(R + H * tl->trackCount() + 56);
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
    setSel({});
    finish(b);
}

void TimelineView::rippleDeleteSelected() {
    std::vector<int> ids = editable();
    if (ids.empty()) return;
    Timeline b = *tl;
    for (auto it = ids.rbegin(); it != ids.rend(); ++it) tl->rippleDelete(*it);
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
    if (tl->overlaps(c.track, c.start, c.end(), -1)) c.start = tl->trackEnd(c.track);
    tl->clips.push_back(c);
    return true;
}

void TimelineView::paste() {
    if (clipboard.empty()) return;
    Timeline b = *tl;
    size_t first = tl->clips.size();
    for (Clip c : clipboard) { c.start += ph; addClip(c); }
    if (tl->clips.size() == first) return;
    std::vector<int> added;
    for (size_t i = first; i < tl->clips.size(); ++i) added.push_back(int(i));
    setSel(added);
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
    std::vector<int> added;
    for (size_t i = first; i < tl->clips.size(); ++i) added.push_back(int(i));
    setSel(added);
    finish(b);
}

void TimelineView::addMarker() {
    for (double m : tl->markers) if (std::abs(m - ph) < 1e-3) return;
    Timeline b = *tl;
    tl->markers.push_back(ph);
    std::sort(tl->markers.begin(), tl->markers.end());
    finish(b);
}

void TimelineView::selectAll() {
    std::vector<int> all;
    for (size_t i = 0; i < tl->clips.size(); ++i) if (!tl->tracks[tl->clips[i].track].locked) all.push_back(int(i));
    setSel(all);
}

QPixmap TimelineView::thumbFor(const QString& path, int h) {
    auto it = thumbs.find(path);
    if (it != thumbs.end() && it->height() == h) return *it;
    int i = lib->indexOf(path);
    if (i < 0 || lib->at(i).thumb.isNull()) return {};
    QPixmap p = QPixmap::fromImage(lib->at(i).thumb.scaledToHeight(h, Qt::SmoothTransformation));
    thumbs.insert(path, p);
    return p;
}

// ---- painting ----

void TimelineView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), theme::bg0);
    const std::vector<int> ord = order();

    // ruler: pick a tick step that keeps labels ~80px apart
    static const double steps[] = {0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800};
    double step = steps[std::size(steps) - 1];
    for (double s : steps) if (s * pps >= 80) { step = s; break; }
    p.fillRect(0, 0, width(), R, theme::bg1);
    p.setPen(theme::t1);
    for (double t = std::floor(xToT(HDR) / step) * step; tToX(t) < width(); t += step) {
        int x = int(tToX(t));
        p.drawLine(x, R - 8, x, R);
        p.drawText(x + 3, R - 10, fmtTime(t));
    }
    p.setPen(Qt::NoPen);
    p.setBrush(theme::warn);
    for (double m : tl->markers) {
        int x = int(tToX(m));
        p.drawRect(x, R - 14, 1, 14);
        p.drawPolygon(QPolygon({QPoint(x, R - 14), QPoint(x + 8, R - 10), QPoint(x, R - 6)}));
    }

    // track rows
    for (size_t row = 0; row < ord.size(); ++row) {
        int tr = ord[row];
        p.fillRect(QRect(0, rowY(tr) + 1, width(), H - 2), tr == 0 ? theme::bg2 : theme::bg1);
    }

    // clips (only the visible ones)
    for (size_t i = 0; i < tl->clips.size(); ++i) {
        const Clip& c = tl->clips[i];
        double x0 = tToX(c.start), x1 = tToX(c.end());
        if (x1 < HDR || x0 > width()) continue;
        QRect r(int(x0), rowY(c.track) + 5, std::max(2, int(x1) - int(x0)), H - 10);
        p.fillRect(r, kindColor(c.kind));
        QPixmap tp = c.kind == ClipKind::Video || c.kind == ClipKind::Image ? thumbFor(c.path, r.height() - 2) : QPixmap();
        if (!tp.isNull() && r.width() > 6) {
            p.save();
            p.setClipRect(r.adjusted(1, 1, -1, -1).intersected(rect()));
            int w = tp.width();
            int first = r.left() + std::max(0, -r.left() / w) * w;      // skip tiles left of the view
            for (int x = first; x < std::min(r.right(), width()); x += w) p.drawPixmap(x, r.top() + 1, tp);
            p.restore();
        }
        if (const int mi = c.still ? -1 : lib->indexOf(c.path); mi >= 0 && (c.kind == ClipKind::Video || c.kind == ClipKind::Audio)) {
            const std::vector<float>& pk = lib->at(mi).peaks;       // waveform in the lower half
            const int mid = r.top() + r.height() * 3 / 4, amp = r.height() / 4 - 1;
            const int xa = std::max(r.left() + 1, HDR), xb = std::min(r.right(), width());
            if (!pk.empty() && c.kind == ClipKind::Video) p.fillRect(QRect(xa, r.top() + r.height() / 2, xb - xa, r.height() / 2 - 1), theme::withAlpha(theme::bg0, 110));
            p.setPen(theme::withAlpha(theme::t0, 190));
            const double span = c.speed / pps;                       // source seconds per pixel
            for (int x = xa; x < xb && !pk.empty(); ++x) {
                const double s = c.in + (xToT(x) - c.start) * c.speed;
                const int i0 = std::max(0, int(s * 100)), i1 = std::min(int(pk.size()) - 1, int((s + span) * 100));
                float m = 0;
                for (int i = i0; i <= i1; i += std::max(1, (i1 - i0) / 8)) m = std::max(m, pk[i]);   // at most ~9 reads per pixel
                const int h = int(std::sqrt(m) * amp);   // sqrt: quiet audio stays visible
                p.drawLine(x, mid - h, x, mid + h);
            }
        }
        if (r.width() > 40) {
            p.fillRect(QRect(r.left(), r.bottom() - 15, r.width(), 16), theme::withAlpha(theme::bg0, 150));
            p.setPen(theme::t0);
            QString label = (c.kind == ClipKind::Text ? c.text : QFileInfo(c.path).fileName()) + "  " + fmtTime(c.length());
            p.drawText(r.adjusted(4, 0, -4, -2), Qt::AlignLeft | Qt::AlignBottom,
                       p.fontMetrics().elidedText(label, Qt::ElideRight, r.width() - 8));
        }
        bool isSel = std::binary_search(selv.begin(), selv.end(), int(i)) || int(i) == dropHot;
        p.setPen(QPen(isSel ? theme::accent : theme::bg0, isSel ? 2 : 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r.adjusted(0, 0, -1, -1));
        if (c.transition != Transition::None && tl->prevAdjacent(int(i)) >= 0) {   // bowtie on the cut
            int cx = int(x0), cy = r.center().y();
            p.setPen(theme::bg0);
            p.setBrush(theme::t0);
            p.drawPolygon(QPolygon({QPoint(cx - 6, cy - 6), QPoint(cx, cy), QPoint(cx - 6, cy + 6)}));
            p.drawPolygon(QPolygon({QPoint(cx + 6, cy - 6), QPoint(cx, cy), QPoint(cx + 6, cy + 6)}));
        }
    }
    for (int tr : ord)
        if (tl->tracks[tr].locked) p.fillRect(QRect(0, rowY(tr) + 1, width(), H - 2), theme::withAlpha(theme::t2, 140));

    if (!band.isNull()) {
        p.setPen(theme::accent);
        p.setBrush(theme::withAlpha(theme::accent, 40));
        p.drawRect(band);
    }

    // playhead
    int x = int(tToX(ph));
    p.setPen(QPen(theme::t0, 1));
    p.drawLine(x, 0, x, height());
    p.setBrush(theme::t0);
    p.drawPolygon(QPolygon({QPoint(x - 6, 0), QPoint(x + 6, 0), QPoint(x, 8)}));

    // header column, drawn last so it stays fixed over scrolled content
    p.fillRect(0, 0, HDR, height(), theme::bg1);
    p.setPen(theme::bg3);
    p.drawLine(HDR - 1, 0, HDR - 1, height());
    static const char* letters[] = {"M", "H", "L"};
    static const QColor onColor[] = {theme::warn, theme::accent, theme::danger};
    for (int tr : ord) {
        const Track& t = tl->tracks[tr];
        p.setPen(theme::t0);
        p.drawText(QRect(6, rowY(tr) + 4, HDR - 12, 16), Qt::AlignLeft | Qt::AlignVCenter, trackName(tr));
        bool on[] = {t.muted, t.hidden, t.locked};
        for (int k = 0; k < 3; ++k) {
            if (k == 1 && t.kind != TrackKind::Visual) continue;
            QRect b = headerButton(tr, k);
            p.fillRect(b, on[k] ? onColor[k] : theme::bg3);
            p.setPen(on[k] ? theme::bg0 : theme::t1);
            p.drawText(b, Qt::AlignCenter, letters[k]);
        }
    }
    for (int k = 0; k < 2; ++k) {
        p.fillRect(addButton(k), theme::bg3);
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
    if (e->button() == Qt::RightButton) {
        if (pos.x() < HDR) headerMenu(e);
        else if (int m = pos.y() < R ? markerAt(pos.x()) : -1; m >= 0) {
            Timeline b = *tl;
            tl->markers.erase(tl->markers.begin() + m);
            finish(b);
        }
        return;
    }
    if (e->button() != Qt::LeftButton) return;
    if (pos.x() < HDR) { headerClick(pos); return; }
    if (pos.y() < R) {
        if (int m = markerAt(pos.x()); m >= 0) { ph = tl->markers[m]; update(); emit seekRequested(ph, true); return; }
        drag = Scrub; scrubTo(pos.x(), false); return;
    }

    int tr = trackAtY(int(pos.y()));
    const int hit = tr >= 0 && !tl->tracks[tr].locked ? clipAtPos(tr, pos.x()) : -1;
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
        auto it = std::find(v.begin(), v.end(), hit);
        if (it != v.end()) v.erase(it); else v.push_back(hit);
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
    origs.clear();
    for (int i : dragIds) origs.push_back(tl->clips[i]);
    grabOff = xToT(pos.x()) - orig.start;
    update();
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
    if (drag == None) {
        int tr = trackAtY(int(pos.y()));
        bool edge = false;
        for (const Clip& c : tl->clips)
            if (c.track == tr && (std::abs(pos.x() - tToX(c.start)) < 7 || std::abs(pos.x() - tToX(c.end())) < 7)) edge = true;
        setCursor(edge && pos.y() >= R ? Qt::SizeHorCursor : Qt::ArrowCursor);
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
        if (dragIds.size() == 1) {                   // track change only for a single clip, kind must fit
            Clip& c = tl->clips[prim];
            int tr = trackAtY(int(pos.y()));
            bool ok = tr >= 0 && !tl->tracks[tr].locked && (tl->tracks[tr].kind == TrackKind::Visual) == c.visual();
            c.track = ok ? tr : orig.track;
        }
    } else if (drag == TrimL) {
        Clip& c = tl->clips[prim];
        double lo = std::max(0.0, orig.start - orig.in);
        double s = std::clamp(snap(t), lo, std::max(lo, orig.end() - 0.1));
        c.in = orig.in + (s - orig.start);
        c.start = s;
    } else if (drag == TrimR) {
        Clip& c = tl->clips[prim];
        double lo = orig.start + 0.1;
        double e2 = std::clamp(snap(t), lo, std::max(lo, orig.start + (orig.srcDur - orig.in)));
        c.out = orig.in + (e2 - orig.start);
    }
    changed = true;
    update();
}

void TimelineView::mouseReleaseEvent(QMouseEvent* e) {
    if (drag == Scrub) scrubTo(e->position().x(), true);
    else if (drag == Band) {
        if (band.width() < 4 && band.height() < 4) scrubTo(e->position().x(), true);   // a click, not a band
        band = QRect();
        update();
    } else if (drag != None && changed) {
        bool bad = false;
        for (int i : dragIds) {
            const Clip& c = tl->clips[i];
            bad |= tl->overlaps(c.track, c.start, c.end(), i);   // no overlaps on one track
        }
        if (bad) for (size_t k = 0; k < dragIds.size(); ++k) tl->clips[dragIds[k]] = origs[k];
        else if (commit) commit(std::move(before));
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
    } else {
        int d = e->angleDelta().x() ? e->angleDelta().x() : e->angleDelta().y();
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

static const char* const kPresetTypes[] = {"text", "transition", "effect"};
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
    for (const QByteArray& id : e->mimeData()->data(kMime).split(',')) {
        int i = id.toInt();
        if (i < 0 || i >= lib->count() || !lib->at(i).ready) continue;
        const Media& m = lib->at(i);
        const int dest = m.kind == ClipKind::Audio ? tl->firstTrack(TrackKind::Audio) : tr;   // audio never on a visual row
        if (dest < 0 || !addClip(Clip::media(m.kind, m.path, m.dur, t, dest))) continue;      // wrong row kind or locked track
        t = tl->clips.back().end();
        added = true;
    }
    if (added) finish(old);
    e->acceptProposedAction();
}
