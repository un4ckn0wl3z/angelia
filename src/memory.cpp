#include "memory.h"
#include "ui.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

#include <algorithm>
#include <bit>

constexpr int kNearFrom = 10; // shorter lines must be the same

QString Memory::key(const QString &text)
{
    static const QRegularExpression other(QStringLiteral("[^\\p{L}\\p{M}\\p{N}]+"));
    return text.normalized(QString::NormalizationForm_KC).remove(other).toLower();
}

static int edits(const QString &a, const QString &b)
{
    QVector<int> row(b.size() + 1);
    for (qsizetype j = 0; j <= b.size(); ++j)
        row[j] = int(j);
    for (qsizetype i = 1; i <= a.size(); ++i) {
        int diag = row[0];
        row[0] = int(i);
        for (qsizetype j = 1; j <= b.size(); ++j) {
            const int up = row[j];
            row[j] = std::min({up + 1, row[j - 1] + 1, diag + (a[i - 1] != b[j - 1])});
            diag = up;
        }
    }
    return row.back();
}

double Memory::alike(const QString &a, const QString &b)
{
    if (a == b)
        return 1;
    const qsizetype longer = std::max(a.size(), b.size());
    if (a.isEmpty() || b.isEmpty() || std::abs(a.size() - b.size()) * 2 > longer)
        return 0;
    return 1 - double(edits(a, b)) / double(longer);
}

QString Memory::vital(const QString &text)
{
    static const QRegularExpression han(QStringLiteral("[\\x{3040}-\\x{30ff}\\x{3400}-\\x{9fff}]"));
    // digits; Chinese and Japanese: also numbers in words, "not", directions, opposites and any Latin (C和弦 / G和弦)
    static const QRegularExpression cjk(QStringLiteral("[\\p{Nd}A-Za-z一二三四五六七八九十百千万两半零不没沒無无未别勿莫非否上下左右前后後大小高低升降开開关關来來去快慢多少长長短先男女你我他她]"));
    // others: digits, and every word short enough that one letter makes it another word
    static const QRegularExpression words(QStringLiteral("\\p{Nd}+|(?<![\\p{L}\\p{M}])[\\p{L}\\p{M}]{1,5}(?![\\p{L}\\p{M}])"));
    const QString t = text.normalized(QString::NormalizationForm_KC).toLower();
    const bool c = t.contains(han);
    QString s;
    for (auto it = (c ? cjk : words).globalMatch(t); it.hasNext();)
        s += it.next().captured() + (c ? QString() : QStringLiteral(" "));
    return s;
}

static quint64 letters(const QString &key)
{
    quint64 b = 0;
    for (const QChar c : key)
        b |= quint64(1) << ((c.unicode() * 0x9E3779B1u) >> 26);
    return b;
}

Memory::Memory(const QString &file)
{
    m_db = new QObject;
    m_db->moveToThread(&m_thread);
    m_thread.setObjectName(QStringLiteral("library"));
    m_thread.start(QThread::LowPriority);
    QMetaObject::invokeMethod(m_db, [this, file] {
        const QString conn = QStringLiteral("library-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setDatabaseName(file);
            if (!db.open()) {
                m_error = db.lastError().text();
            } else {
                QSqlQuery q(db);
                q.exec("PRAGMA journal_mode=WAL");
                q.exec("PRAGMA synchronous=NORMAL");
                if (!q.exec("CREATE TABLE IF NOT EXISTS lines(pair TEXT NOT NULL, key TEXT NOT NULL, src TEXT NOT NULL, out TEXT NOT NULL, by TEXT,"
                            " human INTEGER DEFAULT 0, updated INTEGER, PRIMARY KEY(pair, key))"))
                    m_error = q.lastError().text();
            }
        }
        if (m_error.isEmpty())
            m_conn = conn;
        else
            QSqlDatabase::removeDatabase(conn);
    }, Qt::BlockingQueuedConnection);
    if (!m_error.isEmpty())
        qWarning("library: %s: %s", qPrintable(file), qPrintable(m_error));
}

Memory::~Memory()
{
    QMetaObject::invokeMethod(m_db, [this] { // after all that's waiting to be written
        if (!m_conn.isEmpty()) {
            QSqlDatabase::database(m_conn).close();
            QSqlDatabase::removeDatabase(m_conn);
        }
    }, Qt::BlockingQueuedConnection);
    m_thread.quit();
    m_thread.wait();
    delete m_db;
}

