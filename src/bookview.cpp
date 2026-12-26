#include "bookview.h"

#include "glossaryview.h"
#include "langs.h"
#include "memory.h"
#include "translators.h"
#include "ui.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QSplitter>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

// ------------------------------------------------------------------ the page

void PageView::setPage(const QImage &img)
{
    m_img = img;
    m_paras.clear();
    m_mark = -1;
    m_part = {};
    m_down = m_drag = false;
    setCursor(img.isNull() ? Qt::ArrowCursor : Qt::CrossCursor);
    fit(width());
    update();
}

void PageView::setParas(const QVector<Para> &paras, const QSize &on)
{
    m_paras = paras;
    m_on = on;
    update();
}

void PageView::fit(int w)
{
    setFixedSize(w, m_img.isNull() ? 10 : int(qint64(w) * m_img.height() / m_img.width()));
}

QRect PageView::place(int i) const
{
    if (i < 0 || i >= m_paras.size() || m_on.isEmpty())
        return {};
    const double kx = double(width()) / m_on.width(), ky = double(height()) / m_on.height();
    const QRect &r = m_paras[i].rect;
    return QRectF(r.x() * kx, r.y() * ky, r.width() * kx, r.height() * ky).toRect().adjusted(-3, -3, 3, 3);
}

void PageView::setPart(const QRectF &area)
{
    m_part = area;
    update();
}

void PageView::mark(int i)
{
    m_mark = i;
    update();
}

void PageView::paintEvent(QPaintEvent *)
{
    if (m_img.isNull())
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(rect(), m_img);
    if (const QRect r = place(m_mark); !r.isNull()) {
        p.setPen(QPen(QColor(0xD9, 0x9A, 0x00), 2));
        p.setBrush(QColor(0xF2, 0xC1, 0x4E, 60));
        p.drawRect(r);
    }
    const QRectF part = m_drag ? QRectF(QRect(m_from, m_to).normalized())
                               : QRectF(m_part.x() * width(), m_part.y() * height(), m_part.width() * width(), m_part.height() * height());
    if (!part.isEmpty()) {
        p.setPen(QPen(QColor(0x1E, 0x7F, 0xE0), 2, m_drag ? Qt::DashLine : Qt::SolidLine));
        p.setBrush(QColor(0x1E, 0x7F, 0xE0, m_drag ? 40 : 16));
        p.drawRect(part);
    }
}

void PageView::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton || m_img.isNull())
        return;
    m_from = m_to = e->pos();
    m_down = true;
    m_drag = false;
}

void PageView::mouseMoveEvent(QMouseEvent *e)
{
    if (!m_down)
        return;
    m_to = {std::clamp(e->pos().x(), 0, width() - 1), std::clamp(e->pos().y(), 0, height() - 1)};
    m_drag = m_drag || (m_to - m_from).manhattanLength() >= 8;
    if (m_drag) {
        emit dragging(m_to);
        update();
    }
}

void PageView::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton || !std::exchange(m_down, false))
        return;
    if (std::exchange(m_drag, false)) {
        const QRectF r = QRect(m_from, m_to).normalized();
        update();
        if (r.width() >= 8 && r.height() >= 8)
            emit chosen({r.x() / width(), r.y() / height(), r.width() / width(), r.height() / height()});
        return;
    }
    for (int i = 0; i < m_paras.size(); ++i)
        if (place(i).contains(e->pos())) {
            emit clicked(i);
            return;
        }
    emit clicked(-1);
}

// ------------------------------------------------------------------ the tab

