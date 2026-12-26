#pragma once
// Languages: names, scripts, and which engine takes each one.

#include <QList>
#include <QRegularExpression>
#include <QString>

struct Lang {
    QString code, thai, english; // "zh", "จีน", "Chinese"
    QString script;              // a regex for one letter of it
    QString tags;                // ISO 639-2 names found in video files
    QString ocr;                 // a reading model of its own ("": the base one reads it)
};

namespace langs {
const QList<Lang> &all();
QString name(const Lang &l); // in the language the program speaks
const Lang *find(const QString &code); // "zh-TW" → Chinese; nullptr if unknown
QString base(const QString &code);
QString english(const QString &code); // for the AI: "zh-TW" → "Traditional Chinese (Taiwan)"
QList<QPair<QString, QString>> sources(); // code, name — with "auto"
QList<QPair<QString, QString>> targets(); // with both kinds of Chinese
bool senseVoice(const QString &code);     // read by SenseVoice (fast); others by Whisper
QRegularExpression script(const QString &code); // one letter of the language ("auto": any letter)
bool latin(const QString &code);
QString fromTag(const QString &tag); // "eng", "zh-CN", "ai-zh", "pt_BR" → a code, "" if unknown
bool related(const QString &a, const QString &b);
// true if an AI gave the source back instead of translating it
bool echoed(const QString &answer, const QString &line, const QString &src, const QString &tgt);
} // namespace langs
