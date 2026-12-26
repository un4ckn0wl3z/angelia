#pragma once
// The tab for reading a book: the page on the left, its translation on the right.

#include "book.h"

#include <QHash>
#include <QPointer>
#include <QWidget>

class GlossaryPicker;
class QCheckBox;
class QLabel;
class QNetworkAccessManager;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QTextBrowser;
class TranslateJob;

class PageView : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
    void setPage(const QImage &img);
    void setParas(const QVector<Para> &paras, const QSize &on);
    void mark(int para); // -1: none
    QRect place(int para) const; // here, in the widget
    void fit(int width);
    void setPart(const QRectF &area); // 0–1 of the page; empty: none
signals:
    void clicked(int para);
    void dragging(const QPoint &at);
    void chosen(const QRectF &area); // dragged over

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;

private:
    QImage m_img;
    QVector<Para> m_paras;
    QSize m_on;
    int m_mark = -1;
    QRectF m_part;
    QPoint m_from, m_to;
    bool m_down = false, m_drag = false;
};

class BookTab : public QWidget {
    Q_OBJECT
public:
    BookTab(Memory *memory, QNetworkAccessManager *net, QWidget *parent = nullptr);
    void setSettings(const Settings &s);
    void open(const QStringList &files);
    void useGlossary(const QString &name); // for this book
    static void renamedGlossary(const QString &from, const QString &to);
    static bool takes(const QString &file); // a PDF or a picture

signals:
    void newGlossary(const QString &name); // one for this book, please
    void editGlossary(const QString &name);

protected:
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    void go(int page);
    void showText();
    void mark(int para);
    void explain();
    void takeWords();
    void save();
    void writeOut();
    void buttons();

    Book m_book;
    QNetworkAccessManager *m_net;
    Settings m_set;
    int m_page = -1;
    QHash<int, QString> m_explained;
    QPointer<TranslateJob> m_asking;
    QString m_saveTo;

    PageView *m_view;
    QScrollArea *m_scroll;
    QTextBrowser *m_text;
    QSpinBox *m_number;
    QLabel *m_of, *m_status;
    QCheckBox *m_source;
    GlossaryPicker *m_words;
    QPushButton *m_edit;
    QPushButton *m_prev, *m_next, *m_again, *m_explain, *m_save;
};
