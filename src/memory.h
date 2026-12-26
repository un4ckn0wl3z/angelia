#pragma once
// The library: every line translated is kept (SQLite, per language pair) and found again without
// asking a translator — the same words, or nearly (read a little differently). After Hermes.
// Safe to use from any thread.

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QThread>
#include <QVector>

#include <optional>

class Memory {
public:
    struct Entry {
        QString src, out, by;
        bool human = false; // a person wrote it: a machine never replaces it
        qint64 updated = 0;
        // worked out when loaded
        QString key, vital;
        quint64 letters = 0;
    };
    struct Hit {
        QString out, by;
        bool human = false, near = false;
    };

    explicit Memory(const QString &file); // the database
    ~Memory();
    QString error() const { return m_error; } // "": what's kept is kept on disk

    static QString pair(const QString &src, const QString &tgt) { return src + u'>' + tgt; }
    std::optional<Hit> find(const QString &pair, const QString &src, bool near = true);
    void put(const QString &pair, const QString &src, const QString &out, const QString &by, bool human = false);
    void remove(const QString &pair, const QStringList &srcs);
    int count(const QString &pair);
    // newest first; words: in the original or the translation ("" all)
    QVector<Entry> list(const QString &pair, const QString &words, int most);

    // one JSON object a line, the first says which languages; Hermes' packs (English → Thai) can be read too
    QByteArray save(const QString &pair);
    int load(const QString &pair, const QByteArray &jsonl, QString *err); // lines added or improved

    static QString key(const QString &text); // for telling lines apart: letters and digits only
    static double alike(const QString &a, const QString &b); // 1 − edits / longer length
    // the parts that change the meaning when one letter does: numbers, chords, "not", left / right …
    static QString vital(const QString &text);

private:
    struct Shelf {
        QVector<Entry> all;
        QHash<QString, int> byKey;
        QHash<int, QVector<int>> byLength;
    };
    Shelf &shelf(const QString &pair); // loaded on first use
    static void index(Shelf &s, int i);
    bool putLocked(const QString &pair, const QString &src, const QString &out, const QString &by, bool human);
    void write(const QString &pair, const Entry &e);

    QMutex m_mutex;
    QHash<QString, Shelf> m_shelves;
    // all of SQLite happens on this thread: showing a line never waits for the disk
    QThread m_thread;
    QObject *m_db = nullptr;
    QString m_conn, m_error;
};
