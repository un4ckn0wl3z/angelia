#include "mainwindow.h"

#include "audio.h"
#include "bookview.h"
#include "glossaryview.h"
#include "files.h"
#include "hotkeys.h"
#include "langs.h"
#include "overlay.h"
#include "picker.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QThread>
#include <QUrl>
#include <QVBoxLayout>

enum { kStartStop = 1, kToggle, kAgain, kPick };

static QLabel *note(const QString &s)
{
    auto *l = new QLabel(s);
    l->setWordWrap(true);
    l->setStyleSheet(QStringLiteral("color:#9aa3ad"));
    l->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum); // or a form gives it all the room left
    return l;
}

static void select(QComboBox *c, const QVariant &data)
{
    const int i = c->findData(data);
    if (i >= 0)
        c->setCurrentIndex(i);
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("Angelia " ANGELIA_VERSION " — แปลเสียงและซับแบบเรียลไทม์"));
    setAcceptDrops(true);
    m_set.load();
    m_net = new QNetworkAccessManager(this);
    m_memory = std::make_unique<Memory>(store::dir() + QStringLiteral("/library.db"));
    m_live = new Live(m_net, m_memory.get(), this);
    m_overlay = new Overlay;
    m_keys = new Hotkeys(this);

    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    auto *row = new QHBoxLayout;
    m_src = new QComboBox;
    m_tgt = new QComboBox;
    for (const auto &[code, name] : langs::sources())
        m_src->addItem(name, code);
    for (const auto &[code, name] : langs::targets())
        m_tgt->addItem(name, code);
    select(m_src, m_set.src);
    select(m_tgt, m_set.tgt);
    row->addWidget(new QLabel(QStringLiteral("แปลจาก")));
    row->addWidget(m_src, 1);
    row->addWidget(new QLabel(QStringLiteral("→  เป็น")));
    row->addWidget(m_tgt, 1);
    v->addLayout(row);
    auto *tabs = new QTabWidget;
    tabs->addTab(buildLive(), QStringLiteral("ดูสด"));
    tabs->addTab(buildFiles(), QStringLiteral("ไฟล์ / ลิงก์"));
    m_book = new BookTab(m_memory.get(), m_net);
    tabs->addTab(m_book, QStringLiteral("หนังสือ"));
    m_glossary = new GlossaryTab;
    m_glossary->setPair(pairNow());
    tabs->addTab(buildTranslator(), QStringLiteral("ตัวแปล"));
    tabs->addTab(m_glossary, QStringLiteral("คลังศัพท์"));
    connect(m_glossary, &GlossaryTab::changed, this, &MainWindow::takeWords); // the book's too
    connect(m_glossary, &GlossaryTab::renamed, this, [this](const QString &from, const QString &to) {
        if (m_set.glossary == from)
            m_set.glossary = to;
        BookTab::renamedGlossary(from, to);
    });
    auto edit = [this, tabs](const QString &name) {
        m_glossary->edit(name);
        tabs->setCurrentWidget(m_glossary);
    };
    connect(m_book, &BookTab::editGlossary, this, edit);
    connect(m_book, &BookTab::newGlossary, this, [this, edit](const QString &title) {
        if (const QString name = m_glossary->create(title); !name.isEmpty()) {
            m_book->useGlossary(name);
            edit(name);
        }
    });
    tabs->addTab(buildLook(), QStringLiteral("การแสดงผล"));
    tabs->addTab(buildHistory(), QStringLiteral("ประวัติ"));
    tabs->addTab(buildLibrary(), QStringLiteral("คลังคำแปล"));
    connect(tabs, &QTabWidget::currentChanged, this, [this, tabs] {
        if (tabs->currentWidget()->isAncestorOf(m_library))
            showLibrary();
    });
    v->addWidget(tabs, 1);
    setCentralWidget(w);
    resize(860, 620);

    connect(m_src, &QComboBox::currentIndexChanged, this, &MainWindow::languageChanged);
    connect(m_tgt, &QComboBox::currentIndexChanged, this, &MainWindow::languageChanged);
    connect(m_live, &Live::showText, this, [this](const QString &out, const QString &src, bool final) {
        m_overlay->showText(out, src, {}, final);
        m_out->setText(out);
        m_out->setStyleSheet(final ? QStringLiteral("font-size:20px;color:#ffffff") : QStringLiteral("font-size:20px;color:#c8c8c8"));
    });
    connect(m_live, &Live::hideText, m_overlay, &Overlay::hideText);
    connect(m_live, &Live::heard, this, [this](const QString &s, double) { m_heard->setText(s.isEmpty() ? QStringLiteral("—") : s); });
    connect(m_live, &Live::status, m_status, &QLabel::setText);
    connect(m_live, &Live::failed, this, &MainWindow::stopped);
    connect(m_live, &Live::lineChanged, this, [this](const Line &l) {
        addHistory(l);
        if (!l.final || !l.error.isEmpty())
            return;
        QString t = (m_set.mode == "audio" ? QStringLiteral("ถอดเสียง %1 ms") : QStringLiteral("อ่าน %1 ms")).arg(l.readMs, 0, 'f', 0);
        if (l.cached)
            t += QStringLiteral(" · จาก%1 ขึ้นทันที").arg(l.by.isEmpty() ? QStringLiteral("บรรทัดก่อน") : l.by);
        else if (l.doneMs >= 0)
            t += QStringLiteral(" · คำแรก %1 ms · เสร็จ %2 ms · %3").arg(l.firstMs, 0, 'f', 0).arg(l.doneMs, 0, 'f', 0).arg(m_set.translator().label());
        m_timing->setText(t);
    });
    connect(m_keys, &Hotkeys::pressed, this, [this](int id) {
        if (id == kStartStop)
            startStop();
        else if (id == kToggle)
            m_overlayOn->toggle();
        else if (id == kAgain)
            m_live->retranslate();
        else if (id == kPick)
            pick(m_set.mode == "audio");
    });
    QStringList taken;
    const std::pair<int, const char *> keys[] = {{kStartStop, "Ctrl+Alt+S"}, {kToggle, "Ctrl+Alt+T"}, {kAgain, "Ctrl+Alt+R"}, {kPick, "Ctrl+Alt+A"}};
    for (const auto &[id, k] : keys)
        if (!m_keys->add(id, QKeySequence(QLatin1String(k))))
            taken << QLatin1String(k);