void Memory::index(Shelf &s, int i)
{
    Entry &e = s.all[i];
    e.key = key(e.src);
    e.vital = vital(e.src);
    e.letters = letters(e.key);
    s.byKey.insert(e.key, i);
    s.byLength[int(e.key.size())].append(i);
}

Memory::Shelf &Memory::shelf(const QString &pair)
{
    if (auto it = m_shelves.find(pair); it != m_shelves.end())
        return *it;
    Shelf &s = m_shelves[pair];
    QMetaObject::invokeMethod(m_db, [&] {
        if (m_conn.isEmpty())
            return;
        QSqlQuery q(QSqlDatabase::database(m_conn));
        q.prepare("SELECT src, out, by, human, updated FROM lines WHERE pair=? ORDER BY updated");
        q.addBindValue(pair);
        if (!q.exec())
            qWarning("library: %s", qPrintable(q.lastError().text()));
        while (q.next()) {
            Entry e;
            e.src = q.value(0).toString();
            e.out = q.value(1).toString();
            e.by = q.value(2).toString();
            e.human = q.value(3).toBool();
            e.updated = q.value(4).toLongLong();
            s.all.append(e);
        }
    }, Qt::BlockingQueuedConnection);
    for (int i = 0; i < s.all.size(); ++i)
        index(s, i);
    return s;
}

std::optional<Memory::Hit> Memory::find(const QString &pair, const QString &src, bool near)
{
    const QString k = key(src);
    if (k.isEmpty())
        return std::nullopt;
    QMutexLocker l(&m_mutex);
    const Shelf &s = shelf(pair);
    if (auto it = s.byKey.constFind(k); it != s.byKey.constEnd()) {
        const Entry &e = s.all[*it];
        return Hit{e.out, e.by, e.human, false};
    }
    const int n = int(k.size()), most = n / kNearFrom; // one letter in ten may differ
    if (!near || most < 1)
        return std::nullopt;
    const QString v = vital(src);
    const quint64 b = letters(k);
    int pick = -1, fewest = most + 1;
    for (int len = n - most; len <= n + most; ++len)
        for (const int i : s.byLength.value(len)) {
            const Entry &e = s.all[i];
            if (std::popcount(e.letters ^ b) > 2 * most || e.vital != v) // one letter for another: two bits at most
                continue;
            if (const int d = edits(k, e.key); d < fewest || (d == fewest && e.human && pick >= 0 && !s.all[pick].human)) {
                fewest = d;
                pick = i;
            }
        }
    if (pick < 0)
        return std::nullopt;
    const Entry &e = s.all[pick];
    return Hit{e.out, e.by, e.human, true};
}

void Memory::write(const QString &pair, const Entry &e)
{
    QMetaObject::invokeMethod(m_db, [this, pair, e] {
        if (m_conn.isEmpty())
            return;
        QSqlQuery q(QSqlDatabase::database(m_conn));
        q.prepare("INSERT OR REPLACE INTO lines(pair, key, src, out, by, human, updated) VALUES(?,?,?,?,?,?,?)");
        for (const QVariant &v : {QVariant(pair), QVariant(e.key), QVariant(e.src), QVariant(e.out), QVariant(e.by), QVariant(int(e.human)), QVariant(e.updated)})
            q.addBindValue(v);
        if (!q.exec())
            qWarning("library: can't save a line: %s", qPrintable(q.lastError().text()));
    }, Qt::QueuedConnection);
}

bool Memory::putLocked(const QString &pair, const QString &src, const QString &out, const QString &by, bool human)
{
    const QString k = key(src), o = out.trimmed();
    if (k.isEmpty() || o.isEmpty())
        return false;
    Shelf &s = shelf(pair);
    int i = s.byKey.value(k, -1);
    if (i < 0) {
        i = int(s.all.size());
        s.all.append(Entry{src.simplified(), o, by, human, 0, {}, {}, 0});
        index(s, i);
    } else if (s.all[i].human && !human) {
        return false;
    }
    Entry &e = s.all[i];
    e.out = o;
    e.by = by;
    e.human = human;
    e.updated = QDateTime::currentMSecsSinceEpoch();
    write(pair, e);
    return true;
}

