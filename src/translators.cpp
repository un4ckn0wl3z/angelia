#include "translators.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QEventLoop>
#include <QTimer>
#include <QUrl>

#include "langs.h"
#include "ui.h"

#include <algorithm>
#include <stdexcept>

QString TranslatorConfig::label() const
{
    if (kind == "deepl")
        return QStringLiteral("DeepL");
    return model.isEmpty() ? kind : model;
}

bool TranslatorConfig::valid() const
{
    if (kind == "ollama")
        return !model.isEmpty();
    if (kind == "openai")
        return !model.isEmpty() && !url.isEmpty();
    if (kind == "deepl")
        return !key.isEmpty();
    return false;
}

// what a guitar lesson needs, in Thai
static const QVector<Term> &guitar()
{
    static const QVector<Term> l{{QStringLiteral("和弦"), QStringLiteral("คอร์ด")}, {QStringLiteral("品"), QStringLiteral("เฟรต")},
                                 {QStringLiteral("弦"), QStringLiteral("สาย")},     {QStringLiteral("拨片"), QStringLiteral("ปิ๊ก")},
                                 {QStringLiteral("扫弦"), QStringLiteral("ตีคอร์ด")}, {QStringLiteral("节拍器"), QStringLiteral("เมโทรนอม")},
                                 {QStringLiteral("横按"), QStringLiteral("ทาบ")}};
    return l;
}

Translators::Style Translators::style(const QString &model)
{
    static const QRegularExpression hy(QStringLiteral("(hy|hunyuan)[-_]?mt"), QRegularExpression::CaseInsensitiveOption);
    return model.contains(QStringLiteral("translategemma"), Qt::CaseInsensitive) ? Style::TranslateGemma : model.contains(hy) ? Style::Hunyuan : Style::Chat;
}

QString Translators::plainPrompt(Style style, const TranslateContext &c, const QString &text, const QStringList &before)
{
    QVector<Term> all = c.terms;
    // 品 is also "goods" and more: only beside another word of the guitar's
    if (c.tgt == "th" && !c.book && (text + before.join(u' ') + c.topic).contains(QRegularExpression(QStringLiteral("弦|吉他|横按|拨片|กีตาร์|guitar"), QRegularExpression::CaseInsensitiveOption)))
        for (const Term &t : guitar())
            if (std::none_of(all.begin(), all.end(), [&](const Term &o) { return o.src == t.src; }))
                all << t;
    const QVector<Term> use = Glossary::in(all, text);
    const QString topic = c.topic.simplified();
    if (style == Style::Hunyuan) { // the ways in its model card
        const QString tgt = c.tgt == "zh-TW" ? QStringLiteral("Traditional Chinese") : c.tgt == "zh" ? QStringLiteral("Simplified Chinese") : langs::english(c.tgt);
        QString s;
        if (!use.isEmpty()) {
            s = QStringLiteral("Reference the following translations:\n");
            for (const Term &t : use)
                s += QStringLiteral("%1 translates to %2\n").arg(t.src, t.out.section(u'/', 0, 0).trimmed());
            s += u'\n';
        }
        if (topic.isEmpty() && before.isEmpty())
            return s + QStringLiteral("Translate the following text into %1. Note that you must ONLY output the translated result without any additional explanation:\n\n").arg(tgt) + text;
        s += QStringLiteral("[Background Information]\n");
        if (!topic.isEmpty())
            s += topic + u'\n';
        if (!before.isEmpty())
            s += QStringLiteral("Earlier lines: ") + before.join(u' ') + u'\n';
        return s + QStringLiteral("\nPlease translate the following text into %1, taking the provided background information into consideration. "
                                  "Note that you must ONLY output the translated result without any additional explanation.\n\n[Source Text]\n").arg(tgt) + text;
    }
    auto name = [](const QString &code, bool withCode) {
        const Lang *l = langs::find(code);
        const QString n = l ? l->english : QStringLiteral("foreign-language");
        return !withCode || !l ? n : QStringLiteral("%1 (%2)").arg(n, code == "zh" ? QStringLiteral("zh-Hans") : code);
    };
    const QString src = name(c.src, false), tgt = name(c.tgt, false);
    QString s = QStringLiteral("You are a professional %1 to %2 translator. Your goal is to accurately convey the meaning and nuances of the original %3 text "
                               "while adhering to %4 grammar, vocabulary, and cultural sensitivities.\n").arg(name(c.src, true), name(c.tgt, true), src, tgt);
    if (!topic.isEmpty())
        s += QStringLiteral("Topic: %1\n").arg(topic);
    if (!before.isEmpty())
        s += QStringLiteral("Previous lines, for context only, not to be translated:\n%1\n").arg(before.join(u'\n'));
    if (!use.isEmpty()) {
        QStringList l;
        for (const Term &t : use)
            l << QStringLiteral("%1 = %2").arg(t.src, t.out.section(u'/', 0, 0).trimmed());
        s += QStringLiteral("Always use these translations: %1.\n").arg(l.join(QStringLiteral(", ")));
    }
    // (two empty lines before the text: it was trained so)
    return s + QStringLiteral("Produce only the %2 translation, without any additional explanations or commentary. Please translate the following %1 text into %2:\n\n\n").arg(src, tgt) + text;
}

