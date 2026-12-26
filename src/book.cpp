#include "book.h"

#include "langs.h"
#include "memory.h"
#include "ocr.h"
#include "ui.h"

#include <fpdf_edit.h>
#include <fpdf_text.h>
#include <fpdfview.h>

#include <QCollator>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QNetworkAccessManager>
#include <QPainter>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <stdexcept>

constexpr int kLong = 2200;      // a page's longer side when read, in pixels
constexpr int kAtOnce = 700;     // letters sent to the translator at a time: the first words come soon
constexpr int kKept = 4;         // pictures kept

static FPDF_DOCUMENT doc(void *p) { return static_cast<FPDF_DOCUMENT>(p); }

const QStringList &Book::pictureTypes()
{
    static const QStringList l{"png", "jpg", "jpeg", "bmp", "gif", "webp", "tif", "tiff"};
    return l;
}

Book::Book(Memory *memory, QObject *parent) : QObject(parent), m_memory(memory)
{
    static const bool once = [] {
        FPDF_InitLibrary();
        return true;
    }();
    Q_UNUSED(once);
}

Book::~Book()
{
    close();
    ocrDestroy(m_ocr);
}

void Book::close()
{
    if (m_stop)
        *m_stop = true;
    if (m_thread) {
        m_thread->disconnect(this);
        m_thread->wait();
        delete m_thread;
        m_thread = nullptr;
    }
    QMutexLocker l(&m_mutex);
    if (m_doc)
        FPDF_CloseDocument(doc(m_doc));
    m_doc = nullptr;
    m_file.reset();
    m_pictures.clear();
    m_images.clear();
    m_text.clear();
    m_fresh.clear();
    m_parts.clear();
    m_partWanted = m_partBusy = -1;
    m_count = 0;
    m_shown = m_busy = -1;
    m_all = false;
}

