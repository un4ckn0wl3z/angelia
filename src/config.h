#pragma once
// What Angelia keeps: settings (angelia.ini) and the downloaded models and tools, in its folder under %APPDATA%.

#include "translators.h"

#include <QColor>
#include <QMap>
#include <QRect>
#include <QString>

struct Settings {
    QString language; // the program's own: "th", "en"
    QString src = QStringLiteral("zh"), tgt = QStringLiteral("th");
    QString topic;                          // what the clip is about, terms to use
    QString glossary; // the set used while watching and for files; "" none
    Glossary words;   // what's in it: not kept here (glossary.h)
    QString provider = QStringLiteral("ollama"); // a key of providers
    QMap<QString, TranslatorConfig> providers;
    int historyLines = 10; // earlier lines sent with each new one
    // where the text comes from
    QString mode = QStringLiteral("audio"); // "audio", "screen"
    bool drafts = true;                     // sound: translated while it's still being said
    QString audioDevice;                    // "": what the PC plays now
    QString screen;                         // QScreen name
    QRect area, output;                     // that screen's pixels: the original's place, the translation's (empty: by itself)
    // the translation on screen
    QString font = QStringLiteral("Leelawadee UI");
    int fontPx = 30;
    QColor color = Qt::white, outline = Qt::black;
    int bgOpacity = 55; // %
    QString place = QStringLiteral("below"); // by the original: "below", "above", "cover"
    bool showSource = true;
    bool library = true; // translated lines are kept and used again (memory.h)
    // files
    bool bilingual = false;
    QString downloadDir;
    QString cookies; // the browser that's signed in to the site ("" none, "file": cookieFile)
    QString cookieFile; // a cookies.txt (Netscape format)

    TranslatorConfig translator() const { return providers.value(provider); }
    // the set says what it's about: the topic, meant for something else maybe, is left out
    TranslateContext context() const { return {src, tgt, words.about.isEmpty() ? topic : words.about, false, words.terms}; }
    // may a translation from the library be used, or does it go against the glossary? (DeepL can't be told words: what it gave is all there is)
    bool fits(const QString &from, const QString &out, bool human) const { return human || translator().kind == "deepl" || words.follows(from, out); }
    void load();
    void save() const;
};

namespace store {
QString dir();
}
