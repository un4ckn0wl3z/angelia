#pragma once
// The tab where glossaries are written, and the box other tabs choose one with.

#include "glossary.h"

#include <QComboBox>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

class GlossaryPicker : public QComboBox {
    Q_OBJECT
public:
    explicit GlossaryPicker(QWidget *parent = nullptr);
    void refill(const QString &pair, const QString &now); // now: "" none
    QString name() const { return currentData().toString(); }
signals:
    void picked(const QString &name); // by the user
    void wantsNew();
};

class GlossaryTab : public QWidget {
    Q_OBJECT
public:
    explicit GlossaryTab(QWidget *parent = nullptr);
    void setPair(const QString &pair);
    void edit(const QString &name);
    // asks for a name when there's none to suggest; "" if the user changed their mind
    QString create(const QString &name = {});
signals:
    void changed(); // words, or which sets there are
    void renamed(const QString &from, const QString &to);

private:
    void show();
    void keep();
    void addRow(const Term &t);
    void importFile();
    void exportFile();

    QString m_pair, m_name;
    bool m_filling = false;
    QComboBox *m_sets;
    QLineEdit *m_about;
    QTableWidget *m_table;
    QLabel *m_info;
    QPushButton *m_rename, *m_remove, *m_del, *m_export;
};