#ifdef _WIN32
    if (!taken.isEmpty())
        m_status->setText(QStringLiteral("ปุ่มลัดถูกโปรแกรมอื่นใช้อยู่ (Hermes?): ") + taken.join(", "));
#endif
    m_save.setSingleShot(true);
    m_save.setInterval(500);
    connect(&m_save, &QTimer::timeout, this, [this] { m_set.save(); });

    fillDevices();
    fillScreens();
    providerToUi();
    modeChanged();
}

MainWindow::~MainWindow()
{
    m_live->stop();
    cancelJobs();
    if (m_worker)
        m_worker->wait();
    delete m_live; // its threads end first
    delete m_overlay;
    delete m_book; // before the library it uses
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (m_worker && QMessageBox::question(this, QStringLiteral("Angelia"), QStringLiteral("ยังแปลไฟล์ไม่เสร็จ ปิดเลยไหม?")) != QMessageBox::Yes) {
        e->ignore();
        return;
    }
    m_live->stop();
    cancelJobs();
    uiToProvider();
    m_set.save();
    m_overlay->hide();
    e->accept();
    QApplication::quit();
}

// ------------------------------------------------------------------ live

QWidget *MainWindow::buildLive()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    m_liveForm = new QFormLayout;
    m_mode = new QComboBox;
    m_mode->addItem(QStringLiteral("ฟังเสียง — คลิปไม่มีซับ"), "audio");
    m_mode->addItem(QStringLiteral("อ่านซับบนจอ — คลิปมีซับ, ซับฝังในภาพ, เกม"), "screen");
    select(m_mode, m_set.mode);
    m_liveForm->addRow(QStringLiteral("วิธี"), m_mode);
    m_deviceRow = new QWidget;
    auto *dr = new QHBoxLayout(m_deviceRow);
    dr->setContentsMargins(0, 0, 0, 0);
    m_devices = new QComboBox;
    auto *again = new QPushButton(QStringLiteral("หาใหม่"));
    dr->addWidget(m_devices, 1);
    dr->addWidget(again);
    m_liveForm->addRow(QStringLiteral("เสียงจาก"), m_deviceRow);
    m_drafts = new QCheckBox(QStringLiteral("แปลระหว่างที่ยังพูดอยู่ (ขึ้นเร็วกว่า แต่เรียกตัวแปลบ่อยขึ้น)"));
    m_drafts->setChecked(m_set.drafts);
    connect(m_drafts, &QCheckBox::toggled, this, [this](bool on) {
        m_set.drafts = on;
        applySettings();
    });
    m_liveForm->addRow({}, m_drafts);
    m_screens = new QComboBox;
    m_liveForm->addRow(QStringLiteral("จอ"), m_screens);
    v->addLayout(m_liveForm);

    auto *b = new QHBoxLayout;
    m_pickArea = new QPushButton(QStringLiteral("เลือกพื้นที่ซับ  (Ctrl+Alt+A)"));
    m_pickOut = new QPushButton(QStringLiteral("เลือกที่วางคำแปล"));
    m_start = new QPushButton(QStringLiteral("เริ่มแปล  (Ctrl+Alt+S)"));
    for (auto *x : {m_pickArea, m_pickOut, m_start})
        x->setMinimumHeight(40);
    QFont f = m_start->font();
    f.setPointSizeF(f.pointSizeF() * 1.2);
    f.setBold(true);
    m_start->setFont(f);
    m_overlayOn = new QCheckBox(QStringLiteral("แสดงคำแปล  (Ctrl+Alt+T)"));
    m_overlayOn->setChecked(true);
    b->addWidget(m_pickArea);
    b->addWidget(m_pickOut);
    b->addWidget(m_start, 1);
    b->addWidget(m_overlayOn);
    v->addLayout(b);
    m_areas = note({});
    v->addWidget(m_areas);

    auto *now = new QGroupBox(QStringLiteral("ตอนนี้"));
    auto *lf = new QFormLayout(now);
    for (QLabel **l : {&m_heard, &m_out, &m_timing}) {
        *l = new QLabel(QStringLiteral("—"));
        (*l)->setWordWrap(true);
        (*l)->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    m_out->setStyleSheet(QStringLiteral("font-size:20px"));
    m_timing->setStyleSheet(QStringLiteral("color:#9aa3ad"));
    lf->addRow(QStringLiteral("ต้นฉบับ"), m_heard);
    lf->addRow(QStringLiteral("แปล"), m_out);
    lf->addRow(QStringLiteral("เวลา"), m_timing);
    v->addWidget(now);
    m_status = note(QStringLiteral("พร้อม"));
    v->addWidget(m_status);
    v->addStretch();

    connect(m_mode, &QComboBox::currentIndexChanged, this, [this] {
        m_set.mode = m_mode->currentData().toString();
        if (m_live->running())
            startStop();
        modeChanged();
    });
    connect(again, &QPushButton::clicked, this, &MainWindow::fillDevices);
    connect(m_devices, &QComboBox::activated, this, [this] {
        m_set.audioDevice = m_devices->currentData().toString();
        m_save.start();
        if (m_live->running())
            m_live->startAudio();
    });
    connect(m_screens, &QComboBox::activated, this, [this] {
        m_set.screen = m_screens->currentData().toString();
        m_set.area = m_set.output = {};
        if (m_live->running() && m_set.mode == "screen")
            startStop();
        applySettings();
    });
    connect(m_pickArea, &QPushButton::clicked, this, [this] { pick(false); });
    connect(m_pickOut, &QPushButton::clicked, this, [this] { pick(true); });
    connect(m_start, &QPushButton::clicked, this, &MainWindow::startStop);
    connect(m_overlayOn, &QCheckBox::toggled, m_overlay, &Overlay::setEnabledByUser);
    return w;
}