BookTab::BookTab(Memory *memory, QNetworkAccessManager *net, QWidget *parent) : QWidget(parent), m_book(memory), m_net(net)
{
    auto *v = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    auto *openIt = new QPushButton(ui("เปิด PDF / รูป…", "Open PDF / pictures…"));
    m_prev = new QPushButton(QStringLiteral("◀"));
    m_next = new QPushButton(QStringLiteral("▶"));
    m_number = new QSpinBox;
    m_number->setKeyboardTracking(false);
    m_number->setPrefix(ui("หน้า ", "Page "));
    m_of = new QLabel;
    m_again = new QPushButton(ui("แปลหน้านี้ใหม่", "Translate again"));
    m_explain = new QPushButton(ui("อธิบายหน้านี้", "Explain page"));
    m_explain->setToolTip(ui("ให้ AI สรุปหน้านี้และอธิบายคำ ชื่อ หรือสำนวนที่ยาก",
                             "The AI sums up this page and explains its hard words, names and sayings"));
    m_source = new QCheckBox(ui("ต้นฉบับ", "Original"));
    m_save = new QPushButton;
    m_words = new GlossaryPicker;
    m_words->setToolTip(ui("คลังศัพท์ของเล่มนี้", "This book's glossary"));
    m_edit = new QPushButton(ui("แก้ศัพท์…", "Edit words…"));
    for (QWidget *w : {static_cast<QWidget *>(openIt), static_cast<QWidget *>(m_prev), static_cast<QWidget *>(m_number), static_cast<QWidget *>(m_of),
                       static_cast<QWidget *>(m_next)})
        top->addWidget(w);
    for (auto *b : {m_prev, m_next})
        b->setMaximumWidth(40);
    top->addStretch();
    for (QWidget *w : {static_cast<QWidget *>(m_words), static_cast<QWidget *>(m_edit), static_cast<QWidget *>(m_source), static_cast<QWidget *>(m_again), static_cast<QWidget *>(m_explain), static_cast<QWidget *>(m_save)})
        top->addWidget(w);
    v->addLayout(top);
    auto *split = new QSplitter;
    m_scroll = new QScrollArea;
    m_view = new PageView;
    m_scroll->setWidget(m_view);
    m_view->setToolTip(ui("ลากคลุมบางส่วนเพื่ออ่าน (OCR) และแปลเฉพาะตรงนั้น", "Drag over a part to read it (OCR) and translate just that"));
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn); // or the page changes size as it comes and goes
    m_scroll->viewport()->installEventFilter(this);
    m_text = new QTextBrowser;
    m_text->setOpenLinks(false);
    split->addWidget(m_scroll);
    split->addWidget(m_text);
    split->setSizes({500, 500});
    v->addWidget(split, 1);
    m_status = new QLabel(ui("เปิดไฟล์ PDF หรือรูปหน้าหนังสือ (เลือกหลายรูปได้) หรือลากมาวาง ใช้ได้ทั้งหน้าสแกนและตัวหนังสือแนวตั้ง · ลากเมาส์คลุมบางส่วนของหน้าเพื่ออ่านและแปลเฉพาะตรงนั้นได้",
                             "Open a PDF or pictures of pages (several at once is fine), or drop them here. Scans and text running down work too. Drag over part of a page to read and translate just that"));
    m_status->setWordWrap(true);
    m_status->setStyleSheet(QStringLiteral("color:#9aa3ad"));
    v->addWidget(m_status);

    connect(openIt, &QPushButton::clicked, this, [this] {
        const QString types = "*.pdf *." + Book::pictureTypes().join(" *.");
        const QStringList f = QFileDialog::getOpenFileNames(this, ui("เปิดหนังสือ", "Open a book"), {}, ui("PDF และรูปภาพ (%1)", "PDF and pictures (%1)").arg(types));
        if (!f.isEmpty())
            open(f);
    });
    connect(m_words, &GlossaryPicker::picked, this, &BookTab::useGlossary);
    connect(m_words, &GlossaryPicker::wantsNew, this, [this] {
        const QString title = m_book.title();
        m_words->refill(Memory::pair(m_set.src, m_set.tgt), m_set.glossary); // if nothing comes of it
        emit newGlossary(title);
    });
    connect(m_edit, &QPushButton::clicked, this, [this] { emit editGlossary(m_set.glossary); });
    connect(m_prev, &QPushButton::clicked, this, [this] { go(m_page - 1); });
    connect(m_next, &QPushButton::clicked, this, [this] { go(m_page + 1); });
    for (const auto &[key, step] : {std::pair(Qt::Key_PageUp, -1), std::pair(Qt::Key_PageDown, 1)})
        connect(new QShortcut(key, this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut), &QShortcut::activated, this, [this, step = step] { go(m_page + step); });
    connect(m_number, &QSpinBox::valueChanged, this, [this](int n) { go(n - 1); });
    connect(m_source, &QCheckBox::toggled, this, &BookTab::showText);
    connect(m_again, &QPushButton::clicked, this, [this] { m_book.again(m_page); });
    connect(m_explain, &QPushButton::clicked, this, &BookTab::explain);
    connect(m_save, &QPushButton::clicked, this, &BookTab::save);
    connect(m_view, &PageView::clicked, this, [this](int i) {
        mark(i);
        if (i >= 0)
            m_text->scrollToAnchor(QStringLiteral("p%1").arg(i));
    });
    connect(m_view, &PageView::dragging, this, [this](const QPoint &p) { m_scroll->ensureVisible(p.x(), p.y(), 0, 24); });
    connect(m_view, &PageView::chosen, this, [this](const QRectF &area) {
        mark(-1);
        m_book.readPart(m_page, area);
        m_text->verticalScrollBar()->setValue(0);
    });
    connect(m_text, &QTextBrowser::anchorClicked, this, [this](const QUrl &u) {
        if (u.toString() == "#part")
            m_book.dropPart(m_page);
        else
            mark(u.toString().mid(1).toInt());
    });
    connect(&m_book, &Book::changed, this, [this](int n) {
        if (n == m_page)
            showText();
        buttons();
    });
    connect(&m_book, &Book::status, m_status, &QLabel::setText);
    connect(&m_book, &Book::allDone, this, &BookTab::writeOut);
    buttons();
}

