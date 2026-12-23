#include "subtitles.h"
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <cmath>

std::vector<Subtitle> parseSrt(const QString& srt) {
    static const QRegularExpression time(R"((\d+):(\d+):(\d+)[,.](\d{1,3})\s*-->\s*(\d+):(\d+):(\d+)[,.](\d{1,3}))");
    static const QRegularExpression tag(R"(</?[a-zA-Z][^>]*>|\{\\[^}]*\})");
    std::vector<Subtitle> out;
    const QStringList lines = QString(srt).remove(QChar(0xFEFF)).replace("\r\n", "\n").replace('\r', '\n').split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const auto m = time.match(lines[i]);
        if (!m.hasMatch()) continue;
        const auto at = [&](int k) {
            return m.captured(k).toDouble() * 3600 + m.captured(k + 1).toDouble() * 60 + m.captured(k + 2).toDouble()
                 + m.captured(k + 3).leftJustified(3, '0').toDouble() / 1000;
        };
        QStringList text;
        while (i + 1 < lines.size() && !lines[i + 1].trimmed().isEmpty() && !time.match(lines[i + 1]).hasMatch()) text << lines[++i].trimmed();
        // without an empty line between two entries, the number of the next one was read as text
        if (i + 1 < lines.size() && time.match(lines[i + 1]).hasMatch() && !text.isEmpty()) text.removeLast();
        const Subtitle s{at(1), at(5), text.join('\n').remove(tag).trimmed()};
        if (s.end > s.start && !s.text.isEmpty()) out.push_back(s);
    }
    std::stable_sort(out.begin(), out.end(), [](const Subtitle& a, const Subtitle& b) { return a.start < b.start; });
    return out;
}

QString toSrt(const Timeline& tl) {
    std::vector<const Clip*> clips;
    for (const Clip& c : tl.clips)
        if (c.kind == ClipKind::Text && c.enabled && !tl.tracks[c.track].hidden && !c.text.trimmed().isEmpty()) clips.push_back(&c);
    std::stable_sort(clips.begin(), clips.end(), [](const Clip* a, const Clip* b) { return a->start < b->start; });
    const auto stamp = [](double t) {
        const qint64 ms = std::llround(t * 1000);
        return QString("%1:%2:%3,%4").arg(ms / 3600000, 2, 10, QChar('0')).arg(ms / 60000 % 60, 2, 10, QChar('0'))
                                     .arg(ms / 1000 % 60, 2, 10, QChar('0')).arg(ms % 1000, 3, 10, QChar('0'));
    };
    static const QRegularExpression blank(R"(\n\s*\n)");   // an empty line would end the entry
    QString out;
    for (size_t i = 0; i < clips.size(); ++i)
        out += QString("%1\n%2 --> %3\n").arg(i + 1).arg(stamp(clips[i]->start), stamp(clips[i]->end()))
             + clips[i]->text.trimmed().replace(blank, "\n") + "\n\n";
    return out;
}

int addSubtitles(Timeline& tl, const std::vector<Subtitle>& subs, const TextStyle& style, double y) {
    const int first = tl.trackCount();
    std::vector<double> free;                         // end of the last clip on each new track
    for (const Subtitle& s : subs) {
        size_t k = 0;
        while (k < free.size() && free[k] > s.start + 1e-6) ++k;
        if (k == free.size()) { free.push_back(0); tl.tracks.push_back(Track{TrackKind::Visual}); }
        free[k] = s.end;
        Clip c;
        c.kind = ClipKind::Text;
        c.still = true;
        c.text = s.text;
        c.style = style;
        c.tf.y = y;
        c.start = s.start;
        c.out = s.end - s.start;
        c.track = first + int(k);
        tl.clips.push_back(c);
    }
    return int(subs.size());
}
