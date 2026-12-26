#include "glossaryview.h"

#include "files.h"
#include "ui.h"

#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

static const QString kNew = QStringLiteral("\n"); // no set can have this name

GlossaryPicker::GlossaryPicker(QWidget *parent) : QComboBox(parent)
{
    setMinimumContentsLength(12);
    setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    connect(this, &QComboBox::activated, this, [this] {
        if (name() == kNew)
            emit wantsNew();
        else
            emit picked(name());
    });
}

void GlossaryPicker::refill(const QString &pair, const QString &now)
{
    clear();
    addItem(ui("ไม่ใช้คลังศัพท์", "No glossary"), QString());
    for (const QString &n : glossaries::names(pair))
        addItem(n, n);
    addItem(ui("＋ สร้างชุดใหม่…", "＋ New glossary…"), kNew);
    setCurrentIndex(std::max(0, findData(now)));
}

GlossaryTab::GlossaryTab(QWidget *parent) : QWidget(parent)
{
    auto *v = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    m_sets = new QComboBox;
    auto *add = new QPushButton(ui("สร้างชุดใหม่…", "New…"));
    m_rename = new QPushButton(ui("เปลี่ยนชื่อ…", "Rename…"));
    m_remove = new QPushButton(ui("ลบชุดนี้", "Delete"));
    top->addWidget(m_sets, 1);
    for (auto *b : {add, m_rename, m_remove})
        top->addWidget(b);
    v->addLayout(top);
    m_about = new QLineEdit;
    m_about->setMaxLength(300);
    m_about->setPlaceholderText(ui("เกี่ยวกับอะไร เช่น ปรัชญาเต๋า สมัยโบราณ (ไม่ใส่ก็ได้)",
                                   "What it's about, such as Taoist philosophy, ancient times (optional)"));
    v->addWidget(m_about);
    m_table = new QTableWidget(0, 2);
    m_table->setHorizontalHeaderLabels({ui("คำต้นฉบับ", "Original word"), ui("ให้แปลว่า (ใช้ / คั่นถ้าได้หลายแบบ)", "Translate as (/ between, if several will do)")});
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_table->verticalHeader()->hide();
    m_table->setAlternatingRowColors(true);
    v->addWidget(m_table, 1);
    auto *low = new QHBoxLayout;
    m_del = new QPushButton(ui("ลบแถวที่เลือก", "Delete selected rows"));
    auto *in = new QPushButton(ui("เปิดจากไฟล์…", "Open from file…"));
    in->setToolTip(ui("ไฟล์ข้อความ บรรทัดละคำ เช่น 道 = เต๋า (คั่นด้วย = แท็บ หรือจุลภาคก็ได้)",
                      "A text file, one word a line, such as 道 = Tao (a tab or a comma between works too)"));
    m_export = new QPushButton(ui("เซฟเป็นไฟล์…", "Save to file…"));
    m_info = new QLabel;
    m_info->setStyleSheet(QStringLiteral("color:#9aa3ad"));
    low->addWidget(m_del);
    low->addWidget(m_info, 1);
    low->addWidget(in);
    low->addWidget(m_export);
    v->addLayout(low);

    connect(m_sets, &QComboBox::activated, this, [this] {
        m_name = m_sets->currentData().toString();
        show();
    });
    connect(add, &QPushButton::clicked, this, [this] { create(); });
    connect(m_rename, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const QString to = QInputDialog::getText(this, QStringLiteral("Angelia"), ui("ชื่อใหม่", "New name"), QLineEdit::Normal, m_name, &ok).trimmed();
        if (!ok || to.isEmpty() || to == m_name)
            return;
        const QString from = m_name, name = glossaries::freeName(to);
        if (!glossaries::rename(from, name)) {
            QMessageBox::warning(this, QStringLiteral("Angelia"), ui("เปลี่ยนชื่อไม่ได้", "Can't rename it"));
            return;
        }
        m_name = name;
        emit renamed(from, name);
        emit changed();
        setPair(m_pair);
    });
    connect(m_remove, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, QStringLiteral("Angelia"), ui("ลบคลังศัพท์ \"%1\"?", "Delete the glossary \"%1\"?").arg(m_name)) != QMessageBox::Yes)
            return;
        glossaries::remove(m_name);
        m_name.clear();
        emit changed();
        setPair(m_pair);
    });
    connect(m_del, &QPushButton::clicked, this, [this] {
        QList<int> rows;
        for (const QModelIndex &i : m_table->selectionModel()->selectedIndexes())
            if (!rows.contains(i.row()))
                rows << i.row();
        std::sort(rows.rbegin(), rows.rend());
        m_filling = true;
        for (const int r : std::as_const(rows))
            m_table->removeRow(r);
        m_filling = false;
        keep();
    });
    connect(in, &QPushButton::clicked, this, &GlossaryTab::importFile);
    connect(m_export, &QPushButton::clicked, this, &GlossaryTab::exportFile);
    connect(m_about, &QLineEdit::editingFinished, this, [this] {
        if (m_about->isModified())
            keep();
        m_about->setModified(false);
    });
    connect(m_table, &QTableWidget::itemChanged, this, [this] {
        if (!m_filling)
            keep();
    });
}

