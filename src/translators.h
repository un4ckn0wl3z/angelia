#pragma once
// From Hermes. Translators: Ollama (this PC or Ollama Cloud), OpenAI-compatible APIs (OpenAI, Gemini,
// LM Studio, …) and DeepL. The chat ones stream: the translation shows word by word.
//
// The request is built so the AI on this PC can keep what it has already read: the instructions
// and the topic first, then the earlier lines as turns of a conversation (only ever
// added to), then the new line — so each new line costs only itself.

#include "glossary.h"

#include <QList>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QString>
#include <QVector>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

struct TranslateContext {
    QString src = "zh", tgt = "th"; // language codes (langs.h); src may be "auto"
    QString topic;                  // what it's about and the terms the viewer wants
    bool book = false;              // written text to read, not speech
    QVector<Term> terms;            // the glossary's
};

struct Turn {
    QString src, out;
};

struct TranslateRequest {
    TranslateContext ctx;
    QVector<Turn> history; // earlier lines, oldest first
    QString src;           // the line
};

struct TranslatorConfig {
    QString kind = "ollama"; // "ollama", "openai", "deepl", "" (none)
    QString url, key, model;
    double temperature = 0.2;
    QString label() const;
    bool valid() const;
};

// One translation in progress.
class TranslateJob : public QObject {
    Q_OBJECT
public:
    void cancel();
    double firstMs() const { return m_firstMs; } // until the first words came
signals:
    void partial(const QString &soFar);
    void done(const QString &text, const QString &error); // error empty: fine

public: // the translator's side (translators.cpp)
    void finish(const QString &text, const QString &error);
    QPointer<QNetworkReply> m_reply;
    QByteArray m_buf;
    QString m_text;
    bool m_finished = false, m_inThink = false;
    double m_firstMs = -1;
    qint64 m_started = 0;
    int m_retries = 0;
};

class Translators {
public:
    // models made only for translating have their own way of being asked (told by their names)
    enum class Style { Chat, TranslateGemma, Hunyuan };
    static Style style(const QString &model);
    // the one message they get; before: earlier lines
    static QString plainPrompt(Style style, const TranslateContext &c, const QString &text, const QStringList &before);
    static TranslateJob *start(const TranslatorConfig &c, const TranslateRequest &r, QNetworkAccessManager *net, QObject *parent);
    // loads the model and reads the fixed part of the request ahead (Ollama), so the first line is quick
    static void warm(const TranslatorConfig &c, const TranslateRequest &r, QNetworkAccessManager *net);
    // text: what will be translated; a big glossary gives only the words in it
    static QString systemPrompt(const TranslateContext &c, const QString &text = {});
    static QString explainPrompt(const TranslateContext &c, const QString &text); // a page of a book explained to its reader
    static QString tidy(const QString &answer); // what the AI said → the translation alone
    // one whole answer (not streamed)
    static TranslateJob *ask(const TranslatorConfig &c, const QString &system, const QString &user, QNetworkAccessManager *net, QObject *parent);
    // the models this provider has; done(): one name a line
    static TranslateJob *models(const TranslatorConfig &c, QNetworkAccessManager *net, QObject *parent);
    // how much of the loaded model is on the graphics card, 0–1 (−1: unknown); Ollama on this PC only
    static void onGpu(const TranslatorConfig &c, QNetworkAccessManager *net, QObject *parent, const std::function<void(double)> &done);

    // many lines at once, for files. Blocks (runs its own event loop); throws std::runtime_error
    static QStringList batch(const TranslatorConfig &c, const TranslateContext &ctx, const QStringList &lines, const QStringList &before,
                             QNetworkAccessManager *net, const std::function<bool()> &cancelled);
};