// few: all of the glossary, so the instructions stay the same line after line (Ollama keeps what it has read)
static QString terms(const TranslateContext &c, const QString &text, qsizetype few)
{
    QString s;
    if (c.tgt == "th" && !c.book)
        s += QStringLiteral("- For guitar lessons: 和弦/chord = คอร์ด, 品/fret = เฟรต, 弦/string = สาย, 拨片/pick = ปิ๊ก, 扫弦/strum = ตีคอร์ด, "
                            "节拍器/metronome = เมโทรนอม, 横按/barre = ทาบ.\n");
    if (!c.topic.trimmed().isEmpty())
        s += QStringLiteral("\nTopic and preferred terms from the viewer: %1\n").arg(c.topic.trimmed());
    const QVector<Term> use = c.terms.size() <= few ? c.terms : Glossary::in(c.terms, text);
    if (!use.isEmpty())
        s += QStringLiteral("\nGlossary. Always translate these words exactly this way (\"/\": either one):\n");
    for (const Term &t : use)
        s += QStringLiteral("%1 = %2\n").arg(t.src, t.out);
    return s;
}

static QString bookRules(const QString &tgt)
{
    return QStringLiteral("- The text may be modern, literary or classical: give the meaning in modern %1 that is easy to follow.\n"
                          "- It was read from a page and may have a wrong letter here and there: translate what was meant.\n"
                          "- Names of people and places: write them by sound in %1 script, the same way each time.\n"
                          "- A paragraph may begin or end in mid-sentence at the edge of a page: translate what is there.\n").arg(tgt);
}

QString Translators::explainPrompt(const TranslateContext &c, const QString &text)
{
    const QString src = langs::english(c.src), tgt = langs::english(c.tgt);
    return QStringLiteral("A %2 reader is reading a %1 book and wants to understand this page. In plain %2, without markdown:\n"
                          "first what the page says, in a few sentences; then the words, names, sayings or background that are hard for a foreigner, "
                          "each on its own line as \"original (meaning): explanation\".\n"
                          "Only explain what is on the page. Say so when something is unclear or you are not sure.\n").arg(src, tgt) + terms(c, text, 0);
}

QString Translators::systemPrompt(const TranslateContext &c, const QString &text)
{
    const QString src = langs::english(c.src), tgt = langs::english(c.tgt);
    if (c.book)
        return QStringLiteral("You translate a %1 book into natural, readable written %2, paragraph by paragraph.\n"
                              "Reply with the %2 translation of the paragraph only: all of it, nothing explained or left out, no %1.\n%3")
                   .arg(src, tgt, bookRules(tgt)) + terms(c, text, 60);
    return QStringLiteral("You translate the %1 speech and subtitles of a video into natural, concise spoken %2, line by line, as they come.\n"
                          "Rules:\n"
                          "- Reply with the %2 translation of the last line only. No notes, no quotes, no %1, no romanisation.\n"
                          "- The line comes from speech recognition or OCR and may have small errors (words that sound or look alike): "
                          "translate what was meant, using the earlier lines.\n"
                          "- The line may stop in mid-sentence because it is still being said: translate what is there, don't guess the rest.\n"
                          "- Use the terms %2 speakers in that field really use. Keep numbers as they are.\n")
               .arg(src, tgt) + terms(c, text, 60);
}