void GlossaryTab::setPair(const QString &pair)
{
    m_pair = pair;
    const QStringList all = glossaries::names(pair);
    m_sets->clear();
    for (const QString &n : all)
        m_sets->addItem(n, n);
    if (!all.contains(m_name))
        m_name = all.value(0);
    m_sets->setCurrentIndex(m_sets->findData(m_name));
    m_sets->setPlaceholderText(ui("ยังไม่มีคลังศัพท์ของคู่ภาษานี้", "No glossary for these languages yet"));
    show();
}

void GlossaryTab::edit(const QString &name)
{
    m_name = name;
    setPair(m_pair);
}

QString GlossaryTab::create(const QString &suggested)
{
    QString name = suggested;
    if (name.isEmpty()) {
        name = QInputDialog::getText(this, QStringLiteral("Angelia"), ui("ชื่อชุด เช่น ชื่อหนังสือหรือชื่อคอร์ส", "A name, such as the book's or the course's")).trimmed();
        if (name.isEmpty())
            return {};
    }
    name = glossaries::freeName(name);
    QString why;
    if (!glossaries::save(name, {m_pair, {}, {}}, &why)) {
        QMessageBox::warning(this, QStringLiteral("Angelia"), ui("เขียนไฟล์ไม่ได้: ", "Can't write the file: ") + why);
        return {};
    }
    edit(name);
    emit changed();
    return name;
}

void GlossaryTab::addRow(const Term &t)
{
    const int r = m_table->rowCount();
    m_table->insertRow(r);
    m_table->setItem(r, 0, new QTableWidgetItem(t.src));
    m_table->setItem(r, 1, new QTableWidgetItem(t.out));
}

void GlossaryTab::show()
{
    const bool any = !m_name.isEmpty();
    const Glossary g = glossaries::load(m_name, m_pair);
    m_filling = true;
    m_table->setRowCount(0);
    for (const Term &t : g.terms)
        addRow(t);
    if (any)
        addRow({}); // always one to write in
    m_filling = false;
    m_about->setText(g.about);
    for (QWidget *w : {static_cast<QWidget *>(m_about), static_cast<QWidget *>(m_table), static_cast<QWidget *>(m_rename), static_cast<QWidget *>(m_remove),
                       static_cast<QWidget *>(m_del), static_cast<QWidget *>(m_export)})
        w->setEnabled(any);
    m_info->setText(any ? ui("%1 คำ · บันทึกให้เอง", "%1 words · saved as you type").arg(g.terms.size()) : QString());
}