void MainWindow::fillDevices()
{
    QString why;
    const auto list = audio::devices(&why);
    m_devices->clear();
    m_devices->addItem(QStringLiteral("เสียงที่เครื่องเล่นอยู่ (อัตโนมัติ)"), QString());
    for (const auto &d : list)
        m_devices->addItem((d.microphone ? QStringLiteral("ไมค์: ") : QStringLiteral("ลำโพง: ")) + d.name, d.id);
    select(m_devices, m_set.audioDevice);
    if (list.isEmpty())
        m_status->setText(QStringLiteral("⚠ ไม่พบอุปกรณ์เสียง: ") + (why.isEmpty() ? QStringLiteral("ต่อลำโพงหรือหูฟังก่อน") : why));
}

void MainWindow::fillScreens()
{
    m_screens->clear();
    for (QScreen *s : QGuiApplication::screens()) {
        const QSize px = s->size() * s->devicePixelRatio();
        m_screens->addItem(QStringLiteral("%1 — %2×%3").arg(s->name()).arg(px.width()).arg(px.height()), s->name());
    }
    if (m_screens->findData(m_set.screen) < 0) {
        m_set.screen = QGuiApplication::primaryScreen()->name();
        m_set.area = m_set.output = {};
    }
    select(m_screens, m_set.screen);
}

QScreen *MainWindow::screenNow() const
{
    for (QScreen *s : QGuiApplication::screens())
        if (s->name() == m_set.screen)
            return s;
    return QGuiApplication::primaryScreen();
}

void MainWindow::modeChanged()
{
    const bool sound = m_set.mode == "audio";
    m_deviceRow->setVisible(sound);
    m_liveForm->labelForField(m_deviceRow)->setVisible(sound);
    m_drafts->setVisible(sound);
    m_pickArea->setVisible(!sound);
    m_place->setEnabled(!sound);
    applySettings();
}

void MainWindow::showAreas()
{
    auto box = [](const QRect &r) { return QStringLiteral("%1×%2 ที่ (%3, %4)").arg(r.width()).arg(r.height()).arg(r.x()).arg(r.y()); };
    QString s;
    if (m_set.mode == "screen")
        s = m_set.area.isEmpty() ? QStringLiteral("ยังไม่ได้เลือกพื้นที่ซับ · ") : QStringLiteral("ซับเดิม %1 · ").arg(box(m_set.area));
    m_areas->setText(s + (m_set.output.isEmpty() ? QStringLiteral("คำแปลวางอัตโนมัติ") : QStringLiteral("คำแปล %1").arg(box(m_set.output))));
}

void MainWindow::placeOverlay()
{
    QScreen *s = screenNow();
    const QSize px = s->size() * s->devicePixelRatio();
    // by itself, with sound: the middle of the lower part, over the video's own subtitle place
    const QRect low(px.width() / 6, px.height() * 78 / 100, px.width() * 2 / 3, px.height() * 14 / 100);
    const bool sound = m_set.mode == "audio";
    const QRect out = m_set.output.isEmpty() && sound ? low : m_set.output;
    m_overlay->setLook(SubtitleLook::from(m_set), out.isEmpty() ? m_set.place : QStringLiteral("custom"));
    m_overlay->setArea(s, sound ? out : m_set.area, out);
}

void MainWindow::takeWords()
{
    m_words->refill(pairNow(), m_set.glossary);
    m_set.words = glossaries::load(m_set.glossary, pairNow());
    applySettings();
}

void MainWindow::applySettings()
{
    m_live->setSettings(m_set);
    m_book->setSettings(m_set);
    placeOverlay();
    showAreas();
    m_save.start();
}

void MainWindow::pick(bool outputOnly)
{
    auto *p = new AreaPicker(screenNow(), m_set.area, m_set.output, outputOnly);
    connect(p, &AreaPicker::picked, this, [this, outputOnly](const QRect &area, const QRect &output) {
        if (!outputOnly)
            m_set.area = area;
        m_set.output = output;
        const bool on = m_live->running();
        if (on && !outputOnly)
            startStop();
        applySettings();
        if (on && !outputOnly)
            startStop();
    });
    p->show();
    p->raise();
    p->activateWindow();
}