static QString batchPrompt(const TranslateContext &c, const QString &text)
{
    const QString src = langs::english(c.src), tgt = langs::english(c.tgt);
    if (c.book)
        return QStringLiteral("You translate a %1 book into natural, readable written %2.\n"
                              "Input paragraphs look like \"1|text\". Reply with exactly one line per paragraph, same numbers, as \"1|translation\", "
                              "with no line breaks inside a translation.\n"
                              "Translate all of each paragraph: never merge, shorten, skip or explain. %2 only, no %1.\n%3")
                   .arg(src, tgt, bookRules(tgt)) + terms(c, text, 0);
    return QStringLiteral("You translate %1 video subtitles into natural, concise spoken %2.\n"
                          "Input lines look like \"1|text\". Reply with exactly one line per input line, same numbers, as \"1|translation\".\n"
                          "Rules:\n"
                          "- Never merge, skip or explain lines. %2 only: no %1, no romanisation.\n"
                          "- Lines may come from speech recognition: fix obvious mis-hearings using the context.\n"
                          "- Use the terms %2 speakers in that field really use.\n")
               .arg(src, tgt) + terms(c, text, 0);
}

QString Translators::tidy(const QString &answer)
{
    QString s = answer;
    static const QRegularExpression think(QStringLiteral("<think>.*?</think>"), QRegularExpression::DotMatchesEverythingOption);
    s.remove(think);
    s = s.trimmed();
    static const QRegularExpression label(QStringLiteral("^(translation|คำแปล)\\s*[:：]\\s*"), QRegularExpression::CaseInsensitiveOption);
    s.remove(label);
    const QString pairs[][2] = {{"\"", "\""}, {"“", "”"}, {"「", "」"}, {"'", "'"}};
    for (const auto &p : pairs)
        if (s.size() >= 2 && s.startsWith(p[0]) && s.endsWith(p[1]))
            s = s.mid(p[0].size(), s.size() - p[0].size() - p[1].size()).trimmed();
    // Thai sentences have no full stop ("น." and other short forms do)
    static const QRegularExpression stop(QStringLiteral("(?:(?<=[\\x{0e01}-\\x{0e4e}]{4})|(?<=[\\x{0e30}-\\x{0e4e}])|(?<=[\\x{0e30}-\\x{0e4e}][\\x{0e01}-\\x{0e2e}]))\\.$"));
    s.remove(stop);
    return s;
}

void TranslateJob::cancel()
{
    m_finished = true; // first: aborting calls the finished handler, which must not report an error
    if (m_reply)
        m_reply->abort();
}

void TranslateJob::finish(const QString &text, const QString &error)
{
    if (m_finished)
        return;
    m_finished = true;
    emit done(Translators::tidy(text), error);
}

static QJsonArray chatMessages(const TranslateRequest &r, const QString &model)
{
    QJsonArray m;
    if (const auto style = Translators::style(model); style != Translators::Style::Chat) {
        QStringList before;
        for (qsizetype i = std::max<qsizetype>(0, r.history.size() - 3); i < r.history.size(); ++i)
            before << r.history[i].src;
        m.append(QJsonObject{{"role", "user"}, {"content", Translators::plainPrompt(style, r.ctx, r.src, before)}});
        return m;
    }
    m.append(QJsonObject{{"role", "system"}, {"content", Translators::systemPrompt(r.ctx, r.src)}});
    for (const auto &t : r.history) {
        m.append(QJsonObject{{"role", "user"}, {"content", t.src}});
        m.append(QJsonObject{{"role", "assistant"}, {"content", t.out}});
    }
    if (!r.src.isEmpty())
        m.append(QJsonObject{{"role", "user"}, {"content", r.src}});
    return m;
}

static QString base(QString url, const QString &fallback)
{
    url = url.trimmed();
    if (url.isEmpty())
        url = fallback;
    while (url.endsWith(u'/'))
        url.chop(1);
    return url;
}

static QNetworkRequest jsonRequest(const QUrl &u, const QString &key = {})
{
    QNetworkRequest q(u);
    q.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    q.setAttribute(QNetworkRequest::Http2AllowedAttribute, true);
    q.setTransferTimeout(120000); // the first line waits for the model to load
    if (!key.trimmed().isEmpty())
        q.setRawHeader("Authorization", "Bearer " + key.trimmed().toUtf8());
    return q;
}