void GlossaryTab::keep()
{
    if (m_name.isEmpty())
        return;
    Glossary g{m_pair, m_about->text().simplified(), {}};
    int half = 0, twice = 0;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        auto text = [&](int c) { return m_table->item(r, c) ? m_table->item(r, c)->text().simplified() : QString(); };
        // "=" ends the original in the file
        const Term t{text(0).remove(u'='), text(1)};
        if (t.src.isEmpty() != t.out.isEmpty())
            ++half;
        else if (t.src.isEmpty())
            continue;
        else if (std::any_of(g.terms.begin(), g.terms.end(), [&](const Term &o) { return o.src == t.src; }))
            ++twice;
        else
            g.terms << t;
    }
    QString why;
    if (!glossaries::save(m_name, g, &why)) {
        m_info->setText(ui("⚠ เขียนไฟล์ไม่ได้: ", "⚠ Can't write the file: ") + why);
        return;
    }
    m_info->setText(ui("%1 คำ · บันทึกแล้ว", "%1 words · saved").arg(g.terms.size()) + (half ? ui(" · ⚠ %1 แถวยังไม่ครบ", " · ⚠ %1 rows incomplete").arg(half) : QString()) +
                    (twice ? ui(" · ⚠ %1 แถวซ้ำ ใช้แถวแรก", " · ⚠ %1 rows repeated, the first is used").arg(twice) : QString()));
    const int last = m_table->rowCount() - 1;
    if (last < 0 || !m_table->item(last, 0)->text().isEmpty() || !m_table->item(last, 1)->text().isEmpty()) {
        m_filling = true;
        addRow({});
        m_filling = false;
    }
    emit changed();
}

void GlossaryTab::importFile()
{
    const QString path = QFileDialog::getOpenFileName(this, ui("เปิดคลังศัพท์", "Open a glossary"), {}, ui("คลังศัพท์ (*.txt *.csv *.tsv);;ทุกไฟล์ (*)", "Glossary (*.txt *.csv *.tsv);;All files (*)"));
    if (path.isEmpty())
        return;
    QFile f(path);
    Glossary g = f.open(QIODevice::ReadOnly) ? Glossary::read(files::decode(f.readAll())) : Glossary();
    QString why;
    if (g.terms.isEmpty())
        why = f.isOpen() ? ui("ไม่พบคำในไฟล์นี้ (ต้องเป็นบรรทัดละคำ เช่น 道 = เต๋า)",
                              "No words found in this file (it should have one a line, such as 道 = Tao)") : f.errorString();
    else if (!g.pair.isEmpty() && g.pair != m_pair)
        why = ui("ไฟล์นี้เป็นคู่ภาษา %1 แต่ตอนนี้เลือก %2 อยู่: เปลี่ยนภาษาด้านบนก่อน",
                 "This file is for %1 but %2 is chosen now: change the languages at the top first").arg(QString(g.pair).replace(u'>', u'→'), QString(m_pair).replace(u'>', u'→'));
    g.pair = m_pair;
    const QString name = glossaries::freeName(QFileInfo(path).completeBaseName());
    if (why.isEmpty() && glossaries::save(name, g, &why)) {
        edit(name);
        emit changed();
        return;
    }
    QMessageBox::warning(this, QStringLiteral("Angelia"), why);
}

void GlossaryTab::exportFile()
{
    const QString path = QFileDialog::getSaveFileName(this, ui("เซฟคลังศัพท์", "Save the glossary"), m_name + QStringLiteral(".txt"), ui("คลังศัพท์ (*.txt)", "Glossary (*.txt)"));
    if (path.isEmpty())
        return;
    QSaveFile f(path);
    const QByteArray b = glossaries::load(m_name, m_pair).write().toUtf8();
    if (!f.open(QIODevice::WriteOnly) || f.write(b) != b.size() || !f.commit())
        QMessageBox::warning(this, QStringLiteral("Angelia"), ui("เขียนไฟล์ไม่ได้: ", "Can't write the file: ") + f.errorString());
}