void Memory::put(const QString &pair, const QString &src, const QString &out, const QString &by, bool human)
{
    QMutexLocker l(&m_mutex);
    putLocked(pair, src, out, by, human);
}

void Memory::remove(const QString &pair, const QStringList &srcs)
{
    QMutexLocker l(&m_mutex);
    Shelf &s = shelf(pair);
    QStringList keys;
    for (const QString &x : srcs)
        keys << key(x);
    const QSet<QString> gone(keys.begin(), keys.end());
    QVector<Entry> kept;
    for (const Entry &e : std::as_const(s.all))
        if (!gone.contains(e.key))
            kept.append(e);
    s = {kept, {}, {}};
    for (int i = 0; i < s.all.size(); ++i)
        index(s, i);
    QMetaObject::invokeMethod(m_db, [this, pair, keys] {
        if (m_conn.isEmpty())
            return;
        QSqlDatabase db = QSqlDatabase::database(m_conn);
        db.transaction();
        QSqlQuery q(db);
        q.prepare("DELETE FROM lines WHERE pair=? AND key=?");
        for (const QString &k : keys) {
            q.bindValue(0, pair);
            q.bindValue(1, k);
            if (!q.exec())
                qWarning("library: %s", qPrintable(q.lastError().text()));
        }
        db.commit();
    }, Qt::QueuedConnection);
}

int Memory::count(const QString &pair)
{
    QMutexLocker l(&m_mutex);
    return int(shelf(pair).all.size());
}

QVector<Memory::Entry> Memory::list(const QString &pair, const QString &words, int most)
{
    QMutexLocker l(&m_mutex);
    QVector<Entry> r;
    for (const Entry &e : std::as_const(shelf(pair).all))
        if (words.isEmpty() || e.src.contains(words, Qt::CaseInsensitive) || e.out.contains(words, Qt::CaseInsensitive))
            r.append(e);
    std::stable_sort(r.begin(), r.end(), [](const Entry &a, const Entry &b) { return a.updated > b.updated; });
    if (r.size() > most)
        r.resize(most);
    return r;
}

QByteArray Memory::save(const QString &pair)
{
    QMutexLocker l(&m_mutex);
    QByteArray out = QJsonDocument(QJsonObject{{"angelia", 1}, {"pair", pair}}).toJson(QJsonDocument::Compact) + '\n';
    for (const Entry &e : std::as_const(shelf(pair).all)) {
        QJsonObject o{{"src", e.src}, {"out", e.out}, {"by", e.by}};
        if (e.human)
            o["human"] = true;
        out += QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
    }
    return out;
}

int Memory::load(const QString &pair, const QByteArray &jsonl, QString *err)
{
    const QList<QByteArray> rows = jsonl.split('\n');
    const QJsonObject head = QJsonDocument::fromJson(rows.first()).object();
    const QString is = head.contains("hermes") ? QStringLiteral("en>th") : head.value("pair").toString();
    if (is.isEmpty()) {
        *err = ui("ไม่ใช่ไฟล์คลังของ Angelia หรือ Hermes", "Not a library file from Angelia or Hermes");
        return 0;
    }
    if (is != pair) {
        *err = ui("ไฟล์นี้เป็นคู่ภาษา %1 แต่ตอนนี้เลือก %2 อยู่: เปลี่ยนภาษาด้านบนก่อน",
                  "This file is for %1 but %2 is chosen now: change the languages at the top first").arg(QString(is).replace(u'>', u'→'), QString(pair).replace(u'>', u'→'));
        return 0;
    }
    QMutexLocker l(&m_mutex);
    int n = 0;
    for (qsizetype i = 1; i < rows.size(); ++i) {
        const QJsonObject o = QJsonDocument::fromJson(rows[i]).object();
        const QString src = o.value("src").toString(), out = o.value(o.contains("out") ? "out" : "th").toString();
        const bool human = o.value("human").toBool();
        if (src.contains(QStringLiteral("{player}"))) // Hermes puts the player's name there
            continue;
        const Shelf &s = shelf(pair);
        const int have = s.byKey.value(key(src), -1);
        if (have >= 0 && (s.all[have].human || !human)) // ours stays, unless theirs is a person's and ours isn't
            continue;
        n += putLocked(pair, src, out, o.value("by").toString(), human);
    }
    return n;
}
