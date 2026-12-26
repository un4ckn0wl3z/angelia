#include "book.h"
#include "ui.h"
#include "files.h"
#include "langs.h"
#include "live.h"
#include "memory.h"
#include "speech.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QPainter>
#include <QPdfWriter>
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
        g_english = true;
        QCOMPARE(langs::targets().first().second, "Chinese (Simplified)");
        QCOMPARE(langs::sources().at(1).second, "Chinese");
        g_english = false;
        QCOMPARE(langs::sources().at(1).second, "จีน");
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

    void translationModels()
    {
        using S = Translators::Style;
        for (const auto &[name, want] : QVector<QPair<QString, S>>{{"translategemma:12b", S::TranslateGemma}, {"hf.co/tencent/Hy-MT2-7B-GGUF:Q4_K_M", S::Hunyuan},
                                                                    {"hunyuan-mt:7b", S::Hunyuan}, {"gemma4:e4b", S::Chat}, {"qwen3.5", S::Chat}})
            QVERIFY2(Translators::style(name) == want, qPrintable(name));
        TranslateContext c{"zh", "th"};
        c.terms = {{"食指", "นิ้วชี้/ชี้"}, {"别的", "อื่น"}};
        const QString g = Translators::plainPrompt(S::TranslateGemma, c, "食指横按第一品", {"和弦"});
        QVERIFY(g.startsWith("You are a professional Chinese (zh-Hans) to Thai (th) translator."));
        QVERIFY(g.endsWith("Chinese text into Thai:\n\n\n食指横按第一品"));
        QVERIFY(g.contains("食指 = นิ้วชี้") && !g.contains("นิ้วชี้/") && g.contains("品 = เฟรต") && !g.contains("别的"));
        const QString h = Translators::plainPrompt(S::Hunyuan, c, "食指", {});
        QVERIFY(h.contains("食指 translates to นิ้วชี้\n") && h.contains("into Thai.") && !h.contains("Background"));
        QVERIFY(!Translators::plainPrompt(S::Hunyuan, {"zh", "th"}, "商品很好", {}).contains("เฟรต")); // goods, not frets
        QVERIFY(Translators::plainPrompt(S::Hunyuan, {"auto", "zh-TW"}, "Hi", {"Before"}).contains("into Traditional Chinese, taking"));
        QCOMPARE(Translators::tidy("เล่นคอร์ดนี้กัน."), "เล่นคอร์ดนี้กัน");
        QCOMPARE(Translators::tidy("เริ่ม 9 น."), "เริ่ม 9 น.");
        QCOMPARE(Translators::tidy("เกิดปี พ.ศ."), "เกิดปี พ.ศ.");

        // asked in one message, no system, the lines numbered as ever
        FakeAi ai;
        ai.reply = [](const QString &) { return QStringLiteral("1|หนึ่ง\n2|สอง"); };
        Settings s = settings(ai);
        s.providers[s.provider].model = "hy-mt2:1.8b";
        QCOMPARE(Translators::batch(s.translator(), s.context(), {"一", "二"}, {"零"}, &net, {}), QStringList({"หนึ่ง", "สอง"}));
        const QJsonArray m = ai.seen.last().body.value("messages").toArray();
        QCOMPARE(m.size(), 1);
        QCOMPARE(m[0].toObject().value("role").toString(), "user");
        QVERIFY(m[0].toObject().value("content").toString().endsWith("[Source Text]\n1|一\n2|二"));
    }

    void cookiesFile()
    {
        const QByteArray live = ".bilibili.com\tTRUE\t/\tFALSE\t4102444800\tSESSDATA\tabc%2C1", old = ".a.com\tTRUE\t/\tFALSE\t1000000000\tx\ty",
                         head = "# Netscape HTTP Cookie File\n";
        QCOMPARE(files::cookies("\xef\xbb\xbf" + head + "# made by\r\n\r\n" + live + "\r\n" + old + "\r\n"), head + live + "\n");
        QCOMPARE(files::cookies("#HttpOnly_.b.com\tTRUE\t/\tTRUE\t4102444800.5\tn\t\n"), head + "#HttpOnly_.b.com\tTRUE\t/\tTRUE\t4102444800\tn\t\n");
        QCOMPARE(files::cookies(QByteArray(live).replace('\t', "  ")), head + live + "\n");
        QCOMPARE(files::cookies(".c.com\tTRUE\t/\tFALSE\t0\tn\tv w"), head + ".c.com\tTRUE\t/\tFALSE\t0\tn\tv w\n");
        auto why = [](const QByteArray &raw) {
            try {
                files::cookies(raw);
            } catch (const std::exception &e) {
                return QString::fromUtf8(e.what());
            }
            return QString();
        };
        QVERIFY(why("[{\"domain\": \".bilibili.com\"}]").contains("JSON"));
        QVERIFY(why(head + old).contains("หมดอายุ"));
        QVERIFY(why("just some words\n").contains("Netscape"));
        QVERIFY(why("").contains("Netscape"));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, files::cookiesFrom("/no/such/cookies.txt"));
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

    void glossary()
    {
        const Glossary g = Glossary::read(QStringLiteral("\uFEFF# Angelia glossary\n# languages: zh>th\n# about: ปรัชญา\n道 = เต๋า/วิถี\n道路 = ถนน\r\npick\tปิ๊ก\n德,เต๋อ\n道 = ซ้ำ\nไม่มีคำแปล\n"));
        QCOMPARE(g.pair, "zh>th");
        QCOMPARE(g.about, "ปรัชญา");
        QCOMPARE(g.terms.size(), 4);
        QCOMPARE(g.terms[0].out, "เต๋า/วิถี");
        QCOMPARE(Glossary::read(g.write()), g);
        QCOMPARE(Glossary::in(g.terms, "大道路上"), QVector<Term>({{"道路", "ถนน"}})); // not the 道 in it
        QVERIFY(Glossary::in(g.terms, "picking").isEmpty());
        QCOMPARE(Glossary::in(g.terms, "a Pick.").size(), 1);
        QVERIFY(g.follows("道可道", "วิถีที่บอกได้"));
        QVERIFY(!g.follows("道可道", "ทางที่บอกได้"));
        QVERIFY(g.follows("天地", "ฟ้าดิน"));

        const QString name = glossaries::freeName("เต๋า: a/b?");
        QVERIFY(!name.contains(QRegularExpression("[:/?]")));
        QVERIFY(glossaries::save(name, g));
        QCOMPARE(glossaries::freeName(name), name + " (2)");
        QVERIFY(glossaries::names("zh>th").contains(name));
        QVERIFY(!glossaries::names("en>th").contains(name));
        QCOMPARE(glossaries::load(name, "zh>th"), g);
        QCOMPARE(glossaries::load(name, "en>th"), Glossary());
        QVERIFY(glossaries::rename(name, "x9"));
        glossaries::remove("x9");
        QVERIFY(!glossaries::names("zh>th").contains("x9"));

        // told to the translator: a big one only the words that are there
        TranslateContext c{"zh", "th", {}, true, g.terms};
        QVERIFY(Translators::systemPrompt(c, "天").contains("道路 = ถนน"));
        for (int i = 0; i < 100; ++i)
            c.terms << Term{QStringLiteral("词%1号").arg(i), "x"};
        const QString big = Translators::systemPrompt(c, "德词7号");
        QVERIFY(big.contains("德 = เต๋อ") && big.contains("词7号 = x") && !big.contains("词8号") && !big.contains("道路"));
    }

    void glossaryAndLibrary()
    {
        FakeAi ai;
        ai.reply = [](const QString &) { return QStringLiteral("เต๋าใหม่"); };
        Memory memory(":memory:");
        memory.put("zh>th", "道可道非常道", "ทางเก่า", "m");
        memory.put("zh>th", "道生一一生二", "ทางที่คนแก้", "คุณ", true);
        QNetworkAccessManager net;
        Live live(&net, &memory);
        Settings s = settings(ai);
        live.setSettings(s);
        live.startForTest(true);
        QSignalSpy lines(&live, &Live::lineChanged);
        auto last = [&] { return lines.isEmpty() ? Line() : lines.last().first().value<Line>(); };
        live.onHeard("道可道非常道", 0);
        QTRY_VERIFY(last().final);
        QCOMPARE(last().out, "ทางเก่า");
        s.words.terms = {{"道", "เต๋า"}};
        live.setSettings(s);
        lines.clear();
        live.onHeard("道可道非常道", 0); // what's kept goes against the glossary: asked again, and kept anew
        QTRY_VERIFY(last().final);
        QCOMPARE(last().out, "เต๋าใหม่");
        QCOMPARE(memory.find("zh>th", "道可道非常道")->out, "เต๋าใหม่");
        QVERIFY(std::any_of(ai.seen.begin(), ai.seen.end(), [](const FakeAi::Seen &x) { // (the last one asks how the model runs)
            return x.body.value("messages").toArray().first().toObject().value("content").toString().contains("道 = เต๋า");
        }));
        lines.clear();
        live.onHeard("道生一一生二", 0); // a person's words stay
        QTRY_VERIFY(last().final);
        QCOMPARE(last().out, "ทางที่คนแก้");
        live.stop();
    }

    void paragraphs()
    {
        auto srcs = [](const QVector<PageLine> &l, QSize s) {
            QStringList r;
            for (const Para &p : page::paragraphs(l, s))
                r << p.src;
            return r;
        };
        // a heading, then paragraphs set in by two letters, the second ending short
        const QVector<PageLine> flat{{{300, 40, 200, 40}, "第一章"}, {{140, 140, 660, 30}, "春天到了花"}, {{100, 180, 700, 30}, "都开了。"},
                                     {{160, 220, 640, 30}, "鸟儿在"}, {{100, 260, 200, 30}, "唱歌。"}, {{100, 300, 700, 30}, "天很蓝。"}};
        QCOMPARE(srcs(flat, {900, 1200}), QStringList({"第一章", "春天到了花都开了。", "鸟儿在唱歌。", "天很蓝。"}));
        // two columns under a title: the left one to its end first
        QVector<PageLine> two{{{100, 20, 800, 40}, "题"}};
        for (int i = 0; i < 4; ++i)
            two << PageLine{{500, 120 + i * 40, 380, 30}, QStringLiteral("右%1").arg(i)} << PageLine{{60, 120 + i * 40, 380, 30}, QStringLiteral("左%1").arg(i)};
        QCOMPARE(srcs(two, {900, 1200}), QStringList({"题", "左0左1左2左3", "右0右1右2右3"}));
        // running down, from right to left
        const QVector<PageLine> down{{{100, 60, 40, 500}, "丙丙丙丙"}, {{160, 60, 40, 800}, "乙乙乙乙"}, {{220, 60, 40, 800}, "甲甲甲甲"}};
        QVERIFY(page::vertical(down));
        const auto p = page::paragraphs(down, {400, 900});
        QCOMPARE(p.size(), 1);
        QCOMPARE(p[0].src, "甲甲甲甲乙乙乙乙丙丙丙丙");
        QCOMPARE(p[0].rect, QRect(100, 60, 160, 800));
        QVector<PageLine> airy; // lines set far apart, and a real gap
        for (int i = 0; i < 5; ++i)
            airy << PageLine{{60, 60 + i * 80 + (i > 2 ? 90 : 0), 700, 30}, QString::number(i)};
        QCOMPARE(srcs(airy, {800, 700}), QStringList({"0 1 2", "3 4"}));
        const QVector<PageLine> en{{{0, 0, 500, 30}, "It was a won-"}, {{0, 40, 500, 30}, "derful day"}, {{0, 80, 500, 30}, "in May."}};
        QCOMPARE(srcs(en, {500, 200}), QStringList({"It was a wonderful day in May."}));
    }

    void book()
    {
        QTemporaryDir d;
        {
            QPdfWriter w(d.filePath("b.pdf"));
            w.setResolution(100);
            QPainter p(&w);
            QFont f("Noto Sans");
            f.setPixelSize(20);
            for (int i = 0; i < 3; ++i) {
                if (i)
                    w.newPage();
                p.setFont(f);
                p.drawText(40, 100, QStringLiteral("The first paragraph of page number %1").arg(i + 1));
                p.drawText(40, 200, "Another one after some space.");
            }
        }
        FakeAi ai;
        ai.reply = [](const QString &s) { return numbered(s) + QStringLiteral("\nต่อ"); }; // a line break inside the last one
        Memory memory(":memory:");
        Book b(&memory);
        Settings s = settings(ai);
        s.src = "en";
        b.setSettings(s);
        QString why;
        bool locked = false;
        QVERIFY(!b.open({d.filePath("none.pdf")}, {}, &why, &locked));
        QVERIFY2(b.open({d.filePath("b.pdf")}, {}, &why, &locked), qPrintable(why));
        QCOMPARE(b.pages(), 3);
        QVERIFY(!b.image(0).isNull());
        b.show(0);
        QTRY_VERIFY(b.page(1).done); // the page being read, and the one after it
        QTest::qWait(100);
        QVERIFY(!b.page(2).done);
        QCOMPARE(b.page(0).paras.size(), 2);
        QCOMPARE(b.page(0).paras[0].src, "The first paragraph of page number 1");
        QCOMPARE(b.page(0).paras[0].out, "ไทย1");
        QCOMPARE(b.page(0).paras[1].out, "ไทย2 ต่อ");
        QVERIFY(ai.seen.first().body.value("messages").toArray().first().toObject().value("content").toString().contains("book"));
        // a piece of a page: sharper than the page, with some paper around it
        const QSize whole = b.image(0).size();
        const QImage piece = b.partImage(0, {0.25, 0.1, 0.25, 0.05});
        QVERIFY(piece.width() > whole.width() / 2 && piece.width() < whole.width());
        QVERIFY(piece.height() < piece.width() / 2);
        b.readPart(0, {0.2, 0.2, 0, 0}); // nothing in it
        QVERIFY(!b.part(0));
        QSignalSpy all(&b, &Book::allDone);
        b.translateAll(true);
        QTRY_COMPARE(all.size(), 1);
        QCOMPARE(b.donePages(), 3);
        QVERIFY(b.html(true).contains("page number 3"));
        const qsizetype asked = ai.seen.size();
        QVERIFY(b.open({d.filePath("b.pdf")}, {}, &why, &locked)); // opened again another day: from the library
        b.show(0);
        QTRY_VERIFY(b.page(1).done);
        QCOMPARE(ai.seen.size(), asked);
        b.again(0);
        QTRY_VERIFY(b.page(0).done);
        QCOMPARE(ai.seen.size(), asked + 1);
        // a word added: only the paragraphs it's in, and only those that don't have it yet
        ai.reply = [](const QString &t) { return numbered(t).replace("ไทย", "ช่องไฟ"); };
        s.words.terms = {{"space", "ช่องไฟ"}};
        b.setSettings(s);
        QTRY_VERIFY(b.page(0).done && b.page(1).done);
        QCOMPARE(b.page(0).paras[0].out, "ไทย1");
        QCOMPARE(b.page(0).paras[1].out, "ช่องไฟ1");
        QVERIFY(!ai.seen.last().body.value("messages").toArray().last().toObject().value("content").toString().section("Translate:", 1).contains("page number"));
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

int main(int argc, char **argv)
{
    QTemporaryDir home; // never the real folder
    qputenv("ANGELIA_HOME", home.path().toUtf8());
    QGuiApplication app(argc, argv);
    TestCore t;
    return QTest::qExec(&t, argc, argv);
}
#include "test_core.moc"