void MainWindow::startStop()
{
    if (m_live->running()) {
        m_live->stop();
        stopped(QStringLiteral("หยุดแล้ว"));
        return;
    }
    uiToProvider();
    if (!m_set.translator().valid()) {
        m_status->setText(QStringLiteral("⚠ ยังตั้งตัวแปลไม่ครบ (แท็บตัวแปล)"));
        return;
    }
    if (m_set.mode == "screen" && m_set.area.isEmpty()) {
        pick(false);
        return;
    }
    applySettings();
    m_status->setText(QStringLiteral("กำลังเริ่ม…"));
    if (m_set.mode == "audio") {
        m_live->startAudio();
    } else {
        delete m_source;
        m_source = makeScreenSource(m_set.screen, this);
        CaptureOptions o;
        o.fps = 20;
        m_source->setOptions(o);
        QString why;
        if (!m_live->startScreen(m_source, &why)) {
            stopped(QStringLiteral("⚠ จับภาพจอไม่ได้: ") + why);
            return;
        }
    }
    m_start->setText(QStringLiteral("หยุด  (Ctrl+Alt+S)"));
}

void MainWindow::stopped(const QString &why)
{
    m_status->setText(why);
    m_start->setText(QStringLiteral("เริ่มแปล  (Ctrl+Alt+S)"));
}

void MainWindow::languageChanged()
{
    m_set.src = m_src->currentData().toString();
    m_set.tgt = m_tgt->currentData().toString();
    showLibrary();
    const bool on = m_live->running();
    if (on)
        startStop(); // other models may be needed
    m_glossary->setPair(pairNow());
    takeWords();
    if (on)
        startStop();
}

// ------------------------------------------------------------------ files

QWidget *MainWindow::buildFiles()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->addWidget(note(QStringLiteral("ลากไฟล์วิดีโอ เสียง หรือซับมาวาง หรือวางลิงก์คลิป → ได้ไฟล์ .srt ที่แปลแล้วไว้ข้างไฟล์เดิม "
                                     "(มีซับก็แปลจากซับ ไม่มีก็ถอดจากเสียง)")));
    auto *row = new QHBoxLayout;
    auto *link = new QLineEdit;
    link->setPlaceholderText(QStringLiteral("https://www.bilibili.com/video/…"));
    auto *add = new QPushButton(QStringLiteral("เพิ่มลิงก์"));
    auto *open = new QPushButton(QStringLiteral("เลือกไฟล์…"));
    row->addWidget(link, 1);
    row->addWidget(add);
    row->addWidget(open);
    v->addLayout(row);
    m_list = new QListWidget;
    m_list->setAlternatingRowColors(true);
    v->addWidget(m_list, 1);
    auto *low = new QHBoxLayout;
    auto *two = new QCheckBox(QStringLiteral("ซับ 2 ภาษา"));
    two->setChecked(m_set.bilingual);
    auto *cookies = new QComboBox;
    cookies->addItem(QStringLiteral("ไม่ใช้"), "");
    for (const char *b : {"firefox", "chrome", "edge", "brave"})
        cookies->addItem(b, b);
    select(cookies, m_set.cookies);
    cookies->setToolTip(QStringLiteral("Bilibili ให้ซับ AI เฉพาะคนที่ล็อกอิน (Chrome / Edge บน Windows มักอ่านคุกกี้ไม่ได้ ใช้ Firefox)"));
    auto *folder = new QPushButton(QStringLiteral("ที่เก็บคลิป…"));
    folder->setToolTip(m_set.downloadDir);
    auto *cancel = new QPushButton(QStringLiteral("ยกเลิกทั้งหมด"));
    low->addWidget(two);
    low->addSpacing(16);
    low->addWidget(new QLabel(QStringLiteral("ล็อกอินเว็บจาก")));
    low->addWidget(cookies);
    low->addWidget(folder);
    low->addStretch();
    low->addWidget(cancel);
    v->addLayout(low);

    auto addLink = [this, link] {
        if (const QString s = link->text().trimmed(); !s.isEmpty())
            addJob(s);
        link->clear();
    };
    connect(add, &QPushButton::clicked, this, addLink);
    connect(link, &QLineEdit::returnPressed, this, addLink);
    connect(open, &QPushButton::clicked, this, [this] {
        const QString types = "*." + (files::mediaTypes() + files::subtitleTypes()).join(" *.");
        for (const QString &f : QFileDialog::getOpenFileNames(this, QStringLiteral("เลือกไฟล์"), {}, QStringLiteral("วิดีโอ เสียง ซับ (%1);;ทุกไฟล์ (*)").arg(types)))
            addJob(f);
    });
    connect(two, &QCheckBox::toggled, this, [this](bool on) {
        m_set.bilingual = on;
        m_save.start();
    });
    connect(cookies, &QComboBox::activated, this, [this, cookies] {
        m_set.cookies = cookies->currentData().toString();
        m_save.start();
    });
    connect(folder, &QPushButton::clicked, this, [this, folder] {
        const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("ที่เก็บคลิป"), m_set.downloadDir);
        if (d.isEmpty())
            return;
        m_set.downloadDir = d;
        folder->setToolTip(d);
        m_save.start();
    });
    connect(cancel, &QPushButton::clicked, this, &MainWindow::cancelJobs);
    connect(m_list, &QListWidget::itemDoubleClicked, this, [](QListWidgetItem *i) {
        if (const QString p = i->data(Qt::UserRole).toString(); !p.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(p).path()));
    });
    return w;
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *e)
{
    QStringList book;
    for (const QUrl &u : e->mimeData()->urls()) {
        if (u.isLocalFile() && BookTab::takes(u.toLocalFile()))
            book << u.toLocalFile();
        else
            addJob(u.isLocalFile() ? u.toLocalFile() : u.toString());
    }
    auto *tabs = findChild<QTabWidget *>();
    if (book.isEmpty()) {
        tabs->setCurrentIndex(1);
    } else {
        tabs->setCurrentWidget(m_book);
        m_book->open(book);
    }
}