bool BookTab::takes(const QString &file)
{
    const QString s = QFileInfo(file).suffix().toLower();
    return s == "pdf" || Book::pictureTypes().contains(s);
}

void BookTab::setSettings(const Settings &s)
{
    if (s.src != m_set.src || s.tgt != m_set.tgt)
        m_explained.clear();
    m_set = s;
    takeWords();
}

static QString placesFile() { return store::dir() + QStringLiteral("/books.ini"); }

// the book's own set, not the one for watching
void BookTab::takeWords()
{
    const QString pair = Memory::pair(m_set.src, m_set.tgt);
    m_set.glossary = m_book.pages() ? QSettings(placesFile(), QSettings::IniFormat).value(QStringLiteral("glossary/") + m_book.key()).toString() : QString();
    m_set.words = glossaries::load(m_set.glossary, pair);
    m_words->refill(pair, m_set.glossary);
    m_book.setSettings(m_set);
    buttons();
}

void BookTab::renamedGlossary(const QString &from, const QString &to)
{
    QSettings s(placesFile(), QSettings::IniFormat);
    s.beginGroup(QStringLiteral("glossary"));
    for (const QString &k : s.childKeys())
        if (s.value(k).toString() == from)
            s.setValue(k, to);
}

void BookTab::useGlossary(const QString &name)
{
    if (!m_book.pages())
        return;
    QSettings(placesFile(), QSettings::IniFormat).setValue(QStringLiteral("glossary/") + m_book.key(), name);
    takeWords();
}

void BookTab::open(const QStringList &files)
{
    QString why, password;
    bool locked = false;
    m_page = -1;
    m_saveTo.clear();
    m_explained.clear();
    if (m_asking)
        m_asking->cancel();
    while (!m_book.open(files, password, &why, &locked)) {
        bool ok = false;
        if (locked)
            password = QInputDialog::getText(this, QStringLiteral("Angelia"), ui("รหัสผ่านของไฟล์นี้", "This file's password"), QLineEdit::Password, {}, &ok);
        if (!ok) {
            m_view->setPage({});
            m_text->clear();
            m_status->setText(QStringLiteral("⚠ ") + why);
            buttons();
            return;
        }
    }
    takeWords();
    const QSignalBlocker b(m_number);
    m_number->setRange(1, m_book.pages());
    m_of->setText(QStringLiteral("/ %1").arg(m_book.pages()));
    go(std::min(QSettings(placesFile(), QSettings::IniFormat).value(m_book.key(), 0).toInt(), m_book.pages() - 1)); // where it was left
}

