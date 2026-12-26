#pragma once
// A book to read: a PDF or pictures of pages. Each page's text (the PDF's own, or read from the
// picture) is put in paragraphs and translated; the page being read first, then the one after it.

#include "config.h"
#include "page.h"

#include <QHash>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QSet>

#include <atomic>
#include <memory>

class Memory;
class QThread;
struct OcrImpl;

struct PageText {
    QVector<Para> paras;
    QSize size; // of the picture the paragraphs' places are on
    bool read = false, done = false;
    QString error;
};

class Book : public QObject {
    Q_OBJECT
public:
    explicit Book(Memory *memory, QObject *parent = nullptr);
    ~Book() override;
    static const QStringList &pictureTypes();
    // one PDF, or pictures; password: only asked for when *locked comes back true
    bool open(const QStringList &files, const QString &password, QString *why, bool *locked);
    void close();
    int pages() const { return m_count; }
    QString title() const { return m_title; }
    QString key() const { return m_key; } // tells this book from others
    QImage image(int page); // as big as it's read; from any thread

    void setSettings(const Settings &s);
    void show(int page); // the one being read
    void again(int page); // translated anew, the library not asked
    void translateAll(bool on);
    bool translatingAll() const { return m_all; }
    int donePages() const;
    const PageText &page(int n) const;
    QString html(bool withSource) const;

    // the text in a PDF's page, if it's any good (scans have none, or a poor one)
    QVector<PageLine> ownText(int page, const QSize &size, const QString &lang);

signals:
    void changed(int page);
    void status(const QString &s);
    void allDone();

private:
    void next();
    void work(int page, const Settings &s, QVector<Para> paras, bool read, bool fresh, std::shared_ptr<std::atomic<bool>> stop);
    void drop(); // what's been done, after a change of settings

    Memory *m_memory;
    Settings m_set;
    QStringList m_pictures;
    std::unique_ptr<class QFile> m_file;
    void *m_doc = nullptr; // FPDF_DOCUMENT
    int m_count = 0;
    QString m_title, m_key;
    QMutex m_mutex; // PDFium does one thing at a time
    QHash<int, QImage> m_images;
    QHash<int, PageText> m_text;
    QSet<int> m_fresh;
    int m_shown = -1, m_busy = -1;
    bool m_all = false;
    QThread *m_thread = nullptr;
    std::shared_ptr<std::atomic<bool>> m_stop;
    OcrImpl *m_ocr = nullptr; // the working thread's
    QString m_ocrLang;
};
