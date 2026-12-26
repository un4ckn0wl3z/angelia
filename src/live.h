#pragma once
// While watching: sound → speech recognition, or a screen area → OCR → a new line? → translated
// (streamed) → shown. After Hermes' pipeline.

#include "capture.h"
#include "config.h"
#include "memory.h"
#include "translators.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <memory>

class Ocr;
class QThread;

struct Line {
    qint64 id = 0;
    QString src, out, error;
    double readMs = 0, firstMs = -1, doneMs = -1; // OCR / speech recognition; first words; whole line
    bool final = false, cached = false;
    QString by; // a translator, or the library
};

class Live : public QObject {
    Q_OBJECT
public:
    Live(QNetworkAccessManager *net, Memory *memory, QObject *parent = nullptr); // memory: not owned
    ~Live() override;
    void setSettings(const Settings &s);
    void startAudio();
    bool startScreen(FrameSource *source, QString *why); // not owned
    void stop();
    bool running() const { return m_mode != Off; }
    void retranslate(); // the line on screen again
    void corrected(const QString &src, const QString &out); // a person changed a line: the next ones follow it

    // the parts, also for tests
    void onGrab(const QImage &img);
    void onRead(const QString &text, bool stable, double ms); // one OCR read
    void onHeard(const QString &text, double ms, bool final = true); // speech; not final: still being said
    void startForTest(bool audio) { m_mode = audio ? Audio : Screen; }
    static QString key(const QString &text) { return Memory::key(text); }
    static double alike(const QString &a, const QString &b) { return Memory::alike(a, b); }

signals:
    void showText(const QString &out, const QString &src, bool final);
    void hideText();
    void lineChanged(const Line &line);
    void heard(const QString &src, double ms);
    void status(const QString &s);
    void failed(const QString &why); // it has stopped

private:
    enum Mode { Off, Audio, Screen };
    void begin(Mode m);
    void tick();
    void newLine(const QString &src, double ms, bool again = false);
    void finish(const QString &text, const QString &error);
    void draft(const QString &src);
    QString withLast(const QString &out) const;
    void checkSpeed();
    std::optional<Memory::Hit> known(const QString &src);
    void run(std::function<void()> work);

    QNetworkAccessManager *m_net;
    Memory *m_memory;
    Settings m_set;
    Mode m_mode = Off;
    std::shared_ptr<std::atomic<bool>> m_stop; // this run's threads end when it's true
    QList<QThread *> m_threads;

    // the screen area
    QPointer<FrameSource> m_source;
    Ocr *m_ocr = nullptr;
    QImage m_img;
    QVector<uchar> m_sig;
    bool m_dirty = false;
    qint64 m_lastChange = 0, m_lastAsk = 0, m_seq = 0;
    QHash<qint64, bool> m_seqStable;
    QTimer m_tick;
    QElapsedTimer m_clock;
    QString m_curKey, m_waitKey;
    int m_empty = 0;

    // the line now
    Line m_line;
    qint64 m_nextId = 1;
    QPointer<TranslateJob> m_job;
    QString m_pending; // heard while the last line was still being translated
    double m_pendingMs = 0;
    // sound: what's still being said, translated already
    QPointer<TranslateJob> m_draft;
    QString m_draftSrc, m_draftOut, m_draftShown; // the text asked about, its answer (once done), what's on screen of it
    double m_endMs = -1;       // the speech ended while its draft was still coming: how long its read took
    qint64 m_draftAt = 0;
    QString m_last;            // the line before, still being read by the viewer
    qint64 m_lastUntil = 0;
    QTimer m_hide;
    QVector<Turn> m_turns; // only added to, trimmed in jumps: Ollama keeps what it has read
    QHash<QString, QString> m_known; // lines translated since Angelia opened
    bool m_speedChecked = false;
};