static QByteArray ollamaBody(const TranslatorConfig &c, const TranslateRequest &r, bool noThink, int predict)
{
    const QJsonObject opts{{"temperature", c.temperature}, {"num_predict", predict}};
    QJsonObject body{{"model", c.model}, {"messages", chatMessages(r, c.model)}, {"stream", true}, {"keep_alive", "30m"}, {"options", opts}};
    if (noThink)
        body["think"] = false;
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

// the text so far, without a model's <think> part
static void addText(TranslateJob *job, QString &text, bool &inThink, const QString &piece)
{
    QString p = piece;
    while (!p.isEmpty()) {
        if (inThink) {
            const qsizetype e = p.indexOf(QStringLiteral("</think>"));
            if (e < 0)
                return;
            p = p.mid(e + 8);
            inThink = false;
        } else {
            const qsizetype b = p.indexOf(QStringLiteral("<think>"));
            if (b < 0) {
                text += p;
                break;
            }
            text += p.left(b);
            p = p.mid(b + 7);
            inThink = true;
        }
    }
    Q_UNUSED(job);
}

static void startOllama(TranslateJob *job, const TranslatorConfig &c, const TranslateRequest &r, QNetworkAccessManager *net, bool noThink)
{
    const QUrl u(base(c.url, QStringLiteral("http://127.0.0.1:11434")) + QStringLiteral("/api/chat"));
    QNetworkReply *rep = net->post(jsonRequest(u, c.key), ollamaBody(c, r, noThink, r.ctx.book ? 3000 : 300));
    job->m_reply = rep;
    QObject::connect(rep, &QNetworkReply::readyRead, job, [job, rep] {
        job->m_buf += rep->readAll();
        qsizetype nl;
        while ((nl = job->m_buf.indexOf('\n')) >= 0) {
            const QByteArray line = job->m_buf.left(nl).trimmed();
            job->m_buf.remove(0, nl + 1);
            if (line.isEmpty())
                continue;
            const QJsonObject o = QJsonDocument::fromJson(line).object();
            if (o.contains("error")) {
                job->m_buf = "!" + o.value("error").toString().toUtf8();
                return;
            }
            const QString piece = o.value("message").toObject().value("content").toString();
            if (!piece.isEmpty()) {
                if (job->m_firstMs < 0)
                    job->m_firstMs = double(QDateTime::currentMSecsSinceEpoch() - job->m_started);
                addText(job, job->m_text, job->m_inThink, piece);
                emit job->partial(Translators::tidy(job->m_text));
            }
        }
    });
    QObject::connect(rep, &QNetworkReply::finished, job, [job, rep, c, r, net, noThink] {
        rep->deleteLater();
        if (job->m_finished)
            return;
        const QByteArray rest = rep->readAll();
        QString err;
        if (job->m_buf.startsWith('!'))
            err = QString::fromUtf8(job->m_buf.mid(1));
        else if (rep->error() != QNetworkReply::NoError) {
            // Ollama's own words (what's left unread, without a newline), not just "Internal Server Error"
            const QJsonObject o = QJsonDocument::fromJson((job->m_buf + rest).trimmed()).object();
            err = o.contains("error") ? o.value("error").toString() : rep->errorString();
            const int code = rep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (code)
                err = QStringLiteral("Ollama %1: %2").arg(code).arg(err);
        }
        if (!err.isEmpty())
            qWarning("ollama (%s): %s", qPrintable(c.model), qPrintable(err));
        // a model that can't be told "don't think" (or Ollama that doesn't know the word): asked again without it
        if (!err.isEmpty() && noThink && job->m_text.isEmpty() && job->m_retries++ == 0) {
            job->m_buf.clear();
            job->m_text.clear();
            startOllama(job, c, r, net, false);
            return;
        }
        job->finish(job->m_text, err);
    });
}

static void startOpenAi(TranslateJob *job, const TranslatorConfig &c, const TranslateRequest &r, QNetworkAccessManager *net, bool plain)
{
    const QUrl u(base(c.url, QStringLiteral("https://api.openai.com/v1")) + QStringLiteral("/chat/completions"));
    QJsonObject body{{"model", c.model}, {"messages", chatMessages(r, c.model)}, {"stream", true}};
    if (!plain)
        body["temperature"] = c.temperature;
    QNetworkReply *rep = net->post(jsonRequest(u, c.key), QJsonDocument(body).toJson(QJsonDocument::Compact));
    job->m_reply = rep;
    QObject::connect(rep, &QNetworkReply::readyRead, job, [job, rep] {
        job->m_buf += rep->readAll();
        qsizetype nl;
        while ((nl = job->m_buf.indexOf('\n')) >= 0) {
            const QByteArray line = job->m_buf.left(nl).trimmed();
            job->m_buf.remove(0, nl + 1);
            if (!line.startsWith("data:"))
                continue;
            const QByteArray data = line.mid(5).trimmed();
            if (data == "[DONE]")
                continue;
            const QJsonObject o = QJsonDocument::fromJson(data).object();
            const QJsonArray ch = o.value("choices").toArray();
            if (ch.isEmpty())
                continue;
            const QString piece = ch.first().toObject().value("delta").toObject().value("content").toString();
            if (!piece.isEmpty()) {
                if (job->m_firstMs < 0)
                    job->m_firstMs = double(QDateTime::currentMSecsSinceEpoch() - job->m_started);
                addText(job, job->m_text, job->m_inThink, piece);
                emit job->partial(Translators::tidy(job->m_text));
            }
        }
    });
    QObject::connect(rep, &QNetworkReply::finished, job, [job, rep, c, r, net, plain] {
        rep->deleteLater();
        if (job->m_finished)
            return;
        QString err;
        if (rep->error() != QNetworkReply::NoError) {
            const QByteArray rest = job->m_buf + rep->readAll();
            const QJsonObject o = QJsonDocument::fromJson(rest).object();
            err = o.value("error").toObject().value("message").toString();
            if (err.isEmpty())
                err = rep->errorString();
            // some models take no temperature: asked again without it
            if (!plain && job->m_text.isEmpty() && rep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 400) {
                job->m_buf.clear();
                startOpenAi(job, c, r, net, true);
                return;
            }
        }
        job->finish(job->m_text, err);
    });
}

// DeepL's names: a source has no variant, English / Portuguese / Chinese targets need one
static QString deeplLang(const QString &code, bool target)
{
    if (code == "yue")
        return QStringLiteral("ZH");
    if (target) {
        static const QHash<QString, QString> v{{"en", "EN-US"}, {"pt", "PT-BR"}, {"zh", "ZH-HANS"}, {"zh-TW", "ZH-HANT"}};
        if (v.contains(code))
            return v.value(code);
    }
    return langs::base(code).toUpper();
}

static void startDeepl(TranslateJob *job, const TranslatorConfig &c, const TranslateRequest &r, QNetworkAccessManager *net)
{
    const QString host = c.key.trimmed().endsWith(QStringLiteral(":fx")) ? QStringLiteral("https://api-free.deepl.com") : QStringLiteral("https://api.deepl.com");
    QNetworkRequest q = jsonRequest(QUrl(base(c.url, host) + QStringLiteral("/v2/translate")));
    q.setRawHeader("Authorization", "DeepL-Auth-Key " + c.key.trimmed().toUtf8());
    // DeepL reads context (not translated, not charged): the topic and the last lines
    QStringList ctx;
    if (!r.ctx.topic.isEmpty())
        ctx << r.ctx.topic;
    for (int i = std::max(0, int(r.history.size()) - 6); i < r.history.size(); ++i)
        ctx << r.history[i].src;
    QJsonObject body{{"text", QJsonArray{r.src}}, {"target_lang", deeplLang(r.ctx.tgt, true)}};
    if (r.ctx.src != "auto")
        body["source_lang"] = deeplLang(r.ctx.src, false);
    if (!ctx.isEmpty())
        body["context"] = ctx.join(u'\n');
    QNetworkReply *rep = net->post(q, QJsonDocument(body).toJson(QJsonDocument::Compact));
    job->m_reply = rep;
    QObject::connect(rep, &QNetworkReply::finished, job, [job, rep] {
        rep->deleteLater();
        if (job->m_finished)
            return;
        const QByteArray all = rep->readAll();
        const QJsonObject o = QJsonDocument::fromJson(all).object();
        if (rep->error() != QNetworkReply::NoError) {
            const QString m = o.value("message").toString();
            job->finish({}, m.isEmpty() ? rep->errorString() : m);
            return;
        }
        const QJsonArray t = o.value("translations").toArray();
        job->m_firstMs = double(QDateTime::currentMSecsSinceEpoch() - job->m_started);
        job->finish(t.isEmpty() ? QString() : t.first().toObject().value("text").toString(), t.isEmpty() ? QStringLiteral("DeepL gave nothing") : QString());
    });
}

TranslateJob *Translators::start(const TranslatorConfig &c, const TranslateRequest &r, QNetworkAccessManager *net, QObject *parent)
{
    auto *job = new TranslateJob;
    job->setParent(parent);
    job->m_started = QDateTime::currentMSecsSinceEpoch();
    if (c.kind == "ollama")
        startOllama(job, c, r, net, true);
    else if (c.kind == "openai")
        startOpenAi(job, c, r, net, false);
    else if (c.kind == "deepl")
        startDeepl(job, c, r, net);
    else
        QMetaObject::invokeMethod(job, [job] { job->finish({}, ui("ยังไม่ได้เลือกตัวแปล", "No translator chosen yet")); }, Qt::QueuedConnection);
    return job;
}

void Translators::warm(const TranslatorConfig &c, const TranslateRequest &r, QNetworkAccessManager *net)
{
    if (c.kind != "ollama" || c.model.isEmpty())
        return;
    // the fixed part read once (one token asked for): later lines start from it
    TranslateRequest w = r;
    w.src = QStringLiteral("Hello.");
    const QUrl u(base(c.url, QStringLiteral("http://127.0.0.1:11434")) + QStringLiteral("/api/chat"));
    QNetworkReply *rep = net->post(jsonRequest(u, c.key), ollamaBody(c, w, true, 1));
    QObject::connect(rep, &QNetworkReply::finished, rep, &QObject::deleteLater);
}

TranslateJob *Translators::ask(const TranslatorConfig &c, const QString &system, const QString &user, QNetworkAccessManager *net, QObject *parent)
{
    auto *job = new TranslateJob;
    job->setParent(parent);
    job->m_started = QDateTime::currentMSecsSinceEpoch();
    QJsonArray msgs;
    if (style(c.model) != Style::Chat) // they know no system message
        msgs = {QJsonObject{{"role", "user"}, {"content", system.isEmpty() ? user : system + u'\n' + user}}};
    else
        msgs = {QJsonObject{{"role", "system"}, {"content", system}}, QJsonObject{{"role", "user"}, {"content", user}}};
    const bool ollama = c.kind == "ollama";
    QJsonObject body{{"model", c.model}, {"messages", msgs}, {"stream", false}};
    if (ollama) {
        body["think"] = false;
        body["keep_alive"] = "30m";
        body["options"] = QJsonObject{{"temperature", c.temperature}};
    }
    const QUrl u(ollama ? base(c.url, QStringLiteral("http://127.0.0.1:11434")) + QStringLiteral("/api/chat")
                        : base(c.url, QStringLiteral("https://api.openai.com/v1")) + QStringLiteral("/chat/completions"));
    QNetworkRequest q = jsonRequest(u, c.key);
    q.setTransferTimeout(600000);
    QNetworkReply *rep = net->post(q, QJsonDocument(body).toJson(QJsonDocument::Compact));
    job->m_reply = rep;
    QObject::connect(rep, &QNetworkReply::finished, job, [job, rep, ollama] {
        rep->deleteLater();
        if (job->m_finished)
            return;
        const QJsonObject o = QJsonDocument::fromJson(rep->readAll()).object();
        if (rep->error() != QNetworkReply::NoError) {
            const QString m = ollama ? o.value("error").toString() : o.value("error").toObject().value("message").toString();
            job->finish({}, m.isEmpty() ? rep->errorString() : m);
            return;
        }
        job->finish(ollama ? o.value("message").toObject().value("content").toString()
                           : o.value("choices").toArray().first().toObject().value("message").toObject().value("content").toString(),
                    {});
    });
    return job;
}

TranslateJob *Translators::models(const TranslatorConfig &c, QNetworkAccessManager *net, QObject *parent)
{
    auto *job = new TranslateJob;
    job->setParent(parent);
    const bool ollama = c.kind == "ollama";
    QNetworkRequest q = jsonRequest(QUrl(ollama ? base(c.url, QStringLiteral("http://127.0.0.1:11434")) + QStringLiteral("/api/tags")
                                                : base(c.url, QStringLiteral("https://api.openai.com/v1")) + QStringLiteral("/models")), c.key);
    q.setTransferTimeout(15000);
    QNetworkReply *rep = net->get(q);
    job->m_reply = rep;
    QObject::connect(rep, &QNetworkReply::finished, job, [job, rep, ollama] {
        rep->deleteLater();
        if (job->m_finished)
            return;
        QStringList names;
        const QJsonObject o = QJsonDocument::fromJson(rep->readAll()).object();
        for (const auto &m : o.value(ollama ? "models" : "data").toArray())
            names << m.toObject().value(ollama ? "name" : "id").toString();
        names.sort();
        job->finish(names.join(u'\n'), rep->error() == QNetworkReply::NoError ? QString() : rep->errorString());
    });
    return job;
}

void Translators::onGpu(const TranslatorConfig &c, QNetworkAccessManager *net, QObject *parent, const std::function<void(double)> &done)
{
    const QUrl u(base(c.url, QStringLiteral("http://127.0.0.1:11434")) + QStringLiteral("/api/ps"));
    if (c.kind != "ollama" || !c.key.isEmpty() || u.scheme() == "https")
        return;
    QNetworkReply *rep = net->get(jsonRequest(u));
    QObject::connect(rep, &QNetworkReply::finished, parent, [rep, c, done] {
        rep->deleteLater();
        double part = -1;
        for (const auto &v : QJsonDocument::fromJson(rep->readAll()).object().value("models").toArray()) {
            const QJsonObject m = v.toObject();
            const QString name = m.value("name").toString();
            if ((name == c.model || name == c.model + ":latest") && m.value("size").toDouble() > 0)
                part = m.value("size_vram").toDouble() / m.value("size").toDouble();
        }
        done(part);
    });
}

// waits for a job on this thread's own event loop
static QString wait(TranslateJob *job, const std::function<bool()> &cancelled)
{
    QEventLoop loop;
    QString text, error;
    QObject::connect(job, &TranslateJob::done, &loop, [&](const QString &t, const QString &e) {
        text = t;
        error = e;
        loop.quit();
    });
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (cancelled && cancelled()) {
            job->cancel();
            error = ui("ยกเลิกแล้ว", "Cancelled");
            loop.quit();
        }
    });
    poll.start(150);
    loop.exec();
    job->deleteLater();
    if (!error.isEmpty())
        throw std::runtime_error(error.toStdString());
    return text;
}

