#include "config.h"

#include <QDir>
#include <QFile>
#include <QLocale>
#include <QSettings>
#include <QStandardPaths>

QString store::dir()
{
    static const QString d = [] {
        QString p = qEnvironmentVariable("ANGELIA_HOME");
        if (p.isEmpty())
            p = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QDir().mkpath(p);
        return p;
    }();
    return d;
}

static QString iniPath() { return store::dir() + QStringLiteral("/angelia.ini"); }

void Settings::load()
{
    providers = {
        {"ollama", {"ollama", "http://127.0.0.1:11434", "", "gemma4:e4b"}},
        {"ollama_cloud", {"ollama", "https://ollama.com", "", "gemma4:31b"}},
        {"openai", {"openai", "https://api.openai.com/v1", "", ""}},
        {"deepl", {"deepl", "", "", ""}},
    };
    downloadDir = QDir(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).filePath("Angelia");
    // the first time: Thai on a Thai PC. A copy from before there was a choice stays Thai
    const bool first = !QFile::exists(iniPath());
    language = first && QLocale::system().language() != QLocale::Thai ? QStringLiteral("en") : QStringLiteral("th");
    if (first && language == "en")
        tgt = QStringLiteral("en");
    QSettings s(iniPath(), QSettings::IniFormat);
    auto text = [&](const char *k, QString &v) { v = s.value(k, v).toString(); };
    text("language", language);
    text("src", src);
    text("tgt", tgt);
    text("topic", topic);
    text("glossary", glossary);
    text("provider", provider);
    for (auto it = providers.begin(); it != providers.end(); ++it) {
        s.beginGroup("translator_" + it.key());
        text("url", it->url);
        text("key", it->key);
        text("model", it->model);
        s.endGroup();
    }
    if (!providers.contains(provider))
        provider = QStringLiteral("ollama");
    historyLines = s.value("historyLines", historyLines).toInt();
    text("mode", mode);
    text("audioDevice", audioDevice);
    drafts = s.value("drafts", drafts).toBool();
    text("screen", screen);
    area = s.value("area", area).toRect();
    output = s.value("output", output).toRect();
    text("font", font);
    fontPx = s.value("fontPx", fontPx).toInt();
    color = QColor(s.value("color", color.name()).toString());
    outline = QColor(s.value("outline", outline.name()).toString());
    bgOpacity = s.value("bgOpacity", bgOpacity).toInt();
    text("place", place);
    showSource = s.value("showSource", showSource).toBool();
    library = s.value("library", library).toBool();
    bilingual = s.value("bilingual", bilingual).toBool();
    text("downloadDir", downloadDir);
    text("cookies", cookies);
    text("cookie_file", cookieFile);
}

void Settings::save() const
{
    QSettings s(iniPath(), QSettings::IniFormat);
    s.setValue("language", language);
    s.setValue("src", src);
    s.setValue("tgt", tgt);
    s.setValue("topic", topic);
    s.setValue("glossary", glossary);
    s.setValue("provider", provider);
    for (auto it = providers.begin(); it != providers.end(); ++it) {
        s.beginGroup("translator_" + it.key());
        s.setValue("url", it->url);
        s.setValue("key", it->key);
        s.setValue("model", it->model);
        s.endGroup();
    }
    s.setValue("historyLines", historyLines);
    s.setValue("mode", mode);
    s.setValue("audioDevice", audioDevice);
    s.setValue("drafts", drafts);
    s.setValue("screen", screen);
    s.setValue("area", area);
    s.setValue("output", output);
    s.setValue("font", font);
    s.setValue("fontPx", fontPx);
    s.setValue("color", color.name());
    s.setValue("outline", outline.name());
    s.setValue("bgOpacity", bgOpacity);
    s.setValue("place", place);
    s.setValue("showSource", showSource);
    s.setValue("library", library);
    s.setValue("bilingual", bilingual);
    s.setValue("downloadDir", downloadDir);
    s.setValue("cookies", cookies);
    s.setValue("cookie_file", cookieFile);
    s.sync();
    QFile::setPermissions(iniPath(), QFile::ReadOwner | QFile::WriteOwner); // API keys are in it
}
