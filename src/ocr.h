#pragma once
// Reading the text in the area with PP-OCR models (ONNX, any language in langs.h), on a thread of
// its own; only the newest picture is read (older ones waiting are dropped). From Hermes.

#include <QImage>
#include <QMutex>
#include <QObject>
#include <QThread>

#include "page.h"

#include <functional>

struct OcrImpl;

class Ocr : public QObject {
    Q_OBJECT
public:
    explicit Ocr(const QString &lang, QObject *parent = nullptr);
    ~Ocr() override;
    // asks for a read; a request still waiting is replaced
    void request(const QImage &dialogue, qint64 seq);
    bool busy() const;
signals:
    void done(const QString &dialogue, qint64 seq, double ms);
    void failed(const QString &why);
    void ready();
    void status(const QString &s);

private:
    void work();
    QThread m_thread;
    QObject *m_worker = nullptr; // lives on m_thread: what runs there is queued to it
    mutable QMutex m_mutex;
    struct Job {
        QImage d;
        qint64 seq = 0;
        bool set = false;
    } m_next;
    bool m_running = false;
    QString m_lang;
    OcrImpl *m_impl = nullptr; // lives on m_thread
};

// the reading itself (ocr_onnx.cpp): lines from top to bottom, '\n' between; call from one thread
OcrImpl *ocrCreate(const QString &lang, const std::function<void(const QString &)> &status, QString *why);
QString ocrRead(OcrImpl *impl, const QImage &img);
// a whole page of a book, scanned or photographed: straightened if it leans, columns that run down too
QVector<PageLine> ocrPage(OcrImpl *impl, const QImage &img, const std::function<bool()> &cancelled);
void ocrDestroy(OcrImpl *impl);
