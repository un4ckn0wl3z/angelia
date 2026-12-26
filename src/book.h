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
#include <functional>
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

// a piece of a page the reader dragged over: always read from the picture
struct PagePart {
    QRectF area; // 0–1 of the page
    QVector<Para> paras;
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
    void readPart(int page, const QRectF &area); // before anything else; one a page
    void dropPart(int page);
    const PagePart *part(int page) const; // nullptr: none
    QImage partImage(int page, const QRectF &area); // sharper than the page's
    QString html(bool withSource) const;

    // the text in a PDF's page, if it's any good (scans have none, or a poor one)
    QVector<PageLine> ownText(int page, const QSize &size, const QString &lang);

signals:
    void changed(int page);
    void status(const QString &s);
    void allDone();

private:
    void next();
    using Stop = std::shared_ptr<std::atomic<bool>>;
    using Post = std::function<void(std::function<void()>)>;
    void run(std::function<void()> work);
    Post poster(const Stop &stop);
    void work(int page, const Settings &s, QVector<Para> paras, bool read, bool fresh, Stop stop);
    void workPart(int page, const Settings &s, const QRectF &area, Stop stop);
    QVector<PageLine> readPicture(const QImage &img, const QString &lang, const Post &post, const Stop &stop);
    void translate(QVector<Para> &paras, const Settings &s, bool fresh, const Stop &stop, const std::function<void(qsizetype, const QString &)> &done,
                   const std::function<void(qsizetype)> &left);
    void partsAnew(); // after a change of settings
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
    QHash<int, PagePart> m_parts;
    int m_partWanted = -1, m_partBusy = -1; // pages
    int m_shown = -1, m_busy = -1;
    bool m_all = false;
    QThread *m_thread = nullptr;
    std::shared_ptr<std::atomic<bool>> m_stop;
    OcrImpl *m_ocr = nullptr; // the working thread's
    QString m_ocrLang;
};