static QString jobText(const QString &source, const QString &state)
{
    return (source.startsWith("http") ? source : QFileInfo(source).fileName()) + QStringLiteral("\n    ") + state;
}

void MainWindow::addJob(const QString &source)
{
    auto *i = new QListWidgetItem(jobText(source, QStringLiteral("รอคิว")), m_list);
    m_jobs.append({source, i});
    nextJob();
}

void MainWindow::nextJob()
{
    if (m_worker || m_jobs.isEmpty())
        return;
    uiToProvider();
    const Job j = m_jobs.takeFirst();
    m_workItem = j.item;
    m_cancel = std::make_shared<std::atomic<bool>>(false);
    struct Result {
        QString path, error;
    };
    auto result = std::make_shared<Result>();
    m_worker = QThread::create([this, result, s = m_set, source = j.source, item = j.item, cancel = m_cancel] {
        try {
            result->path = files::process(
                source, s, s.library ? m_memory.get() : nullptr,
                [&](const QString &t) { QMetaObject::invokeMethod(this, [=] { item->setText(jobText(source, t)); }, Qt::QueuedConnection); },
                [&] { return cancel->load(); });
        } catch (const std::exception &e) {
            result->error = QString::fromUtf8(e.what());
        }
    });
    connect(m_worker, &QThread::finished, this, [this, result, j] {
        m_worker->deleteLater();
        m_worker = nullptr;
        if (result->error.isEmpty()) {
            j.item->setData(Qt::UserRole, result->path);
            j.item->setText(jobText(j.source, QStringLiteral("✓ %1  (ดับเบิลคลิกเพื่อเปิดโฟลเดอร์)").arg(QFileInfo(result->path).fileName())));
        } else {
            j.item->setText(jobText(j.source, QStringLiteral("⚠ ") + result->error));
        }
        nextJob();
    });
    m_worker->start();
}

void MainWindow::cancelJobs()
{
    for (const Job &j : std::as_const(m_jobs))
        j.item->setText(jobText(j.source, QStringLiteral("ยกเลิกแล้ว")));
    m_jobs.clear();
    if (m_cancel)
        *m_cancel = true;
}

// ------------------------------------------------------------------ translator

QWidget *MainWindow::buildTranslator()
{
    auto *w = new QWidget;
    auto *f = new QFormLayout(w);
    m_provider = new QComboBox;
    m_provider->addItem(QStringLiteral("Ollama — ในเครื่อง"), "ollama");
    m_provider->addItem(QStringLiteral("Ollama Cloud"), "ollama_cloud");
    m_provider->addItem(QStringLiteral("API แบบ OpenAI (OpenAI, Gemini, LM Studio …)"), "openai");
    m_provider->addItem(QStringLiteral("DeepL"), "deepl");
    select(m_provider, m_set.provider);
    m_url = new QLineEdit;
    m_key = new QLineEdit;
    m_key->setEchoMode(QLineEdit::Password);
    m_model = new QComboBox;
    m_model->setEditable(true);
    auto *fetch = new QPushButton(QStringLiteral("ดึงรายชื่อ"));
    auto *mr = new QHBoxLayout;
    mr->addWidget(m_model, 1);
    mr->addWidget(fetch);
    auto *test = new QPushButton(QStringLiteral("ทดสอบแปล"));
    m_test = new QLabel;
    m_test->setWordWrap(true);
    m_providerNote = note({});
    m_topic = new QPlainTextEdit(m_set.topic);
    m_topic->setMaximumHeight(110);
    m_topic->setPlaceholderText(QStringLiteral("เช่น คอร์สกีตาร์โปร่ง\n击勾弦 = แฮมเมอร์ออน/พูลออฟ"));
    f->addRow(QStringLiteral("ตัวแปล"), m_provider);
    f->addRow(QStringLiteral("URL"), m_url);
    f->addRow(QStringLiteral("API key"), m_key);
    f->addRow(QStringLiteral("รุ่น (model)"), mr);
    f->addRow({}, m_providerNote);
    f->addRow(test, m_test);
    m_words = new GlossaryPicker;
    m_words->refill(pairNow(), m_set.glossary);
    m_set.words = glossaries::load(m_set.glossary, pairNow());
    connect(m_words, &GlossaryPicker::picked, this, [this](const QString &name) {
        m_set.glossary = name;
        takeWords();
    });
    connect(m_words, &GlossaryPicker::wantsNew, this, [this] {
        if (const QString name = m_glossary->create(); !name.isEmpty()) {
            m_set.glossary = name;
            findChild<QTabWidget *>()->setCurrentWidget(m_glossary);
        }
        takeWords();
    });
    f->addRow(QStringLiteral("คลังศัพท์"), m_words);
    f->addRow({}, note(QStringLiteral("ใช้ตอนดูสดและแปลไฟล์ ส่วนหนังสือเลือกแยกแต่ละเล่มในแท็บหนังสือ (DeepL ไม่รองรับ)")));
    f->addRow(QStringLiteral("หัวข้อ / คำศัพท์"), m_topic);
    f->addRow({}, note(QStringLiteral("บอกว่าคลิปเกี่ยวกับอะไรและอยากให้แปลคำไหนว่าอะไร ช่วยให้แปลตรงขึ้น")));

    connect(m_provider, &QComboBox::currentIndexChanged, this, [this] {
        uiToProvider();
        m_set.provider = m_provider->currentData().toString();
        providerToUi();
        applySettings();
    });
    connect(fetch, &QPushButton::clicked, this, &MainWindow::fetchModels);
    connect(test, &QPushButton::clicked, this, &MainWindow::testTranslator);
    connect(m_model, &QComboBox::activated, this, [this] {
        uiToProvider();
        applySettings();
    });
    connect(m_topic, &QPlainTextEdit::textChanged, this, [this] {
        m_set.topic = m_topic->toPlainText();
        m_save.start();
    });
    return w;
}