bool Book::open(const QStringList &files, const QString &password, QString *why, bool *locked)
{
    close();
    *locked = false;
    QStringList list = files;
    QCollator natural; // 2.jpg before 10.jpg
    natural.setNumericMode(true);
    std::sort(list.begin(), list.end(), [&](const QString &a, const QString &b) { return natural.compare(a, b) < 0; });
    const auto pdf = std::find_if(list.begin(), list.end(), [](const QString &f) { return f.endsWith(".pdf", Qt::CaseInsensitive); });
    const QString first = pdf != list.end() ? *pdf : list.value(0);
    if (pdf != list.end()) {
        QMutexLocker l(&m_mutex);
        m_file = std::make_unique<QFile>(first);
        const uchar *data = m_file->open(QIODevice::ReadOnly) ? m_file->map(0, m_file->size()) : nullptr;
        if (!data) {
            *why = ui("เปิดไฟล์ไม่ได้: ", "Can't open the file: ") + m_file->errorString();
            return false;
        }
        m_doc = FPDF_LoadMemDocument64(data, size_t(m_file->size()), password.isEmpty() ? nullptr : password.toUtf8().constData());
        if (!m_doc) {
            *locked = FPDF_GetLastError() == FPDF_ERR_PASSWORD;
            *why = *locked ? ui("ไฟล์นี้ต้องใส่รหัสผ่าน", "This file needs a password") : ui("ไฟล์ PDF นี้เสียหรือเปิดไม่ได้", "This PDF is damaged or can't be opened");
            return false;
        }
        m_count = FPDF_GetPageCount(doc(m_doc));
    } else {
        for (const QString &f : std::as_const(list))
            if (pictureTypes().contains(QFileInfo(f).suffix().toLower()))
                m_pictures << f;
        m_count = int(m_pictures.size());
    }
    if (m_count == 0) {
        *why = ui("ไม่มีหน้าให้อ่านในไฟล์นี้", "There are no pages to read in this file");
        return false;
    }
    m_title = QFileInfo(first).completeBaseName();
    m_key = QString::fromLatin1(QCryptographicHash::hash(QFileInfo(first).absoluteFilePath().toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
    return true;
}

QImage Book::image(int n)
{
    QMutexLocker l(&m_mutex);
    if (n < 0 || n >= m_count)
        return {};
    if (auto it = m_images.constFind(n); it != m_images.constEnd())
        return *it;
    QImage img;
    if (m_doc) {
        FPDF_PAGE p = FPDF_LoadPage(doc(m_doc), n);
        if (!p)
            return {};
        const double w = FPDF_GetPageWidthF(p), h = FPDF_GetPageHeightF(p), k = kLong / std::max({w, h, 1.0});
        img = QImage(std::max(1, int(w * k)), std::max(1, int(h * k)), QImage::Format_RGB32);
        img.fill(Qt::white);
        FPDF_BITMAP b = FPDFBitmap_CreateEx(img.width(), img.height(), FPDFBitmap_BGRx, img.bits(), int(img.bytesPerLine()));
        FPDF_RenderPageBitmap(b, p, 0, 0, img.width(), img.height(), 0, FPDF_ANNOT);
        FPDFBitmap_Destroy(b);
        FPDF_ClosePage(p);
    } else {
        QImageReader r(m_pictures[n]);
        r.setAutoTransform(true); // a phone's photo: the right way up
        img = r.read();
        if (img.isNull())
            return {};
        if (std::max(img.width(), img.height()) > kLong)
            img = img.scaled(kLong, kLong, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        img = img.convertToFormat(QImage::Format_RGB32);
    }
    if (m_images.size() >= kKept) { // the one furthest from here goes
        const auto keys = m_images.keys();
        m_images.remove(*std::max_element(keys.begin(), keys.end(), [&](int a, int b) { return std::abs(a - n) < std::abs(b - n); }));
    }
    m_images.insert(n, img);
    return img;
}

QVector<PageLine> Book::ownText(int n, const QSize &size, const QString &lang)
{
    QMutexLocker l(&m_mutex);
    if (!m_doc)
        return {};
    FPDF_PAGE p = FPDF_LoadPage(doc(m_doc), n);
    if (!p)
        return {};
    // a picture over the whole page: a scan. Text hidden behind it was read by some other program, often badly
    const double area = double(FPDF_GetPageWidthF(p)) * FPDF_GetPageHeightF(p);
    bool scan = false;
    for (int i = 0; i < FPDFPage_CountObjects(p) && !scan; ++i) {
        FPDF_PAGEOBJECT o = FPDFPage_GetObject(p, i);
        float a = 0, b = 0, c = 0, d = 0;
        if (FPDFPageObj_GetType(o) == FPDF_PAGEOBJ_IMAGE && FPDFPageObj_GetBounds(o, &a, &b, &c, &d))
            scan = double(c - a) * (d - b) > area * 0.7;
    }
    QVector<PageLine> lines;
    int good = 0, bad = 0;
    if (FPDF_TEXTPAGE t = scan ? nullptr : FPDFText_LoadPage(p)) {
        const auto script = langs::script(lang);
        bool space = false;
        int way = 0; // of this line: 1 across, 2 down
        QRect before;
        for (int i = 0; i < FPDFText_CountChars(t); ++i) {
            const char32_t u = FPDFText_GetUnicode(t, i);
            if (u <= 32 || u == 0xa0 || u == 0x3000) {
                space = true;
                continue;
            }
            double x0, x1, y0, y1;
            if (!FPDFText_GetCharBox(t, i, &x0, &x1, &y0, &y1))
                continue;
            int ax, ay, bx, by;
            FPDF_PageToDevice(p, 0, 0, size.width(), size.height(), 0, x0, y1, &ax, &ay);
            FPDF_PageToDevice(p, 0, 0, size.width(), size.height(), 0, x1, y0, &bx, &by);
            const QRect r = QRect(QPoint(ax, ay), QPoint(bx, by)).normalized();
            const QString c = QString::fromUcs4(&u, 1);
            if (u == 0xfffd || u == 0xfffe || QChar::category(u) == QChar::Other_PrivateUse)
                ++bad;
            else if (c.contains(script))
                ++good;
            else if (QChar::isLetter(u))
                ++bad;
            // goes on from the letter before? Marks are small, so with some room
            const int em = std::max({r.width(), r.height(), before.width(), before.height()});
            const bool across = !before.isNull() && std::abs(r.center().y() - before.center().y()) < em * 6 / 10 && r.left() > before.left() - em / 4 &&
                                r.left() - before.right() < em * 2;
            const bool down = !before.isNull() && std::abs(r.center().x() - before.center().x()) < em * 6 / 10 && r.top() > before.top() - em / 4 &&
                              r.top() - before.bottom() < em;
            if ((across && way != 2) || (down && way != 1)) {
                way = across && way != 2 ? 1 : 2;
                lines.last().text += (space ? QStringLiteral(" ") : QString()) + c;
                lines.last().rect |= r;
            } else {
                way = 0;
                lines.append({r, c});
            }
            before = r;
            space = false;
        }
        FPDFText_ClosePage(t);
    }
    FPDF_ClosePage(p);
    if (good < 10 || bad * 2 > good)
        return {};
    // spaces between Chinese letters are only how the page was set
    static const QRegularExpression gap(QStringLiteral("(?<=[\\x{3000}-\\x{30ff}\\x{3400}-\\x{9fff}\\x{ff00}-\\x{ffef}]) (?=[\\x{3000}-\\x{30ff}\\x{3400}-\\x{9fff}\\x{ff00}-\\x{ffef}])"));
    for (PageLine &x : lines)
        x.text.remove(gap);
    // page numbers and marks alone
    static const QRegularExpression letter(QStringLiteral("\\p{L}"));
    lines.removeIf([](const PageLine &x) { return !x.text.contains(letter); });
    return lines;
}

const PageText &Book::page(int n) const
{
    static const PageText none;
    const auto it = m_text.constFind(n);
    return it == m_text.constEnd() ? none : *it;
}

int Book::donePages() const
{
    return int(std::count_if(m_text.begin(), m_text.end(), [](const PageText &t) { return t.done; }));
}

void Book::drop()
{
    if (m_stop)
        *m_stop = true;
    m_text.clear();
    m_fresh.clear();
    partsAnew();
    if (m_shown >= 0)
        emit changed(m_shown);
}

void Book::setSettings(const Settings &s)
{
    const TranslatorConfig a = m_set.translator(), b = s.translator();
    const bool other = s.src != m_set.src || s.tgt != m_set.tgt || s.topic != m_set.topic || a.kind != b.kind || a.url != b.url || a.model != b.model || a.key != b.key;
    const bool words = s.words.terms != m_set.words.terms;
    m_set = s;
    if (words && !other && m_count) { // only the paragraphs the words are in
        bool any = false;
        for (auto it = m_text.begin(); it != m_text.end(); ++it) {
            for (Para &p : it->paras) {
                if (p.out.isEmpty())
                    continue;
                const auto hit = s.library ? m_memory->find(Memory::pair(s.src, s.tgt), p.src, false) : std::nullopt;
                if (s.fits(p.src, p.out, hit && hit->human))
                    continue;
                p.out.clear();
                it->done = false;
                any = true;
            }
        }
        if (m_thread)
            *m_stop = true; // it goes by the old words
        partsAnew();
        if (any && m_shown >= 0)
            emit changed(m_shown);
        next();
    }
    if (other && m_count) {
        m_all = false;
        drop();
        next();
    }
}

void Book::show(int n)
{
    m_shown = n;
    if (auto it = m_text.find(n); it != m_text.end())
        it->error.clear(); // another try
    if (m_busy >= 0 && m_busy != n && !page(n).done)
        *m_stop = true; // this one first; what's done of the other is kept
    next();
}

void Book::again(int n)
{
    if (m_busy >= 0)
        *m_stop = true;
    PageText &t = m_text[n];
    for (Para &p : t.paras)
        p.out.clear();
    t.done = false;
    t.error.clear();
    m_fresh.insert(n);
    emit changed(n);
    next();
}

void Book::translateAll(bool on)
{
    m_all = on;
    next();
}

const PagePart *Book::part(int n) const
{
    const auto it = m_parts.constFind(n);
    return it == m_parts.constEnd() ? nullptr : &*it;
}

void Book::readPart(int n, const QRectF &area)
{
    const QRectF a = area.normalized() & QRectF(0, 0, 1, 1);
    if (n < 0 || n >= m_count || a.isEmpty())
        return;
    for (const int other : {m_partWanted, m_partBusy}) // never finished: not shown as if it still would be
        if (other >= 0 && other != n)
            m_parts.remove(other);
    m_parts.insert(n, {a, {}, false, false, {}});
    m_partWanted = n;
    if (m_thread)
        *m_stop = true;
    emit changed(n);
    next();
}

void Book::dropPart(int n)
{
    if (!m_parts.remove(n))
        return;
    if (m_partBusy == n)
        *m_stop = true;
    if (m_partWanted == n)
        m_partWanted = -1;
    emit changed(n);
}

void Book::partsAnew()
{
    const auto now = m_parts.constFind(m_shown);
    const QRectF area = now == m_parts.constEnd() ? QRectF() : now->area;
    m_parts.clear();
    m_partWanted = -1;
    if (!area.isEmpty()) {
        m_parts.insert(m_shown, {area, {}, false, false, {}});
        m_partWanted = m_shown;
    }
}

QImage Book::partImage(int n, const QRectF &area)
{
    constexpr double kWide = 1600, kMost = 3; // more only blurs, or shows the paper
    const QSize page = image(n).size();
    if (page.isEmpty())
        return {};
    const double k = std::clamp(kWide / std::max({area.width() * page.width(), area.height() * page.height(), 1.0}), 1.0, kMost);
    QImage img;
    QMutexLocker l(&m_mutex);
    if (m_doc) {
        FPDF_PAGE p = FPDF_LoadPage(doc(m_doc), n);
        if (!p)
            return {};
        const QSize all(int(page.width() * k), int(page.height() * k));
        const QRect r = QRectF(area.x() * all.width(), area.y() * all.height(), area.width() * all.width(), area.height() * all.height()).toAlignedRect();
        img = QImage(r.size(), QImage::Format_RGB32);
        img.fill(Qt::white);
        FPDF_BITMAP b = FPDFBitmap_CreateEx(img.width(), img.height(), FPDFBitmap_BGRx, img.bits(), int(img.bytesPerLine()));
        FPDF_RenderPageBitmap(b, p, -r.x(), -r.y(), all.width(), all.height(), 0, FPDF_ANNOT);
        FPDFBitmap_Destroy(b);
        FPDF_ClosePage(p);
    } else {
        QImageReader in(m_pictures[n]); // the file's own, which may be larger than the page as shown
        in.setAutoTransform(true);
        const QImage all = in.read();
        if (all.isNull())
            return {};
        img = all.copy(QRectF(area.x() * all.width(), area.y() * all.height(), area.width() * all.width(), area.height() * all.height()).toAlignedRect());
        const double want = std::max(area.width() * page.width(), area.height() * page.height()) * k, have = std::max(img.width(), img.height());
        if (std::abs(want - have) > 1)
            img = img.scaled((QSizeF(img.size()) * (want / have)).toSize().expandedTo({1, 1}), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        img = img.convertToFormat(QImage::Format_RGB32);
    }
    // letters right at the edge are missed: some paper around them, in the piece's own colour
    constexpr int kRoom = 24;
    QImage out(img.width() + 2 * kRoom, img.height() + 2 * kRoom, QImage::Format_RGB32);
    out.fill(img.scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).pixelColor(0, 0));
    QPainter(&out).drawImage(kRoom, kRoom, img);
    return out;
}

void Book::run(std::function<void()> work)
{
    m_thread = QThread::create(std::move(work));
    connect(m_thread, &QThread::finished, this, [this] {
        m_thread->deleteLater();
        m_thread = nullptr;
        m_busy = m_partBusy = -1;
        next();
    });
    m_thread->start();
}

void Book::next()
{
    if (m_thread || m_count == 0)
        return;
    const bool ready = m_set.src != m_set.tgt && m_set.translator().valid();
    if (const int n = std::exchange(m_partWanted, -1); n >= 0 && m_parts.contains(n)) {
        if (ready) {
            m_partBusy = n;
            m_stop = std::make_shared<std::atomic<bool>>(false);
            run([this, n, s = m_set, area = m_parts[n].area, stop = m_stop] { workPart(n, s, area, stop); });
            return;
        }
        m_parts.remove(n);
        emit changed(n);
    }
    auto open = [&](int n) { return n >= 0 && n < m_count && !page(n).done && page(n).error.isEmpty(); };
    int n = -1;
    if (open(m_shown))
        n = m_shown;
    else if (m_shown >= 0 && page(m_shown).done && open(m_shown + 1))
        n = m_shown + 1;
    else if (m_all)
        for (int i = 0; i < m_count && n < 0; ++i)
            if (open(i))
                n = i;
    if (n < 0) {
        if (std::exchange(m_all, false))
            emit allDone();
        return;
    }
    if (!ready) {
        m_all = false;
        emit status(m_set.src == m_set.tgt ? ui("⚠ ภาษาต้นทางกับภาษาปลายทางเป็นภาษาเดียวกัน", "⚠ The original and the translation are the same language") : ui("⚠ ยังตั้งตัวแปลไม่ครบ (แท็บตัวแปล)", "⚠ The translator isn't set up yet (Translator tab)"));
        return;
    }
    m_busy = n;
    m_stop = std::make_shared<std::atomic<bool>>(false);
    const PageText had = page(n);
    run([this, n, s = m_set, had, fresh = m_fresh.contains(n), stop = m_stop] { work(n, s, had.paras, had.read, fresh, stop); });
}

// everything the window sees is changed on its own thread, and only while this work still counts
Book::Post Book::poster(const Stop &stop)
{
    return [this, stop](std::function<void()> f) {
        QMetaObject::invokeMethod(this, [stop, f = std::move(f)] { if (!*stop) f(); }, Qt::QueuedConnection);
    };
}

QVector<PageLine> Book::readPicture(const QImage &img, const QString &lang, const Post &post, const Stop &stop)
{
    if (!m_ocr || m_ocrLang != lang) {
        ocrDestroy(m_ocr);
        QString why;
        m_ocr = ocrCreate(lang, [&](const QString &t) { post([this, t] { emit status(t); }); }, &why);
        m_ocrLang = lang;
        if (!m_ocr)
            throw std::runtime_error(why.toStdString());
    }
    return ocrPage(m_ocr, img, [stop] { return stop->load(); });
}

void Book::translate(QVector<Para> &paras, const Settings &s, bool fresh, const Stop &stop, const std::function<void(qsizetype, const QString &)> &done,
                     const std::function<void(qsizetype)> &left)
{
    const QString pair = Memory::pair(s.src, s.tgt);
    QList<qsizetype> todo;
    for (qsizetype i = 0; i < paras.size(); ++i) {
        if (!paras[i].out.isEmpty())
            continue;
        const auto hit = s.library && !fresh ? m_memory->find(pair, paras[i].src, false) : std::nullopt;
        if (hit && s.fits(paras[i].src, hit->out, hit->human))
            done(i, paras[i].out = hit->out);
        else
            todo << i;
    }
    QNetworkAccessManager net;
    TranslateContext ctx = s.context();
    ctx.book = true;
    while (!todo.isEmpty()) {
        left(todo.size());
        QList<qsizetype> now;
        QStringList src, before;
        for (qsizetype size = 0; !todo.isEmpty() && (now.isEmpty() || size + paras[todo.first()].src.size() <= kAtOnce);) {
            now << todo.takeFirst();
            src << paras[now.last()].src;
            size += src.last().size();
        }
        for (qsizetype i = std::max<qsizetype>(0, now.first() - 2); i < now.first(); ++i)
            before << paras[i].src;
        const QStringList got = Translators::batch(s.translator(), ctx, src, before, &net, [stop] { return stop->load(); });
        for (qsizetype i = 0; i < got.size(); ++i) {
            done(now[i], paras[now[i]].out = got[i]);
            if (s.library && !langs::echoed(got[i], src[i], s.src, s.tgt))
                m_memory->put(pair, src[i], got[i], s.translator().label());
        }
    }
}

void Book::workPart(int n, const Settings &s, const QRectF &area, Stop stop)
{
    const Post post = poster(stop);
    auto say = [&](const QString &t) { post([this, t] { emit status(t); }); };
    // the part as it is now, on the window's thread
    auto change = [&](std::function<void(PagePart &)> f) {
        post([this, n, f = std::move(f)] {
            if (const auto it = m_parts.find(n); it != m_parts.end()) {
                f(*it);
                emit changed(n);
            }
        });
    };
    try {
        say(ui("กำลังอ่านส่วนที่คลุม…", "Reading the selected part…"));
        const QImage img = partImage(n, area);
        if (img.isNull())
            throw std::runtime_error(ui("เปิดหน้านี้ไม่ได้", "Can't open this page").toStdString());
        QVector<Para> paras = page::paragraphs(readPicture(img, s.src, post, stop), img.size());
        if (*stop)
            return;
        if (paras.isEmpty())
            throw std::runtime_error(ui("ไม่พบตัวหนังสือในส่วนที่คลุม (ลองคลุมให้กว้างขึ้น หรือดูว่าเลือกภาษาต้นทางถูกไหม)",
                                        "No text found in the selected part (try a larger one, or check the language you translate from)").toStdString());
        change([paras](PagePart &p) { p.paras = paras; p.read = true; });
        translate(paras, s, false, stop, [&](qsizetype i, const QString &out) { change([i, out](PagePart &p) { if (i < p.paras.size()) p.paras[i].out = out; }); },
                  [&](qsizetype) { say(ui("กำลังแปลส่วนที่คลุม…", "Translating the selected part…")); });
        change([](PagePart &p) { p.done = true; });
        say(ui("แปลส่วนที่คลุมเสร็จแล้ว", "Selected part translated"));
    } catch (const std::exception &e) {
        const QString why = QString::fromUtf8(e.what());
        change([why](PagePart &p) { p.error = why; p.done = true; });
        say(ui("⚠ ส่วนที่คลุม: ", "⚠ Selected part: ") + why);
    }
}

void Book::work(int n, const Settings &s, QVector<Para> paras, bool read, bool fresh, Stop stop)
{
    const Post post = poster(stop);
    auto say = [&](const QString &t) { post([this, t] { emit status(t); }); };
    try {
        if (!read) {
            say(ui("กำลังอ่านหน้า %1…", "Reading page %1…").arg(n + 1));
            const QImage img = image(n);
            if (img.isNull())
                throw std::runtime_error(ui("เปิดหน้านี้ไม่ได้", "Can't open this page").toStdString());
            QVector<PageLine> lines = ownText(n, img.size(), s.src);
            if (lines.isEmpty())
                lines = readPicture(img, s.src, post, stop);
            if (*stop)
                return;
            paras = page::paragraphs(lines, img.size());
            post([this, n, paras, size = img.size()] {
                PageText &t = m_text[n];
                t.paras = paras;
                t.size = size;
                t.read = true;
                emit changed(n);
            });
        }
        translate(paras, s, fresh, stop,
                  [&](qsizetype i, const QString &out) {
                      post([this, n, i, out] {
                          if (PageText &t = m_text[n]; i < t.paras.size())
                              t.paras[i].out = out;
                      });
                  },
                  [&](qsizetype left) {
                      post([this, n] { emit changed(n); });
                      say(ui("กำลังแปลหน้า %1 · เหลือ %2 ย่อหน้า", "Translating page %1 · %2 paragraphs left").arg(n + 1).arg(left));
                  });
        post([this, n] {
            m_text[n].done = true;
            m_fresh.remove(n);
            emit changed(n);
            emit status(m_all ? ui("แปลแล้ว %1 จาก %2 หน้า", "%1 of %2 pages translated").arg(donePages()).arg(m_count) : ui("แปลหน้า %1 เสร็จแล้ว", "Page %1 translated").arg(n + 1));
        });
    } catch (const std::exception &e) {
        post([this, n, why = QString::fromUtf8(e.what())] {
            m_text[n].error = why;
            m_all = false; // the next page would most likely fail the same way
            emit changed(n);
            emit status(ui("⚠ หน้า %1: %2", "⚠ Page %1: %2").arg(n + 1).arg(why));
        });
    }
}

QString Book::html(bool withSource) const
{
    QString s = QStringLiteral("<!DOCTYPE html><html lang=\"%1\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\">"
                               "<title>%2</title><style>body{max-width:42em;margin:2em auto;padding:0 1em;font:18px/1.8 'Leelawadee UI',sans-serif}"
                               "h2{font-size:14px;color:#888;border-top:1px solid #ccc;margin-top:3em}.s{color:#777;font-size:15px;margin-top:-.6em}</style></head><body><h1>%2</h1>\n")
                    .arg(m_set.tgt, m_title.toHtmlEscaped());
    for (int n = 0; n < m_count; ++n) {
        const PageText &t = page(n);
        if (t.paras.isEmpty())
            continue;
        s += ui("<h2>หน้า %1</h2>\n", "<h2>Page %1</h2>\n").arg(n + 1);
        for (const Para &p : t.paras) {
            s += QStringLiteral("<p>%1</p>\n").arg((p.out.isEmpty() ? p.src : p.out).toHtmlEscaped());
            if (withSource && !p.out.isEmpty())
                s += QStringLiteral("<p class=\"s\">%1</p>\n").arg(p.src.toHtmlEscaped());
        }
    }
    return s + QStringLiteral("</body></html>\n");
}
