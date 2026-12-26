#include "files.h"
#include "langs.h"
#include "live.h"
#include "memory.h"
#include "speech.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <functional>

// A stand-in for Ollama: answers with what reply() makes of the last message
class FakeAi : public QTcpServer {
public:
    struct Seen {
        QByteArray path, auth;
        QJsonObject body;
    };
    QList<Seen> seen;
    std::function<QString(const QString &)> reply;
    int code = 200, delayMs = 0;

    FakeAi()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *s = nextPendingConnection();
            auto buf = std::make_shared<QByteArray>();
            connect(s, &QTcpSocket::readyRead, this, [this, s, buf] {
                *buf += s->readAll();
                const qsizetype head = buf->indexOf("\r\n\r\n");
                if (head < 0)
                    return;
                static const QRegularExpression len("content-length: (\\d+)", QRegularExpression::CaseInsensitiveOption);
                static const QRegularExpression auth("authorization: ([^\r]+)", QRegularExpression::CaseInsensitiveOption);
                const QString h = QString::fromLatin1(buf->left(head));
                const qsizetype n = len.match(h).captured(1).toInt();
                if (buf->size() < head + 4 + n)
                    return;
                const QJsonObject b = QJsonDocument::fromJson(buf->mid(head + 4, n)).object();
                buf->clear();
                seen.append({h.section(' ', 1, 1).toLatin1(), auth.match(h).captured(1).toLatin1(), b});
                const QString text = reply(b.value("messages").toArray().last().toObject().value("content").toString());
                const bool openai = seen.last().path.endsWith("completions");
                QByteArray out;
                if (openai && b.value("stream").toBool()) {
                    for (const QString &part : {text.left(2), text.mid(2)})
                        out += "data: " + QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"delta", QJsonObject{{"content", part}}}}}}}).toJson(QJsonDocument::Compact) + "\n\n";
                    out += "data: [DONE]\n\n";
                } else if (b.value("stream").toBool()) {
                    for (const QString &part : {text.left(2), text.mid(2)})
                        out += QJsonDocument(QJsonObject{{"message", QJsonObject{{"content", part}}}}).toJson(QJsonDocument::Compact) + "\n";
                } else {
                    const QJsonObject m{{"content", text}};
                    out = QJsonDocument(QJsonObject{{"message", m}, {"choices", QJsonArray{QJsonObject{{"message", m}}}}}).toJson();
                }
                if (code != 200)
                    out = "{\"error\":\"model not found\"}";
                QTimer::singleShot(delayMs, s, [this, s, out] {
                    s->write("HTTP/1.1 " + QByteArray::number(code) + " x\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(out.size()) +
                             "\r\nConnection: close\r\n\r\n" + out);
                    s->disconnectFromHost();
                });
            });
            connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
        });
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1").arg(serverPort()); }
};

// "1|你好\n2|再见" → "1|ไทย1\n2|ไทย2"
static QString numbered(const QString &s)
{
    QStringList out;
    for (const QString &row : s.section("Translate:\n", -1).split('\n', Qt::SkipEmptyParts))
        out << row.section('|', 0, 0) + "|ไทย" + row.section('|', 0, 0);
    return out.join('\n');
}

class TestCore : public QObject {
    Q_OBJECT
    QNetworkAccessManager net;
    Settings settings(const FakeAi &ai)
    {
        Settings s;
        s.providers["ollama"] = {"ollama", ai.url(), "", "m"};
        return s;
    }
    static void write(const QString &path, const QByteArray &b)
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(b);
    }
    static QString read(const QString &path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    }