QStringList Translators::batch(const TranslatorConfig &c, const TranslateContext &ctx, const QStringList &lines, const QStringList &before,
                               QNetworkAccessManager *net, const std::function<bool()> &cancelled)
{
    auto single = [&](int i) {
        TranslateRequest r{ctx, {}, lines[i]};
        return wait(start(c, r, net, nullptr), cancelled);
    };
    QStringList out(lines.size());
    if (c.kind == "deepl") {
        for (int i = 0; i < lines.size(); ++i)
            out[i] = single(i);
        return out;
    }
    QString user;
    const Style way = style(c.model);
    if (!before.isEmpty() && way == Style::Chat)
        user = QStringLiteral("Previous lines, for context only, do not translate:\n%1\n\nTranslate:\n").arg(before.join(u'\n'));
    for (int i = 0; i < lines.size(); ++i)
        user += QStringLiteral("%1|%2\n").arg(i + 1).arg(lines[i].simplified());
    const QString answer = way == Style::Chat ? wait(ask(c, batchPrompt(ctx, lines.join(u'\n')), user, net, nullptr), cancelled)
                                              : wait(ask(c, {}, plainPrompt(way, ctx, user.trimmed(), before), net, nullptr), cancelled);
    static const QRegularExpression numbered(QStringLiteral("^\\s*\\**\\[?(\\d+)\\]?\\**\\s*[|｜.:：)]\\s*(.+)$"));
    int last = -1;
    for (const QString &row : answer.split(u'\n')) {
        const auto m = numbered.match(row);
        const int i = m.hasMatch() ? m.captured(1).toInt() - 1 : -1;
        if (ctx.book && !m.hasMatch() && last >= 0 && !row.trimmed().isEmpty()) // a line break inside a paragraph after all
            out[last] += u' ' + row.trimmed();
        if (i >= 0 && i < out.size())
            last = i;
        if (i >= 0 && i < out.size() && out[i].isEmpty())
            out[i] = tidy(m.captured(2));
    }
    for (int i = 0; i < out.size(); ++i) { // skipped, or given back untranslated: that line again by itself
        if (!langs::echoed(out[i], lines[i], ctx.src, ctx.tgt))
            continue;
        const QString again = single(i).simplified();
        if (!again.isEmpty())
            out[i] = again;
        else if (out[i].isEmpty())
            out[i] = lines[i];
    }
    return out;
}