void MainWindow::providerToUi()
{
    const TranslatorConfig c = m_set.translator();
    m_url->setText(c.url);
    m_key->setText(c.key);
    m_model->clear();
    m_model->setEditText(c.model);
    m_model->setEnabled(c.kind != "deepl");
    m_key->setEnabled(m_set.provider != "ollama");
    m_key->setPlaceholderText(m_key->isEnabled() ? QString() : QStringLiteral("ไม่ต้องใช้"));
    static const QHash<QString, QString> notes{
        {"ollama", QStringLiteral("ฟรี ไม่ส่งอะไรออกนอกเครื่อง ความเร็วขึ้นกับการ์ดจอ: รุ่นต้องใส่ใน VRAM ได้ทั้งหมด")},
        {"ollama_cloud", QStringLiteral("รุ่นใหญ่บนเซิร์ฟเวอร์ของ Ollama ใช้ API key จาก ollama.com ส่งเฉพาะข้อความ ไม่ส่งเสียงหรือภาพ")},
        {"openai", QStringLiteral("Gemini: https://generativelanguage.googleapis.com/v1beta/openai")},
        {"deepl", QStringLiteral("เว้น URL ว่างไว้ได้")}};
    m_providerNote->setText(notes.value(m_set.provider));
    m_test->clear();
}

void MainWindow::uiToProvider()
{
    TranslatorConfig &c = m_set.providers[m_set.provider];
    c.url = m_url->text().trimmed();
    c.key = m_key->text().trimmed();
    c.model = m_model->currentText().trimmed();
    m_live->setSettings(m_set);
    m_book->setSettings(m_set);
    m_save.start();
}

void MainWindow::fetchModels()
{
    uiToProvider();
    if (m_set.provider == "deepl")
        return;
    m_test->setText(QStringLiteral("กำลังดึงรายชื่อ…"));
    auto *job = Translators::models(m_set.translator(), m_net, this);
    connect(job, &TranslateJob::done, this, [this, job](const QString &names, const QString &err) {
        job->deleteLater();
        const QStringList l = names.split(u'\n', Qt::SkipEmptyParts);
        m_test->setText(err.isEmpty() ? QStringLiteral("พบ %1 รุ่น").arg(l.size()) : QStringLiteral("⚠ ") + err);
        if (l.isEmpty())
            return;
        const QString now = m_model->currentText();
        m_model->clear();
        m_model->addItems(l);
        m_model->setEditText(now);
    });
}

void MainWindow::testTranslator()
{
    uiToProvider();
    if (!m_set.translator().valid()) {
        m_test->setText(QStringLiteral("⚠ ใส่ข้อมูลให้ครบก่อน"));
        return;
    }
    static const QHash<QString, QString> samples{{"zh", QStringLiteral("今天我们来学习C和弦")}, {"yue", QStringLiteral("今日我哋學C和弦")},
                                                 {"ja", QStringLiteral("今日はCコードを練習します")}, {"ko", QStringLiteral("오늘은 C 코드를 배워요")},
                                                 {"th", QStringLiteral("วันนี้เราจะมาเรียนคอร์ด C กัน")}};
    const QString line = samples.value(m_set.src, QStringLiteral("Today we learn the C chord"));
    m_test->setText(QStringLiteral("กำลังแปล…"));
    TranslateRequest r{m_set.context(), {}, line};
    auto *job = Translators::start(m_set.translator(), r, m_net, this);
    connect(job, &TranslateJob::done, this, [this, job, line](const QString &t, const QString &err) {
        job->deleteLater();
        const double ms = double(QDateTime::currentMSecsSinceEpoch() - job->m_started);
        m_test->setText(err.isEmpty() ? QStringLiteral("%1 → %2   (%3 ms)").arg(line, t).arg(ms, 0, 'f', 0) : QStringLiteral("⚠ ") + err);
    });
}

// ------------------------------------------------------------------ look

