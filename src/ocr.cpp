#include "ocr.h"

#include <QElapsedTimer>
#include <QMetaObject>

Ocr::Ocr(const QString &lang, QObject *parent) : QObject(parent), m_lang(lang)
{
    m_thread.setObjectName(QStringLiteral("ocr"));
    m_worker = new QObject;
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.start();
    m_running = true; // models loaded before the first picture
    QMetaObject::invokeMethod(m_worker, [this] { work(); }, Qt::QueuedConnection);
}

Ocr::~Ocr()
{
    QMetaObject::invokeMethod(
        m_worker,
        [this] {
            if (m_impl)
                ocrDestroy(m_impl);
            m_impl = nullptr;
        },
        Qt::BlockingQueuedConnection);
    m_thread.quit();
    m_thread.wait();
}

bool Ocr::busy() const
{
    QMutexLocker l(&m_mutex);
    return m_running;
}

void Ocr::request(const QImage &dialogue, qint64 seq)
{
    QMutexLocker l(&m_mutex);
    m_next = {dialogue, seq, true};
    if (m_running)
        return; // taken when the read now running ends
    m_running = true;
    QMetaObject::invokeMethod(m_worker, [this] { work(); }, Qt::QueuedConnection);
}

// on the OCR thread
void Ocr::work()
{
    if (!m_impl) {
        QString why;
        m_impl = ocrCreate(m_lang, [this](const QString &s) { emit status(s); }, &why);
        if (!m_impl) {
            {
                QMutexLocker l(&m_mutex);
                m_running = false;
                m_next.set = false;
            }
            emit failed(why);
            return;
        }
        emit ready();
    }
    while (true) {
        Job j;
        {
            QMutexLocker l(&m_mutex);
            if (!m_next.set) {
                m_running = false;
                return;
            }
            j = m_next;
            m_next.set = false;
        }
        QElapsedTimer t;
        t.start();
        const QString d = ocrRead(m_impl, j.d);
        emit done(d, j.seq, double(t.nsecsElapsed()) / 1e6);
    }
}
