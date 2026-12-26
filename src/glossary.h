#pragma once
// A glossary: words and how the viewer wants them translated, one set for each book or course.
// Each set is a text file ("original = translation" a line) in glossaries/ in Angelia's folder, its
// name being the set's: it can be copied, shared and edited anywhere.

#include <QString>
#include <QStringList>
#include <QVector>

struct Term {
    QString src, out; // out: "a/b" when either will do
    bool operator==(const Term &) const = default;
};

struct Glossary {
    QString pair;  // "zh>th"
    QString about; // what the book or course is
    QVector<Term> terms;
    bool operator==(const Glossary &) const = default;

    // the ones in this text; of two in the same place the longer one
    static QVector<Term> in(const QVector<Term> &terms, const QString &text);
    // a translation made without this glossary, or before a word was changed: does it follow it?
    bool follows(const QString &src, const QString &out) const;

    QString write() const;
    // also a plain list from elsewhere: "=", a tab or a comma between; pair is "" when it doesn't say
    static Glossary read(const QString &text);
};

namespace glossaries {
QString path(const QString &name);
QStringList names(const QString &pair);
Glossary load(const QString &name, const QString &pair); // empty when it's not there, or for other languages
bool save(const QString &name, const Glossary &g, QString *why = nullptr);
QString freeName(const QString &wanted); // one a file can have, not taken yet
bool rename(const QString &from, const QString &to);
void remove(const QString &name);
} // namespace glossaries