QWidget *MainWindow::buildLook()
{
    auto *w = new QWidget;
    auto *f = new QFormLayout(w);
    auto *font = new QFontComboBox;
    font->setCurrentFont(QFont(m_set.font));
    auto *px = new QSpinBox;
    px->setRange(12, 96);
    px->setSuffix(" px");
    px->setValue(m_set.fontPx);
    auto *bg = new QSlider(Qt::Horizontal);
    bg->setRange(0, 100);
    bg->setValue(m_set.bgOpacity);
    m_place = new QComboBox;
    m_place->addItem(QStringLiteral("ใต้ซับเดิม"), "below");
    m_place->addItem(QStringLiteral("เหนือซับเดิม"), "above");
    m_place->addItem(QStringLiteral("ทับซับเดิม"), "cover");
    select(m_place, m_set.place);
    auto *src = new QCheckBox(QStringLiteral("แสดงต้นฉบับใต้คำแปล"));
    src->setChecked(m_set.showSource);
    auto color = [this](QColor Settings::*which) {
        auto *b = new QPushButton;
        auto paint = [this, b, which] {
            b->setStyleSheet(QStringLiteral("background:%1;min-width:60px;min-height:22px;border:1px solid #666").arg((m_set.*which).name()));
        };
        paint();
        connect(b, &QPushButton::clicked, this, [this, which, paint] {
            const QColor c = QColorDialog::getColor(m_set.*which, this);
            if (!c.isValid())
                return;
            m_set.*which = c;
            paint();
            applySettings();
        });
        return b;
    };
    auto *try_ = new QPushButton(QStringLiteral("ดูตัวอย่างบนจอ 5 วินาที"));
    f->addRow(QStringLiteral("แบบอักษร"), font);
    f->addRow(QStringLiteral("ขนาด"), px);
    f->addRow(QStringLiteral("สีตัวหนังสือ"), color(&Settings::color));
    f->addRow(QStringLiteral("สีขอบ"), color(&Settings::outline));
    f->addRow(QStringLiteral("พื้นหลังทึบ"), bg);
    f->addRow(QStringLiteral("ที่วาง (อ่านซับบนจอ)"), m_place);
    f->addRow({}, src);
    f->addRow({}, try_);
    f->addRow({}, note(QStringLiteral("คำแปลอยู่เหนือทุกหน้าต่าง คลิกทะลุได้ และไม่ติดในภาพที่จับจอ (Windows 10 2004 ขึ้นไป) — "
                                     "เกมต้องเป็น borderless / windowed")));

    connect(font, &QFontComboBox::currentFontChanged, this, [this](const QFont &x) {
        m_set.font = x.family();
        applySettings();
    });
    connect(px, &QSpinBox::valueChanged, this, [this](int x) {
        m_set.fontPx = x;
        applySettings();
    });
    connect(bg, &QSlider::valueChanged, this, [this](int x) {
        m_set.bgOpacity = x;
        applySettings();
    });
    connect(m_place, &QComboBox::activated, this, [this] {
        m_set.place = m_place->currentData().toString();
        applySettings();
    });
    connect(src, &QCheckBox::toggled, this, [this](bool on) {
        m_set.showSource = on;
        applySettings();
    });
    connect(try_, &QPushButton::clicked, this, [this] {
        placeOverlay();
        m_overlay->showText(QStringLiteral("วันนี้เรามาเรียนคอร์ด C กัน"), QStringLiteral("今天我们来学习C和弦"), {}, true);
        QTimer::singleShot(5000, this, [this] {
            if (!m_live->running())
                m_overlay->hideText();
        });
    });
    return w;
}

// ------------------------------------------------------------------ history

QWidget *MainWindow::buildHistory()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->addWidget(note(QStringLiteral("ดับเบิลคลิกคำแปลเพื่อแก้ — คำที่คุณแก้จะเก็บในคลังและใช้แทนครั้งต่อไป")));
    m_history = new QTableWidget(0, 4);
    m_history->setHorizontalHeaderLabels({QStringLiteral("เวลา"), QStringLiteral("ต้นฉบับ"), QStringLiteral("แปล"), QStringLiteral("โดย")});
    m_history->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_history->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_history->verticalHeader()->hide();
    connect(m_history, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *i) {
        const QString pair = i->data(Qt::UserRole).toString(), out = i->text().trimmed();
        if (m_filling || i->column() != 2 || pair.isEmpty() || out.isEmpty())
            return;
        const QString src = m_history->item(i->row(), 1)->text();
        m_memory->put(pair, src, out, QStringLiteral("คุณ"), true);
        if (pair == pairNow())
            m_live->corrected(src, out);
        m_filling = true;
        m_history->item(i->row(), 3)->setText(QStringLiteral("คุณ"));
        m_filling = false;
    });
    m_history->setAlternatingRowColors(true);
    m_history->setWordWrap(true);
    v->addWidget(m_history);
    auto *clear = new QPushButton(QStringLiteral("ล้างประวัติ"));
    v->addWidget(clear, 0, Qt::AlignRight);
    connect(clear, &QPushButton::clicked, this, [this] {
        m_history->setRowCount(0);
        m_rows.clear();
    });
    return w;
}

// ------------------------------------------------------------------ library

