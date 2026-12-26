#include "selftest.h"

#include "audio.h"
#include "book.h"
#include "capture.h"
#include "downloads.h"
#include "mainwindow.h"
#include "memory.h"
#include "ocr.h"
#include "speech.h"

#include <QApplication>
#include <QEventLoop>
#include <QFile>
#include <QFontMetrics>
#include <QLabel>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QScreen>
#include <QSslSocket>
#include <QTimer>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <stdexcept>
#include <thread>

static std::string words(const QString &s) { return s.toStdString(); }

static QString readBack(const QString &lang, const QString &text)
{
    QImage img(1000, 90, QImage::Format_RGB32);
    img.fill(QColor(0x22, 0x33, 0x44));
    QPainter p(&img);
    QFont f(lang == "zh" ? QStringLiteral("Microsoft YaHei") : QStringLiteral("Leelawadee UI"));
    f.setPixelSize(38);
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(img.rect(), Qt::AlignCenter, text);
    p.end();
    QString why;
    OcrImpl *o = ocrCreate(lang, {}, &why);
    if (!o)
        throw std::runtime_error(words(why));
    const QString got = ocrRead(o, img);
    ocrDestroy(o);
    return got;
}

int selftest(const QString &report)
{
    QFile f(report);
    if (!f.open(QIODevice::WriteOnly))
        return 2;
    int failed = 0;
    auto check = [&](const char *name, const std::function<QString()> &work) {
        QString line;
        try {
            line = QStringLiteral("ok   %1  %2").arg(QLatin1String(name), work());
        } catch (const std::exception &e) {
            line = QStringLiteral("FAIL %1  %2").arg(QLatin1String(name), QString::fromUtf8(e.what()));
            ++failed;
        }
        f.write(line.toUtf8() + '\n');
        f.flush();
    };
    check("window", [] {
        MainWindow w;
        w.show();
        QApplication::processEvents();
        return QString();
    });
    check("https", [] {
        if (!QSslSocket::supportsSsl())
            throw std::runtime_error("no TLS");
        return QSslSocket::activeBackend();
    });
    check("library", [] {
        const QString file = store::dir() + QStringLiteral("/selftest.db");
        QFile::remove(file);
        {
            Memory m(file);
            if (!m.error().isEmpty())
                throw std::runtime_error(words(m.error()));
            m.put("zh>th", QStringLiteral("你好"), QStringLiteral("สวัสดี"), "test");
        }
        QString got;
        {
            Memory m(file);
            if (const auto hit = m.find("zh>th", QStringLiteral("你好。")))
                got = hit->out;
        }
        QFile::remove(file);
        if (got.isEmpty())
            throw std::runtime_error("not kept");
        return got;
    });
    check("audio devices", [] { // twice, on threads of their own, as the window does it
        int n = 0;
        QString why;
        for (int i = 0; i < 2 && why.isEmpty(); ++i)
            std::thread([&] { n = int(audio::devices(&why).size()); }).join();
        if (!why.isEmpty())
            throw std::runtime_error(words(why));
        return QStringLiteral("%1 found").arg(n);
    });
    check("recording", [] {
        QString why;
        if (audio::devices(&why).isEmpty())
            return QStringLiteral("skipped: no device");
        std::atomic<bool> stop{false};
        std::vector<float> got;
        std::thread t([&] { why = audio::record({}, [&](const float *s, int n) { got.insert(got.end(), s, s + n); }, [&] { return stop.load(); }); });
        // ANGELIA_TEST_PLAYING: Chinese speech is being played while this runs, and must be understood
        const bool playing = qEnvironmentVariableIsSet("ANGELIA_TEST_PLAYING");
        const int seconds = playing ? 12 : 2;
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        stop = true;
        t.join();
        float peak = 0;
        for (const float x : got)
            peak = std::max(peak, std::abs(x));
        QString said;
        if (playing)
            for (const Heard &h : Speech("zh", true, {}).listen(got.data(), int(got.size())))
                said += h.final ? h.text : QString();
        const QString line = QStringLiteral("%1 s of sound in %2 s, peak %3 %4").arg(double(got.size()) / audio::kRate, 0, 'f', 1).arg(seconds).arg(peak, 0, 'f', 2).arg(said);
        if (!why.isEmpty() || got.size() < size_t(seconds) * audio::kRate / 2 || (playing && said.isEmpty()))
            throw std::runtime_error(words(line + u' ' + why));
        return line;
    });
    check("reading the screen", [] {
        const QString zh = QStringLiteral("今天我们来学习C和弦"), th = QStringLiteral("วันนี้เรามาเรียนกีตาร์");
        const QString a = readBack("zh", zh), b = readBack("th", th);
        if (a != zh || b != th)
            throw std::runtime_error(words(QStringLiteral("read %1 | %2").arg(a, b)));
        return a + u' ' + b;
    });
    check("reading a book", [] {
        const QString text = QStringLiteral("春天到了，花园里的花都开了，鸟儿在树上唱歌。"), file = store::dir() + QStringLiteral("/selftest.pdf");
        {
            QPdfWriter w(file);
            w.setResolution(100);
            QPainter p(&w);
            QFont f(QStringLiteral("Microsoft YaHei"));
            f.setPixelSize(24);
            p.setFont(f);
            p.drawText(60, 100, text);
        }
        Memory memory(QStringLiteral(":memory:"));
        QString own, seen, piece, why;
        {
            Book b(&memory);
            bool locked = false;
            if (!b.open({file}, {}, &why, &locked))
                throw std::runtime_error(words(why));
            const QImage img = b.image(0);
            for (const PageLine &l : b.ownText(0, img.size(), "zh"))
                own += l.text;
            OcrImpl *o = ocrCreate("zh", {}, &why);
            for (const PageLine &l : o ? ocrPage(o, img, {}) : QVector<PageLine>())
                seen += l.text;
            for (const PageLine &l : o ? ocrPage(o, b.partImage(0, {0, 0, 1, 0.2}), {}) : QVector<PageLine>()) // dragged over
                piece += l.text;
            if (o)
                ocrDestroy(o);
        }
        QFile::remove(file);
        if (Memory::key(own) != Memory::key(text) || Memory::key(seen) != Memory::key(text) || Memory::key(piece) != Memory::key(text))
            throw std::runtime_error(words(own + QStringLiteral(" | ") + seen + QStringLiteral(" | ") + piece));
        return seen;
    });
    check("capturing the screen", [] { // a real subtitle on the real screen, through the same path as while watching
        const QString text = QStringLiteral("注意不要碰到六弦");
        QLabel sub(text);
        sub.setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        sub.setStyleSheet(QStringLiteral("background:#223344;color:white;font-family:'Microsoft YaHei';font-size:40px"));
        sub.setAlignment(Qt::AlignCenter);
        sub.setGeometry(100, 100, 600, 100);
        sub.show();
        QScreen *screen = QGuiApplication::primaryScreen();
        const double k = screen->devicePixelRatio();
        std::unique_ptr<FrameSource> source(makeScreenSource(screen->name(), nullptr));
        source->setAreas({QRect(QPoint(int(100 * k), int(100 * k)), QSize(int(600 * k), int(100 * k)))});
        QImage last;
        QObject::connect(source.get(), &FrameSource::grabbed, &sub, [&](const QImage &i) { last = i; });
        QEventLoop loop;
        QTimer::singleShot(1000, &loop, &QEventLoop::quit);
        loop.exec();
        QString why;
        if (!source->start(&why))
            throw std::runtime_error(words(why));
        QTimer::singleShot(1500, &loop, &QEventLoop::quit);
        loop.exec();
        source->stop();
        OcrImpl *o = ocrCreate("zh", {}, &why);
        const QString got = o ? ocrRead(o, last) : why;
        if (o)
            ocrDestroy(o);
        const QString line = QStringLiteral("%1 %2×%3 %4").arg(source->name()).arg(last.width()).arg(last.height()).arg(got);
        if (got != text)
            throw std::runtime_error(words(line));
        return line;
    });
    for (const QString lang : {"zh", "fr"}) // one for each speech model
        check(lang == "zh" ? "speech (SenseVoice)" : "speech (Whisper)", [&] {
            Speech s(lang, true, {});
            const std::vector<float> quiet(audio::kRate, 0.f);
            s.feed(quiet.data(), int(quiet.size()), true);
            // a real voice when one is given: a plain 16-bit 16 kHz mono .wav
            QFile wav(qEnvironmentVariable("ANGELIA_TEST_WAV"));
            QString said;
            if (wav.open(QIODevice::ReadOnly)) {
                const QByteArray b = wav.readAll().mid(44);
                std::vector<float> pcm;
                for (qsizetype i = 0; i + 1 < b.size(); i += 2)
                    pcm.push_back(float(qFromLittleEndian<qint16>(b.constData() + i)) / 32768.f);
                for (const Cue &c : s.feed(pcm.data(), int(pcm.size()), true))
                    said += c.text + u' ';
                if (said.isEmpty())
                    throw std::runtime_error("nothing heard");
            }
            return said;
        });
    check("ffmpeg", [] {
        QProcess p;
        p.start(downloads::ffmpeg({}), {"-version"});
        if (!p.waitForFinished(60000) || p.exitCode() != 0)
            throw std::runtime_error("doesn't run");
        return QString::fromUtf8(p.readLine()).trimmed();
    });
    check("yt-dlp", [] {
        QProcess p;
        p.start(downloads::ytDlp({}), {"--version"});
        if (!p.waitForFinished(120000) || p.exitCode() != 0)
            throw std::runtime_error("doesn't run");
        return QString::fromUtf8(p.readAll()).trimmed();
    });
    return failed ? 1 : 0;
}
