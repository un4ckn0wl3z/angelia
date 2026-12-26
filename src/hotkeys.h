#pragma once
// Keys that work while another program is in front (Windows RegisterHotKey). From Hermes.

#include <QAbstractNativeEventFilter>
#include <QHash>
#include <QKeySequence>
#include <QObject>

class Hotkeys : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
public:
    explicit Hotkeys(QObject *parent = nullptr);
    ~Hotkeys() override;
    bool add(int id, const QKeySequence &keys); // false: taken by another program
    void clear();
    bool nativeEventFilter(const QByteArray &type, void *message, qintptr *result) override;
signals:
    void pressed(int id);

private:
    QHash<int, QKeySequence> m_keys;
};