QWidget *MainWindow::buildLibrary()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    auto *use = new QCheckBox(QStringLiteral("เก็บคำแปลลงคลัง และใช้คำแปลจากคลังเมื่อเจอประโยคเดิม"));
    use->setChecked(m_set.library);
    v->addWidget(use);
    auto *top = new QHBoxLayout;
    m_find = new QLineEdit;
    m_find->setPlaceholderText(QStringLiteral("ค้นหาในต้นฉบับหรือคำแปล"));
    m_find->setClearButtonEnabled(true);
    m_libraryInfo = note({});
    top->addWidget(m_find, 1);
    top->addWidget(m_libraryInfo);
    v->addLayout(top);
    m_library = new QTableWidget(0, 3);
    m_library->setHorizontalHeaderLabels({QStringLiteral("ต้นฉบับ"), QStringLiteral("แปล (ดับเบิลคลิกเพื่อแก้)"), QStringLiteral("โดย")});
    m_library->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_library->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_library->verticalHeader()->hide();
    m_library->setSelectionBehavior(QTableWidget::SelectRows);
    m_library->setAlternatingRowColors(true);
    v->addWidget(m_library, 1);
    auto *low = new QHBoxLayout;
    auto *del = new QPushButton(QStringLiteral("ลบแถวที่เลือก"));
    auto *out = new QPushButton(QStringLiteral("ส่งออก…"));
    auto *in = new QPushButton(QStringLiteral("นำเข้า…"));
    in->setToolTip(QStringLiteral("ไฟล์จาก Angelia หรือ pack ของ Hermes (อังกฤษ → ไทย)"));
    low->addWidget(del);
    low->addStretch();
    low->addWidget(in);
    low->addWidget(out);
    v->addLayout(low);

    connect(use, &QCheckBox::toggled, this, [this](bool on) {
        m_set.library = on;
        applySettings();
    });
    connect(m_find, &QLineEdit::textChanged, this, &MainWindow::showLibrary);
    connect(m_library, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *i) {
        if (m_filling || i->column() != 1)
            return;
        const QString src = m_library->item(i->row(), 0)->text(), text = i->text().trimmed();
        if (!text.isEmpty()) {
            m_memory->put(pairNow(), src, text, QStringLiteral("คุณ"), true);
            m_live->corrected(src, text);
        }
        QTimer::singleShot(0, this, &MainWindow::showLibrary); // not while the cell is still being edited
    });
    connect(del, &QPushButton::clicked, this, [this] {
        QStringList srcs;
        for (const QModelIndex &i : m_library->selectionModel()->selectedRows())
            srcs << m_library->item(i.row(), 0)->text();
        if (srcs.isEmpty() || QMessageBox::question(this, QStringLiteral("Angelia"), QStringLiteral("ลบ %1 บรรทัดออกจากคลัง?").arg(srcs.size())) != QMessageBox::Yes)
            return;
        m_memory->remove(pairNow(), srcs);
        showLibrary();
    });
    connect(out, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("ส่งออกคลัง"), QStringLiteral("angelia-%1-%2.jsonl").arg(m_set.src, m_set.tgt),
                                                          QStringLiteral("คลังคำแปล (*.jsonl)"));
        if (path.isEmpty())
            return;
        QSaveFile f(path);
        const QByteArray all = m_memory->save(pairNow());
        if (!f.open(QIODevice::WriteOnly) || f.write(all) != all.size() || !f.commit())
            QMessageBox::warning(this, QStringLiteral("Angelia"), QStringLiteral("เขียนไฟล์ไม่ได้: ") + f.errorString());
    });
    connect(in, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("นำเข้าคลัง"), {}, QStringLiteral("คลังคำแปล (*.jsonl);;ทุกไฟล์ (*)"));
        QFile f(path);
        if (path.isEmpty())
            return;
        QString err;
        int n = 0;
        if (f.open(QIODevice::ReadOnly))
            n = m_memory->load(pairNow(), f.readAll(), &err);
        else
            err = f.errorString();
        showLibrary();
        QMessageBox::information(this, QStringLiteral("Angelia"), err.isEmpty() ? QStringLiteral("เพิ่มหรือปรับปรุง %1 บรรทัด").arg(n) : err);
    });
    return w;
}

void MainWindow::showLibrary()
{
    constexpr int kMost = 500;
    const auto rows = m_memory->list(pairNow(), m_find->text().trimmed(), kMost);
    m_filling = true;
    m_library->setRowCount(int(rows.size()));
    for (int r = 0; r < rows.size(); ++r) {
        const auto &e = rows[r];
        const QString cells[] = {e.src, e.out, e.by};
        for (int c = 0; c < 3; ++c) {
            auto *i = new QTableWidgetItem(cells[c]);
            i->setToolTip(cells[c]);
            if (c != 1)
                i->setFlags(i->flags() & ~Qt::ItemIsEditable);
            m_library->setItem(r, c, i);
        }
    }
    m_filling = false;
    m_libraryInfo->setText(!m_memory->error().isEmpty() ? QStringLiteral("⚠ เปิดไฟล์คลังไม่ได้ จะจำแค่ครั้งนี้: ") + m_memory->error()
                           : rows.size() == kMost       ? QStringLiteral("แสดง %1 จากทั้งหมด %2 บรรทัด").arg(kMost).arg(m_memory->count(pairNow()))
                                                        : QStringLiteral("ทั้งหมด %1 บรรทัด").arg(m_memory->count(pairNow())));
}

void MainWindow::addHistory(const Line &l)
{
    m_filling = true;
    if (!m_rows.contains(l.id)) {
        const int r = m_history->rowCount();
        m_history->insertRow(r);
        const QString cells[] = {QTime::currentTime().toString("HH:mm:ss"), l.src, QStringLiteral("…"), QString()};
        for (int c = 0; c < 4; ++c) {
            auto *i = new QTableWidgetItem(cells[c]);
            if (c != 2 || !l.final)
                i->setFlags(i->flags() & ~Qt::ItemIsEditable);
            m_history->setItem(r, c, i);
        }
        m_rows.insert(l.id, r);
    }
    if (!l.final) {
        m_filling = false;
        return;
    }
    const int r = m_rows.value(l.id);
    QTableWidgetItem *out = m_history->item(r, 2);
    out->setText(l.error.isEmpty() ? l.out : QStringLiteral("⚠ ") + l.error);
    if (l.error.isEmpty()) { // can be put right from now on
        out->setData(Qt::UserRole, pairNow());
        out->setFlags(out->flags() | Qt::ItemIsEditable);
    }
    m_history->item(r, 3)->setText(l.by);
    m_filling = false;
    m_history->resizeRowToContents(r);
    m_history->scrollToBottom();
}
