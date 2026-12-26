#include "picker.h"
#include "ui.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>

AreaPicker::AreaPicker(QScreen *screen, const QRect &dialogue, const QRect &output, bool outputOnly)
    : m_screen(screen), m_step(outputOnly ? 1 : 0), m_outputOnly(outputOnly)
{
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    setAttribute(Qt::WA_DeleteOnClose);
    setCursor(Qt::CrossCursor);
    m_shot = screen->grabWindow(0).toImage();
    if (!outputOnly)
        m_dialogue = toLogical(dialogue);
    m_output = toLogical(output);
    setGeometry(screen->geometry());
}

QRect AreaPicker::toPixels(const QRect &l) const
{
    const double d = m_screen->devicePixelRatio();
    return l.isEmpty() ? QRect() : QRect(int(l.x() * d), int(l.y() * d), int(l.width() * d), int(l.height() * d));
}

QRect AreaPicker::toLogical(const QRect &p) const
{
    const double d = m_screen->devicePixelRatio();
    return p.isEmpty() ? QRect() : QRect(int(p.x() / d), int(p.y() / d), int(p.width() / d), int(p.height() / d));
}

void AreaPicker::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.drawImage(rect(), m_shot);
    p.fillRect(rect(), QColor(0, 0, 0, 110));
    auto box = [&](const QRect &r, const QColor &c, const QString &label) {
        if (r.isEmpty())
            return;
        p.drawImage(r, m_shot, toPixels(r)); // the inside as it is
        p.setPen(QPen(c, 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);
        QFont f = font();
        f.setPixelSize(14);
        f.setBold(true);
        p.setFont(f);
        p.fillRect(QRect(r.left(), r.top() - 22, QFontMetrics(f).horizontalAdvance(label) + 12, 22), c);
        p.setPen(Qt::black);
        p.drawText(QRect(r.left() + 6, r.top() - 22, 400, 22), Qt::AlignVCenter, label);
    };
    box(m_dialogue, QColor(0xF2, 0xC1, 0x4E), ui("ซับเดิม", "Original"));
    box(m_output, QColor(0x7E, 0xE0, 0x8E), ui("คำแปล", "Translation"));
    QFont f = font();
    f.setPixelSize(18);
    p.setFont(f);
    p.setPen(Qt::white);
    const QString help = m_outputOnly ? ui("ลากกรอบที่จะให้คำแปลขึ้น      Enter: เสร็จ   S: วางอัตโนมัติ (กลางล่างของจอ)   Esc: ยกเลิก",
                                           "Drag a box where the translation should show      Enter: done   S: automatic (bottom of the screen)   Esc: cancel") :
        m_step == 0 ? ui("1/2  ลากกรอบรอบที่ซับเดิมขึ้น (เผื่อ 2 บรรทัด)      Enter: ต่อไป   Esc: ยกเลิก",
                         "1/2  Drag a box around where the subtitles show (room for 2 lines)      Enter: next   Esc: cancel")
                    : ui("2/2  ลากกรอบที่จะให้คำแปลขึ้น (ไม่ทับซับเดิม)      Enter: เสร็จ   S: วางอัตโนมัติ (ใต้/เหนือซับเดิม)   Backspace: ย้อน",
                         "2/2  Drag a box where the translation should show (not over the original)      Enter: done   S: automatic (below/above the original)   Backspace: back");
    p.fillRect(QRect(0, 0, width(), 44), QColor(0, 0, 0, 180));
    p.drawText(QRect(16, 0, width() - 32, 44), Qt::AlignVCenter, help);
}

void AreaPicker::mousePressEvent(QMouseEvent *e)
{
    m_from = e->position().toPoint();
    m_drag = true;
}

void AreaPicker::mouseMoveEvent(QMouseEvent *e)
{
    if (!m_drag)
        return;
    const QRect r = QRect(m_from, e->position().toPoint()).normalized();
    cur() = r;
    update();
}

void AreaPicker::mouseReleaseEvent(QMouseEvent *e)
{
    if (!m_drag)
        return;
    m_drag = false;
    QRect r = QRect(m_from, e->position().toPoint()).normalized();
    if (r.width() < 12 || r.height() < 8) // a click: not a box
        return;
    cur() = r;
    if (m_step < 1)
        ++m_step;
    update();
}

QRect &AreaPicker::cur() { return m_step == 0 ? m_dialogue : m_output; }

void AreaPicker::keyPressEvent(QKeyEvent *e)
{
    switch (e->key()) {
    case Qt::Key_Escape:
        emit cancelled();
        close();
        return;
    case Qt::Key_Backspace:
        if (m_step > 0 && !m_outputOnly)
            --m_step;
        update();
        return;
    case Qt::Key_S:
        if (m_step >= 1)
            cur() = {};
        [[fallthrough]];
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (m_dialogue.isEmpty() && !m_outputOnly)
            return;
        if (m_step < 1) {
            ++m_step;
            update();
            return;
        }
        emit picked(toPixels(m_dialogue), toPixels(m_output));
        close();
        return;
    default:
        QWidget::keyPressEvent(e);
    }
}
