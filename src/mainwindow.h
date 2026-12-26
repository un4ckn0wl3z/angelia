#pragma once

#include "config.h"
#include "live.h"
#include "memory.h"

#include <QMainWindow>
#include <QTimer>

#include <atomic>
#include <memory>

class BookTab;
class FrameSource;
class GlossaryPicker;
class GlossaryTab;
class Hotkeys;
class Overlay;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QPushButton;
class QScreen;
class QSpinBox;
class QTableWidget;
class QThread;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    bool again() const { return m_again; } // closed to open once more, in the other language

protected:
    void closeEvent(QCloseEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;

private:
    QWidget *buildLive();
    QWidget *buildFiles();
    QWidget *buildTranslator();
    QWidget *buildLook();
    QWidget *buildHistory();
    QWidget *buildLibrary();
    void showLibrary();
    void takeWords(); // the glossary for watching and files
    QString pairNow() const { return Memory::pair(m_set.src, m_set.tgt); }

    void startStop();
    void stopped(const QString &why);
    void applySettings(); // to the overlay and the pipeline; saved a little later
    void fillDevices();
    void fillScreens();
    void pick(bool outputOnly);
    void modeChanged();
    void placeOverlay();
    void showAreas();
    QScreen *screenNow() const;
    void languageChanged();
    void addHistory(const Line &l);

    void providerToUi();
    void uiToProvider();
    void fetchModels();
    void testTranslator();

    void addJob(const QString &source);
    void nextJob();
    void cancelJobs();

    Settings m_set;
    QNetworkAccessManager *m_net;
    std::unique_ptr<Memory> m_memory;
    Live *m_live;
    Overlay *m_overlay;
    Hotkeys *m_keys;
    FrameSource *m_source = nullptr;
    QTimer m_save;
    BookTab *m_book = nullptr;
    GlossaryTab *m_glossary;
    GlossaryPicker *m_words;

    QComboBox *m_src, *m_tgt;
    QComboBox *m_mode, *m_devices, *m_screens, *m_place;
    QFormLayout *m_liveForm;
    QWidget *m_deviceRow;
    QPushButton *m_pickArea, *m_pickOut, *m_start;
    QCheckBox *m_overlayOn, *m_drafts;
    QLabel *m_areas, *m_heard, *m_out, *m_timing, *m_status;

    QComboBox *m_provider, *m_model;
    QLineEdit *m_url, *m_key;
    QPlainTextEdit *m_topic;
    QLabel *m_test, *m_providerNote;

    QListWidget *m_list;
    struct Job {
        QString source;
        QListWidgetItem *item;
    };
    QList<Job> m_jobs;
    QThread *m_worker = nullptr;
    QListWidgetItem *m_workItem = nullptr;
    std::shared_ptr<std::atomic<bool>> m_cancel;

    QTableWidget *m_history;
    QHash<qint64, int> m_rows; // line → row
    QTableWidget *m_library;
    QLineEdit *m_find;
    QLabel *m_libraryInfo;
    bool m_again = false;
    bool m_filling = false; // the tables, by the program
};