void BookTab::go(int n)
{
    if (n < 0 || n >= m_book.pages() || n == m_page)
        return;
    m_page = n;
    const QSignalBlocker b(m_number);
    m_number->setValue(n + 1);
    m_view->setPage(m_book.image(n));
    m_view->fit(m_scroll->viewport()->width());
    m_scroll->verticalScrollBar()->setValue(0);
    m_text->clear();
    m_book.show(n);
    showText();
    m_text->verticalScrollBar()->setValue(0);
    buttons();
    QSettings(placesFile(), QSettings::IniFormat).setValue(m_book.key(), n);
}

void BookTab::showText()
{
    if (m_page < 0)
        return;
    const PageText &t = m_book.page(m_page);
    m_view->setParas(t.paras, t.size);
    QString h;
    const PagePart *part = m_book.part(m_page);
    m_view->setPart(part ? part->area : QRectF());
    if (part) { // with what was read: a wrong letter there is why a translation is odd
        const QString grey = QStringLiteral("#8a929c");
        h += QStringLiteral("<table width=\"100%\" cellpadding=\"10\" bgcolor=\"%1\"><tr><td><p style=\"color:#1e7fe0;font-size:13px\">%2 &nbsp; <a href=\"#part\" style=\"color:%3\">%4</a></p>")
                 .arg(palette().color(QPalette::AlternateBase).name(), ui("ส่วนที่คลุม", "Selected part"), grey, ui("ปิด", "Close"));
        if (!part->error.isEmpty())
            h += QStringLiteral("<p>⚠ %1</p>").arg(part->error.toHtmlEscaped());
        else if (!part->read)
            h += QStringLiteral("<p style=\"color:%1\">%2</p>").arg(grey, ui("กำลังอ่าน…", "Reading…"));
        for (const Para &p : part->paras) {
            if (!p.out.isEmpty())
                h += QStringLiteral("<p style=\"line-height:150%;font-size:16px\">%1</p>").arg(p.out.toHtmlEscaped());
            h += QStringLiteral("<p style=\"color:%1;font-size:14px\">%2</p>").arg(grey, p.src.toHtmlEscaped());
        }
        h += QStringLiteral("</td></tr></table>");
    }
    if (const QString e = m_explained.value(m_page); !e.isEmpty())
        h += QStringLiteral("<table width=\"100%\" cellpadding=\"10\" bgcolor=\"%1\"><tr><td>%2</td></tr></table>").arg(palette().color(QPalette::AlternateBase).name(), e.toHtmlEscaped().replace(u'\n', QStringLiteral("<br>")));
    if (!t.error.isEmpty())
        h += QStringLiteral("<p>⚠ %1</p>").arg(t.error.toHtmlEscaped());
    for (int i = 0; i < t.paras.size(); ++i) {
        const Para &p = t.paras[i];
        const bool own = p.out.isEmpty();
        h += QStringLiteral("<p style=\"line-height:150%;font-size:16px\"><a name=\"p%1\"></a><a href=\"#%1\" style=\"text-decoration:none;color:%2\">%3</a></p>")
                 .arg(i).arg(own ? QStringLiteral("#8a929c") : palette().color(QPalette::Text).name(), (own ? p.src : p.out).toHtmlEscaped());
        if (!own && m_source->isChecked())
            h += QStringLiteral("<p style=\"color:#8a929c;font-size:14px\">%1</p>").arg(p.src.toHtmlEscaped());
    }
    if (t.read && t.paras.isEmpty())
        h += QStringLiteral("<p style=\"color:#8a929c\">%1</p>")
                 .arg(ui("ไม่พบตัวหนังสือ%1ในหน้านี้ (ถ้ามี ลองดูว่าเลือกภาษาต้นทางถูกไหม)", "No %1text found on this page (if there is some, check the language you translate from)")
                          .arg(m_set.src == "auto" || !langs::find(m_set.src) ? QString() : ui("ภาษา%1", "%1 ").arg(langs::name(*langs::find(m_set.src)))));
    const int at = m_text->verticalScrollBar()->value();
    m_text->setHtml(h);
    m_text->verticalScrollBar()->setValue(at);
}

