#include "glossary.h"

#include "config.h"
#include "ui.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>

static bool plain(QChar c) { return c.isLetterOrNumber() && c.unicode() < 0x250; } // letters of words with spaces between

QVector<Term> Glossary::in(const QVector<Term> &terms, const QString &text)
{
    QVector<Term> all = terms, found;
    std::stable_sort(all.begin(), all.end(), [](const Term &a, const Term &b) { return a.src.size() > b.src.size(); });
    QString left = text;
    for (const Term &t : std::as_const(all)) {
        if (t.src.isEmpty() || t.out.isEmpty())
            continue;
        bool any = false;
        for (qsizetype at = 0; (at = left.indexOf(t.src, at, Qt::CaseInsensitive)) >= 0;) {
            const qsizetype end = at + t.src.size();
            // "in" isn't in "string"
            if ((plain(t.src[0]) && at > 0 && plain(left[at - 1])) || (plain(t.src.back()) && end < left.size() && plain(left[end]))) {
                ++at;
                continue;
            }
            std::fill(left.begin() + at, left.begin() + end, QChar(1));
            any = true;
            at = end;
        }
        if (any)
            found << t;
    }
    return found;
}

bool Glossary::follows(const QString &src, const QString &out) const
{
    for (const Term &t : in(terms, src)) {
        const QStringList ways = t.out.split(u'/', Qt::SkipEmptyParts);
        if (!ways.isEmpty() && std::none_of(ways.begin(), ways.end(), [&](const QString &w) { return out.contains(w.trimmed(), Qt::CaseInsensitive); }))
            return false;
    }
    return true;
}

QString Glossary::write() const
{
    QString s = QStringLiteral("# Angelia glossary\n# languages: %1\n").arg(pair);
    if (!about.isEmpty())
        s += QStringLiteral("# about: %1\n").arg(about.simplified());
    for (const Term &t : terms)
        if (!t.src.isEmpty())
            s += QStringLiteral("%1 = %2\n").arg(t.src, t.out);
    return s;
}

Glossary Glossary::read(const QString &text)
{
    Glossary g;
    static const QRegularExpression head(QStringLiteral("^#\\s*(languages|about)\\s*:\\s*(.*)$"));
    for (QString row : text.split(u'\n')) {
        row = row.trimmed();
        if (row.startsWith(QChar(0xfeff)))
            row = row.mid(1);
        if (row.startsWith(u'#')) {
            if (const auto m = head.match(row); m.hasMatch())
                (m.captured(1) == "about" ? g.about : g.pair) = m.captured(2).trimmed();
            continue;
        }
        qsizetype at = -1;
        for (const QChar c : {QChar(u'\t'), QChar(u'='), QChar(u','), QChar(u'，')})
            if (at < 0)
                at = row.indexOf(c);
        if (at <= 0)
            continue;
        const Term t{row.left(at).simplified(), row.mid(at + 1).simplified()};
        if (!t.src.isEmpty() && !t.out.isEmpty() && std::none_of(g.terms.begin(), g.terms.end(), [&](const Term &o) { return o.src == t.src; }))
            g.terms << t;
    }
    return g;
}

static QString folder()
{
    const QString d = store::dir() + QStringLiteral("/glossaries");
    QDir().mkpath(d);
    return d;
}

static QString fileName(const QString &wanted)
{
    static const QRegularExpression bad(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1f]"));
    static const QRegularExpression device(QStringLiteral("^(con|prn|aux|nul|com\\d|lpt\\d)$"), QRegularExpression::CaseInsensitiveOption); // Windows' own
    QString n = QString(wanted).replace(bad, QStringLiteral("_")).simplified().left(80);
    while (n.endsWith(u'.') || n.endsWith(u' '))
        n.chop(1);
    while (n.startsWith(u'.'))
        n.remove(0, 1);
    return n.isEmpty() ? ui("คลังศัพท์", "Glossary") : n.contains(device) ? n + u'_' : n;
}

QString glossaries::path(const QString &name) { return folder() + u'/' + fileName(name) + QStringLiteral(".txt"); }

static Glossary readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? Glossary::read(QString::fromUtf8(f.readAll())) : Glossary();
}

QStringList glossaries::names(const QString &pair)
{
    QStringList r;
    for (const QFileInfo &f : QDir(folder()).entryInfoList({"*.txt"}, QDir::Files, QDir::Name | QDir::IgnoreCase))
        if (const QString p = readFile(f.filePath()).pair; p == pair || p.isEmpty()) // a list put there by hand may not say
            r << f.completeBaseName();
    return r;
}

Glossary glossaries::load(const QString &name, const QString &pair)
{
    Glossary g = name.isEmpty() ? Glossary() : readFile(path(name));
    if (!g.pair.isEmpty() && g.pair != pair)
        return {};
    return g;
}

bool glossaries::save(const QString &name, const Glossary &g, QString *why)
{
    QSaveFile f(path(name));
    const QByteArray b = g.write().toUtf8();
    const bool ok = f.open(QIODevice::WriteOnly) && f.write(b) == b.size() && f.commit();
    if (!ok && why)
        *why = f.errorString();
    return ok;
}

QString glossaries::freeName(const QString &wanted)
{
    const QString n = fileName(wanted);
    for (int i = 1;; ++i)
        if (const QString t = i == 1 ? n : QStringLiteral("%1 (%2)").arg(n).arg(i); !QFile::exists(path(t)))
            return t;
}

bool glossaries::rename(const QString &from, const QString &to) { return QFile::rename(path(from), path(to)); }

void glossaries::remove(const QString &name) { QFile::remove(path(name)); }
