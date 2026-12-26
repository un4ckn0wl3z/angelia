#include "page.h"

#include <QRegularExpression>

#include <algorithm>

namespace {

int middle(QVector<int> v)
{
    if (v.isEmpty())
        return 1;
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return std::max(1, v[v.size() / 2]);
}

int tall(const QVector<PageLine> &l)
{
    QVector<int> h;
    for (const PageLine &x : l)
        h << x.rect.height();
    return middle(h);
}

// the widest empty band across the lines: from → to along one axis; its middle, or -1
int widestGap(const QVector<PageLine> &lines, bool alongX, int least)
{
    QVector<std::pair<int, int>> spans;
    for (const PageLine &l : lines)
        spans.append(alongX ? std::pair(l.rect.left(), l.rect.right()) : std::pair(l.rect.top(), l.rect.bottom()));
    std::sort(spans.begin(), spans.end());
    int end = spans.first().second, best = least, at = -1;
    for (const auto &[a, b] : spans) {
        if (a - end >= best) {
            best = a - end + 1;
            at = (a + end) / 2;
        }
        end = std::max(end, b);
    }
    return at;
}

// between one line and the next, as a rule: some books set them far apart
int usualGap(const QVector<PageLine> &lines)
{
    QVector<std::pair<int, int>> spans;
    for (const PageLine &l : lines)
        spans.append({l.rect.top(), l.rect.bottom()});
    std::sort(spans.begin(), spans.end());
    QVector<int> gaps;
    int end = spans.first().second;
    for (const auto &[a, b] : spans) {
        if (a > end)
            gaps << a - end;
        end = std::max(end, b);
    }
    return gaps.size() < 3 ? 0 : middle(gaps); // too few to know
}

QString joined(const QString &a, const QString &b)
{
    if (a.isEmpty() || b.isEmpty())
        return a + b;
    static const QRegularExpression wide(QStringLiteral("[\\x{2018}-\\x{201d}\\x{2026}\\x{3000}-\\x{30ff}\\x{3400}-\\x{9fff}\\x{ff00}-\\x{ffef}\\x{0e00}-\\x{0e7f}]"));
    if (a.back() == u'-' && a.size() > 1 && a[a.size() - 2].isLetter() && b[0].isLower()) // a word cut in two
        return a.chopped(1) + b;
    const bool none = QString(a.back()).contains(wide) || QString(b[0]).contains(wide);
    return a + (none ? QString() : QStringLiteral(" ")) + b;
}

// one column with no empty bands in it
void column(QVector<PageLine> lines, QVector<Para> &out)
{
    std::sort(lines.begin(), lines.end(), [](const PageLine &a, const PageLine &b) { return a.rect.center().y() < b.rect.center().y(); });
    QVector<PageLine> rows; // pieces side by side made one
    for (qsizetype i = 0; i < lines.size();) {
        qsizetype e = i + 1;
        while (e < lines.size() && lines[e].rect.center().y() - lines[i].rect.center().y() < lines[i].rect.height() / 2)
            ++e;
        std::sort(lines.begin() + i, lines.begin() + e, [](const PageLine &a, const PageLine &b) { return a.rect.x() < b.rect.x(); });
        PageLine row = lines[i];
        for (++i; i < e; ++i) {
            row.text = joined(row.text, lines[i].text);
            row.rect |= lines[i].rect;
        }
        rows << row;
    }
    const int h = tall(rows);
    int left = rows.first().rect.left(), right = 0;
    for (const PageLine &r : rows) {
        left = std::min(left, r.rect.left());
        right = std::max(right, r.rect.right());
    }
    int indented = 0;
    for (const PageLine &r : rows)
        indented += r.rect.left() - left > h * 9 / 10;
    const bool mostly = indented * 2 > rows.size(); // set in from the left as a whole (a quote, a list): not each a paragraph
    for (qsizetype i = 0; i < rows.size(); ++i) {
        const QRect &r = rows[i].rect;
        const bool starts = i == 0 || (!mostly && r.left() - left > h * 9 / 10) || rows[i - 1].rect.right() < right - h * 3 ||
                            std::max(r.height(), rows[i - 1].rect.height()) * 10 > std::min(r.height(), rows[i - 1].rect.height()) * 15; // a heading
        if (starts) {
            out.append({r, rows[i].text, {}});
        } else {
            out.last().src = joined(out.last().src, rows[i].text);
            out.last().rect |= r;
        }
    }
}

// usual: the gap between lines in what this was cut from
void cut(const QVector<PageLine> &lines, QVector<Para> &out, int usual = 0)
{
    if (lines.isEmpty())
        return;
    const int h = tall(lines);
    if (const int own = usualGap(lines))
        usual = own;
    auto split = [&](int at, bool alongX) {
        QVector<PageLine> a, b;
        for (const PageLine &l : lines)
            ((alongX ? l.rect.center().x() : l.rect.center().y()) < at ? a : b) << l;
        cut(a, out, usual);
        cut(b, out, usual);
    };
    if (lines.size() > 1) {
        // columns of a page: only when both sides have several lines (else a number and its line come apart)
        if (const int x = widestGap(lines, true, h * 6 / 5); x >= 0) {
            const auto before = std::count_if(lines.begin(), lines.end(), [&](const PageLine &l) { return l.rect.center().x() < x; });
            if (before >= 3 && lines.size() - before >= 3) {
                split(x, true);
                return;
            }
        }
        if (const int y = widestGap(lines, false, std::max(h * 6 / 5, usual * 8 / 5)); y >= 0) {
            split(y, false);
            return;
        }
    }
    column(lines, out);
}

} // namespace

bool page::vertical(const QVector<PageLine> &lines)
{
    qint64 down = 0, across = 0;
    for (const PageLine &l : lines) {
        if (l.rect.height() * 2 > l.rect.width() * 3)
            down += l.text.size();
        else if (l.rect.width() * 2 > l.rect.height() * 3)
            across += l.text.size();
    }
    return down > across;
}

QVector<Para> page::paragraphs(QVector<PageLine> lines, const QSize &size)
{
    QVector<Para> out;
    lines.removeIf([](const PageLine &l) { return l.text.trimmed().isEmpty(); });
    const bool down = vertical(lines);
    // the page turned on its side: columns from right to left become lines from top to bottom
    if (down)
        for (PageLine &l : lines)
            l.rect = QRect(l.rect.top(), size.width() - 1 - l.rect.right(), l.rect.height(), l.rect.width());
    cut(lines, out);
    if (down)
        for (Para &p : out)
            p.rect = QRect(size.width() - 1 - p.rect.bottom(), p.rect.left(), p.rect.height(), p.rect.width());
    return out;
}