void BookTab::mark(int i)
{
    m_view->mark(i);
    if (const QRect r = m_view->place(i); !r.isNull())
        m_scroll->ensureVisible(r.center().x(), r.center().y(), 0, m_scroll->viewport()->height() / 3);
}

bool BookTab::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_scroll->viewport() && e->type() == QEvent::Resize)
        m_view->fit(m_scroll->viewport()->width());
    return QWidget::eventFilter(o, e);
}

void BookTab::buttons()
{
    const bool any = m_book.pages() > 0;
    m_prev->setEnabled(m_page > 0);
    m_next->setEnabled(any && m_page + 1 < m_book.pages());
    m_number->setEnabled(any);
    const bool read = any && !m_book.page(m_page).paras.isEmpty();
    m_again->setEnabled(read);
    m_explain->setEnabled(read && !m_asking && m_set.translator().kind != "deepl");
    m_save->setEnabled(any);
    m_words->setEnabled(any);
    m_edit->setEnabled(any && !m_words->name().isEmpty());
    m_save->setText(m_book.translatingAll() ? ui("หยุด (%1/%2)", "Stop (%1/%2)").arg(m_book.donePages()).arg(m_book.pages()) : ui("แปลทั้งเล่ม…", "Whole book…"));
}

void BookTab::explain()
{
    QStringList src;
    for (const Para &p : m_book.page(m_page).paras)
        src << p.src;
    if (!m_set.translator().valid()) {
        m_status->setText(ui("⚠ ยังตั้งตัวแปลไม่ครบ (แท็บตัวแปล)", "⚠ The translator isn't set up yet (Translator tab)"));
        return;
    }
    const int n = m_page;
    m_status->setText(ui("กำลังอธิบายหน้า %1…", "Explaining page %1…").arg(n + 1));
    TranslateJob *job = Translators::ask(m_set.translator(), Translators::explainPrompt(m_set.context(), src.join(u'\n')), src.join(u'\n'), m_net, this);
    m_asking = job;
    buttons();
    connect(job, &TranslateJob::done, this, [this, job, n](const QString &t, const QString &err) {
        job->deleteLater();
        if (job != m_asking)
            return;
        m_asking = nullptr;
        buttons();
        if (!err.isEmpty() || t.isEmpty()) {
            m_status->setText(ui("⚠ อธิบายไม่ได้: ", "⚠ Can't explain: ") + (err.isEmpty() ? ui("ตัวแปลไม่ตอบ", "the translator didn't answer") : err));
            return;
        }
        m_explained.insert(n, t);
        m_status->setText(ui("อธิบายหน้า %1 แล้ว", "Page %1 explained").arg(n + 1));
        if (n == m_page) {
            showText();
            m_text->verticalScrollBar()->setValue(0);
        }
    });
}

void BookTab::save()
{
    if (m_book.translatingAll()) {
        m_book.translateAll(false);
        m_saveTo.clear();
        m_status->setText(ui("หยุดแล้ว หน้าที่แปลไปแล้วอยู่ในคลัง ทำต่อได้ภายหลัง",
                             "Stopped. The pages done are in the library: go on whenever you like"));
        buttons();
        return;
    }
    m_saveTo = QFileDialog::getSaveFileName(this, ui("แปลทั้งเล่มแล้วบันทึกเป็น", "Translate the whole book and save as"), QStringLiteral("%1.%2.html").arg(m_book.title(), m_set.tgt),
                                            ui("หน้าเว็บ (*.html)", "Web page (*.html)"));
    if (m_saveTo.isEmpty())
        return;
    m_book.translateAll(true);
    buttons();
}

void BookTab::writeOut()
{
    buttons();
    if (m_saveTo.isEmpty())
        return;
    QSaveFile f(std::exchange(m_saveTo, {}));
    if (!f.open(QIODevice::WriteOnly) || f.write(m_book.html(m_source->isChecked()).toUtf8()) < 0 || !f.commit()) {
        m_status->setText(ui("⚠ เขียนไฟล์ไม่ได้: ", "⚠ Can't write the file: ") + f.errorString());
        return;
    }
    m_status->setText(ui("บันทึกแล้ว: ", "Saved: ") + f.fileName());
    QDesktopServices::openUrl(QUrl::fromLocalFile(f.fileName()));
}