private slots:
    void languages()
    {
        QCOMPARE(langs::fromTag("ai-zh"), "zh");
        QCOMPARE(langs::fromTag("pt_BR"), "pt");
        QCOMPARE(langs::fromTag("fre"), "fr");
        QCOMPARE(langs::fromTag("x9"), "");
        QCOMPARE(langs::english("zh-TW"), "Traditional Chinese (Taiwan)");
        for (const Lang &l : langs::all())
            QVERIFY2(langs::script(l.code).isValid(), qPrintable(l.code));
        QVERIFY(langs::echoed("你好", "你好", "zh", "th"));
        QVERIFY(!langs::echoed("คอร์ด C (和弦)", "C和弦", "zh", "th"));
        QVERIFY(!langs::echoed("iPhone", "iPhone", "en", "th"));
        QVERIFY(!langs::echoed("今日は", "今天", "zh", "ja"));
    }

    void speechPieces()
    {
        auto cut = [](const QString &s, float step, double end) {
            std::vector<float> t;
            QStringList k;
            for (int i = 0; i < s.size(); ++i) {
                k << s.mid(i, 1);
                t.push_back(float(i) * step);
            }
            return Speech::split(k, t, 10, 10 + end);
        };
        const auto a = cut("你好。再见", 0.25f, 1.5);
        QCOMPARE(a.size(), 2);
        QCOMPARE(a[0].text, "你好。");
        QCOMPARE(a[0].end, 10.75);
        QCOMPARE(a[1].end, 11.5);
        const auto b = cut("It costs 3.5 baht. Next one", 0.1f, 3);
        QCOMPARE(b.size(), 2);
        QCOMPARE(b[0].text, "It costs 3.5 baht.");
    }

    void srt()
    {
        const QByteArray gb = QByteArray::fromHex("310d0a30303a30303a30312c303030202d2d3e2030303a30303a30322c3530300d0a3c693ec4e3bac33c2f693e0d0a0d0a"
                                                  "320d0a30303a30303a30332c303030202d2d3e2030303a30303a30342c3030300d0ad4d9bcfb0d0a"); // GB18030
        const auto c = files::parseSrt(files::decode(gb));
        QCOMPARE(c.size(), 2);
        QCOMPARE(c[0].text, "你好");
        QCOMPARE(c[1].text, "再见");
        QCOMPARE(c[0].end, 2.5);
        const auto again = files::parseSrt(files::writeSrt(c));
        QCOMPARE(again[1].start, 3.0);
        QCOMPARE(again[1].text, "再见");
    }

    void whichSubtitles()
    {
        const QList<Cue> fr{{0, 1, "Bonjour"}}, zh{{0, 1, "你好"}};
        QVERIFY(files::usable(fr, "fre", "fr", "th"));
        QVERIFY(!files::usable(fr, "fre", "en", "th"));
        QVERIFY(files::usable(fr, "", "en", "th"));
        QVERIFY(!files::usable(fr, "fr", "auto", "fr"));
        QVERIFY(files::usable(zh, "ai-zh", "yue", "en"));
        QVERIFY(!files::usable(zh, "", "en", "th"));
    }

    void batchRepairs()
    {
        FakeAi ai;
        ai.reply = [](const QString &s) { return s.contains('|') ? QStringLiteral("<think>1|x</think>1|หนึ่ง\n3|你好") : QStringLiteral("ซ่อม"); };
        const Settings s = settings(ai);
        QCOMPARE(Translators::batch(s.translator(), s.context(), {"一", "二", "三"}, {"零"}, &net, {}), QStringList({"หนึ่ง", "ซ่อม", "ซ่อม"}));
        ai.code = 404;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Translators::batch(s.translator(), s.context(), {"一"}, {}, &net, {}));
    }

    void subtitleFile()
    {
        FakeAi ai;
        ai.reply = numbered;
        QTemporaryDir d;
        write(d.filePath("课.zh.srt"), "1\n00:00:01,000 --> 00:00:02,500\n你好\n");
        Settings s = settings(ai);
        s.bilingual = true;
        const QString out = files::process(d.filePath("课.zh.srt"), s, nullptr, [](const QString &) {}, {});
        QCOMPARE(QFileInfo(out).fileName(), "课.th.srt");
        QVERIFY(read(out).contains("00:00:01,000 --> 00:00:02,500\nไทย1\n你好"));
    }

    void subtitlesInVideo()
    {
        const QString ff = QStandardPaths::findExecutable("ffmpeg");
#ifdef _WIN32
        QSKIP("covered on Linux");
#endif
        if (ff.isEmpty())
            QSKIP("no ffmpeg");
        FakeAi ai;
        ai.reply = numbered;
        QTemporaryDir d;
        QDir(d.path()).mkdir("v");
        write(d.filePath("en.srt"), "1\n00:00:00,500 --> 00:00:01,000\nHello\n");
        write(d.filePath("zh.srt"), "1\n00:00:00,500 --> 00:00:01,000\n你好\n");
        QCOMPARE(QProcess::execute(ff, {"-v", "error", "-f", "lavfi", "-i", "color=s=64x64:d=2", "-i", d.filePath("en.srt"), "-i", d.filePath("zh.srt"),
                                        "-map", "0", "-map", "1", "-map", "2", d.filePath("v/clip.mkv")}), 0);
        const QString out = files::process(d.filePath("v/clip.mkv"), settings(ai), nullptr, [](const QString &) {}, {});
        QCOMPARE(QFileInfo(out).fileName(), "clip.th.srt");
        QVERIFY(ai.seen.last().body.value("messages").toArray().last().toObject().value("content").toString().contains("你好"));
    }

    void liveStreamsAndRemembers()
    {
        FakeAi ai;
        ai.reply = [](const QString &) { return QStringLiteral("เรียนคอร์ด C"); };
        Settings s = settings(ai);
        s.providers["ollama"].key = "k";
        Memory memory(":memory:");
        Live live(&net, &memory);
        live.setSettings(s);
        live.startForTest(false);
        QSignalSpy shown(&live, &Live::showText);
        // read once over moving video: not believed yet; the second read agrees
        live.onRead("今天学习C和弦", false, 5);
        QCOMPARE(ai.seen.size(), 0);
        live.onRead("今天学习C和弦。", false, 5);
        QTRY_VERIFY(!shown.isEmpty() && shown.last()[2].toBool());
        QCOMPARE(shown.first()[2].toBool(), false); // words came before the end
        QCOMPARE(shown.last()[0].toString(), "เรียนคอร์ด C");
        QCOMPARE(ai.seen.last().path, "/api/chat");
        QCOMPARE(ai.seen.last().auth, "Bearer k");
        QCOMPARE(ai.seen.last().body.value("think").toBool(true), false);
        const qsizetype asked = ai.seen.size();
        live.onRead("", true, 5);
        live.onRead("今天学习C和弦", true, 5); // seen before: no question asked
        QTest::qWait(50);
        QCOMPARE(ai.seen.size(), asked);
    }

    void speechIsNeverDropped()
    {
        FakeAi ai;
        ai.delayMs = 80;
        ai.reply = [](const QString &) { return QStringLiteral("ไทย"); };
        Memory memory(":memory:");
        Live live(&net, &memory);
        live.setSettings(settings(ai));
        live.startForTest(true);
        live.onHeard("一", 1);
        live.onHeard("二", 1);
        live.onHeard("三", 1);
        auto last = [&] { return ai.seen.isEmpty() ? QString() : ai.seen.last().body.value("messages").toArray().last().toObject().value("content").toString(); };
        QTRY_COMPARE(last(), "二 三");
    }

    void translatedWhileStillTalking()
    {
        FakeAi ai;
        ai.reply = [](const QString &s) { return QStringLiteral("ไทย ") + s; };
        Memory memory(":memory:");
        Live live(&net, &memory);
        live.setSettings(settings(ai));
        live.startForTest(true);
        QTest::qWait(750);
        QSignalSpy shown(&live, &Live::showText), lines(&live, &Live::lineChanged);
        live.onHeard("今天我们", 1, false);
        QTRY_VERIFY(!shown.isEmpty() && shown.last()[0].toString().endsWith("今天我们"));
        QCOMPARE(shown.last()[2].toBool(), false);
        QCOMPARE(lines.size(), 0); // not a line of the history yet
        live.onHeard("今天我们学习", 1, true);
        QTRY_VERIFY(shown.last()[2].toBool());
        QCOMPARE(shown.last()[0].toString(), "ไทย 今天我们学习");
        // said to the end exactly as in the draft: not asked twice, and the line before stays readable
        QTest::qWait(750);
        const qsizetype asked = ai.seen.size();
        live.onHeard("再见", 1, false);
        live.onHeard("再见。", 1, true);
        QTRY_VERIFY(shown.last()[2].toBool() && shown.last()[0].toString().endsWith("再见"));
        QCOMPARE(ai.seen.size(), asked + 1);
        QVERIFY(shown.last()[0].toString().startsWith("ไทย 今天我们学习"));
        // no history of unfinished lines sent
        QCOMPARE(ai.seen.last().body.value("messages").toArray().size(), 4);
    }

    void library()
    {
        QTemporaryDir d;
        const QString f = d.filePath("l.db"), p = "zh>th";
        {
            Memory m(f);
            QCOMPARE(m.error(), "");
            m.put(p, "现在用拨片从五弦开始往下扫", "ดีดลงจากสาย 5", "ai");
            m.put(p, "你好", "หวัดดี", "ai");
            m.put(p, "你好", "สวัสดี", "คุณ", true);
            m.put(p, "你好", "เฮ้", "ai"); // a machine doesn't replace a person's words
            m.put(p, "再见", "ลาก่อน", "ai");
            m.remove(p, {"再见"});
        }
        Memory m(f); // opened again: all still there
        QCOMPARE(m.count(p), 2);
        QCOMPARE(m.find(p, "你好！")->out, "สวัสดี");
        QVERIFY(m.find(p, "你好")->human);
        QVERIFY(!m.find("ja>th", "你好"));
        QVERIFY(!m.find(p, "再见"));
        QVERIFY(m.find(p, "现在用拔片从五弦开始往下扫")->near); // one letter read wrong
        QVERIFY(!m.find(p, "现在用拔片从五弦开始往下扫", false));
        QVERIFY(!m.find(p, "现在用拨片从六弦开始往下扫")); // another string is another line
        QVERIFY(!m.find(p, "现在用拨片从五弦开始往上扫"));
        m.put("en>th", "Play the G major chord with your left hand", "x", "ai");
        QVERIFY(!m.find("en>th", "Play the C major chord with your left hand"));
        QVERIFY(!m.find("en>th", "Play the G minor chord with your left hand"));
        QVERIFY(m.find("en>th", "Play the G major chord with yoor left hand") == std::nullopt); // short words: not guessed
        m.put("en>th", "Practise the progression together tomorrow", "y", "ai");
        QVERIFY(m.find("en>th", "Practise the progresslon together tomorrow")->near);

        // out of one library, into another
        Memory other(":memory:");
        QString err;
        other.put(p, "你好", "ของเดิม", "ai");
        QCOMPARE(other.load(p, m.save(p), &err), 2);
        QCOMPARE(other.find(p, "你好")->out, "สวัสดี"); // theirs is a person's
        QCOMPARE(other.load("en>th", m.save(p), &err), 0);
        QVERIFY(!err.isEmpty());
        QCOMPARE(other.load("en>th", "{\"hermes\":1,\"game\":\"g\",\"lang\":\"th\"}\n{\"src\":\"Hold the door!\",\"th\":\"ยันประตูไว้!\"}\n", &err), 1);
        QCOMPARE(other.find("en>th", "hold the door")->out, "ยันประตูไว้!");
    }

    void libraryWhileWatchingAndForFiles()
    {
        FakeAi ai;
        ai.reply = [](const QString &s) { return s.contains('|') ? numbered(s) : QStringLiteral("ไทย"); };
        Memory memory(":memory:");
        memory.put("zh>th", "你好", "สวัสดี", "คุณ", true);
        Live live(&net, &memory);
        live.setSettings(settings(ai));
        live.startForTest(true);
        QTest::qWait(750);
        QSignalSpy shown(&live, &Live::showText), lines(&live, &Live::lineChanged);
        live.onHeard("你好", 1, false); // a draft from the library too
        QCOMPARE(shown.last()[0].toString(), "สวัสดี");
        live.onHeard("你好。", 1, true);
        QCOMPARE(shown.last()[0].toString(), "สวัสดี");
        QCOMPARE(lines.last()[0].value<Line>().by, "คลัง (คนแก้)");
        QCOMPARE(ai.seen.size(), 0);
        live.onHeard("谢谢", 1, true);
        QTRY_COMPARE(memory.count("zh>th"), 2);

        QTemporaryDir d;
        write(d.filePath("a.srt"), "1\n00:00:01,000 --> 00:00:02,000\n你好\n\n2\n00:00:03,000 --> 00:00:04,000\n再见\n");
        const QString out = files::process(d.filePath("a.srt"), settings(ai), &memory, [](const QString &) {}, {});
        QVERIFY(read(out).contains("สวัสดี"));
        QVERIFY(read(out).contains("ไทย1"));
        QVERIFY(!ai.seen.last().body.value("messages").toArray().last().toObject().value("content").toString().contains("|你好"));
        QCOMPARE(memory.find("zh>th", "再见")->out, "ไทย1");
        const qsizetype asked = ai.seen.size();
        files::process(d.filePath("a.srt"), settings(ai), &memory, [](const QString &) {}, {}); // again: nothing asked
        QCOMPARE(ai.seen.size(), asked);
    }

    void openAiStream()
    {
        FakeAi ai;
        ai.reply = [](const QString &) { return QStringLiteral("สวัสดี"); };
        QObject parent;
        TranslateJob *j = Translators::start({"openai", ai.url(), "k", "m"}, {{"zh", "th", ""}, {}, "你好"}, &net, &parent);
        QSignalSpy done(j, &TranslateJob::done);
        QVERIFY(done.wait(3000));
        QCOMPARE(done[0][0].toString(), "สวัสดี");
        QCOMPARE(done[0][1].toString(), "");
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "test_core.moc"
