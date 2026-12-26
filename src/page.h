#pragma once
// A book's page: lines of text (read from the picture, or in the PDF) → paragraphs in reading order.

#include <QRect>
#include <QString>
#include <QVector>

struct PageLine {
    QRect rect;
    QString text;
};

struct Para {
    QRect rect;
    QString src, out;
};

namespace page {
// vertical: columns from right to left, as in old Chinese and Japanese books
bool vertical(const QVector<PageLine> &lines);
QVector<Para> paragraphs(QVector<PageLine> lines, const QSize &size);
} // namespace page
