#include "langs.h"
#include "ui.h"

static const QString kHan = QStringLiteral("[\\x{3400}-\\x{9fff}]");
static const QString kLatin = QStringLiteral("[A-Za-z\\x{00c0}-\\x{024f}\\x{1e00}-\\x{1eff}]");
static const QString kCyrillic = QStringLiteral("[\\x{0400}-\\x{04ff}]");

const QList<Lang> &langs::all()
{
    static const QList<Lang> l = {
        {"zh", QStringLiteral("จีน"), "Chinese", kHan, "chi zho cmn", ""},
        {"yue", QStringLiteral("จีนกวางตุ้ง"), "Cantonese", kHan, "yue", ""},
        {"en", QStringLiteral("อังกฤษ"), "English", kLatin, "eng", ""},
        {"ja", QStringLiteral("ญี่ปุ่น"), "Japanese", "[\\x{3040}-\\x{30ff}\\x{3400}-\\x{9fff}]", "jpn", ""},
        {"ko", QStringLiteral("เกาหลี"), "Korean", "[\\x{ac00}-\\x{d7af}]", "kor", "korean"},
        {"th", QStringLiteral("ไทย"), "Thai", "[\\x{0e00}-\\x{0e7f}]", "tha", "th"},
        {"vi", QStringLiteral("เวียดนาม"), "Vietnamese", kLatin, "vie", "latin"},
        {"id", QStringLiteral("อินโดนีเซีย"), "Indonesian", kLatin, "ind", ""},
        {"ms", QStringLiteral("มาเลย์"), "Malay", kLatin, "may msa", ""},
        {"hi", QStringLiteral("ฮินดี"), "Hindi", "[\\x{0900}-\\x{097f}]", "hin", "devanagari"},
        {"ar", QStringLiteral("อาหรับ"), "Arabic", "[\\x{0600}-\\x{06ff}]", "ara", "arabic"},
        {"ru", QStringLiteral("รัสเซีย"), "Russian", kCyrillic, "rus", "eslav"},
        {"uk", QStringLiteral("ยูเครน"), "Ukrainian", kCyrillic, "ukr", "eslav"},
        {"fr", QStringLiteral("ฝรั่งเศส"), "French", kLatin, "fre fra", ""},
        {"de", QStringLiteral("เยอรมัน"), "German", kLatin, "ger deu", ""},
        {"es", QStringLiteral("สเปน"), "Spanish", kLatin, "spa", ""},
        {"pt", QStringLiteral("โปรตุเกส"), "Portuguese", kLatin, "por", ""},
        {"it", QStringLiteral("อิตาลี"), "Italian", kLatin, "ita", ""},
        {"nl", QStringLiteral("ดัตช์"), "Dutch", kLatin, "dut nld", ""},
        {"pl", QStringLiteral("โปแลนด์"), "Polish", kLatin, "pol", ""},
        {"tr", QStringLiteral("ตุรกี"), "Turkish", kLatin, "tur", ""},
    };
    return l;
}

QString langs::name(const Lang &l) { return g_english ? l.english : l.thai; }

QString langs::base(const QString &code) { return code.section(u'-', 0, 0); }

const Lang *langs::find(const QString &code)
{
    for (const Lang &l : all())
        if (l.code == base(code))
            return &l;
    return nullptr;
}

QString langs::english(const QString &code)
{
    if (code == "zh")
        return QStringLiteral("Simplified Chinese");
    if (code == "zh-TW")
        return QStringLiteral("Traditional Chinese (Taiwan)");
    const Lang *l = find(code);
    return l ? l->english : QStringLiteral("foreign-language");
}

QList<QPair<QString, QString>> langs::sources()
{
    QList<QPair<QString, QString>> r{{"auto", ui("ตรวจอัตโนมัติ", "Detect automatically")}};
    for (const Lang &l : all())
        r.append({l.code, name(l)});
    return r;
}

QList<QPair<QString, QString>> langs::targets()
{
    QList<QPair<QString, QString>> r;
    for (const Lang &l : all()) {
        if (l.code == "yue")
            continue;
        r.append({l.code, l.code == "zh" ? ui("จีนตัวย่อ", "Chinese (Simplified)") : name(l)});
        if (l.code == "zh")
            r.append({"zh-TW", ui("จีนตัวเต็ม", "Chinese (Traditional)")});
    }
    return r;
}

bool langs::senseVoice(const QString &c) { return c == "zh" || c == "yue" || c == "en" || c == "ja" || c == "ko"; }

QRegularExpression langs::script(const QString &code)
{
    const Lang *l = find(code);
    return QRegularExpression(l ? l->script : QStringLiteral("\\p{L}"));
}

bool langs::latin(const QString &code)
{
    const Lang *l = find(code);
    return l && l->script == kLatin;
}

QString langs::fromTag(const QString &tag)
{
    QString t = tag.toLower();
    if (t.startsWith("ai-")) // Bilibili's machine-made ones
        t.remove(0, 3);
    static const QRegularExpression sep(QStringLiteral("[-_]"));
    t = t.section(sep, 0, 0);
    if (t.isEmpty())
        return {};
    for (const Lang &l : all())
        if (l.code == t || l.tags.split(u' ').contains(t))
            return l.code;
    return {};
}

bool langs::related(const QString &a, const QString &b)
{
    auto chinese = [](const QString &c) { return base(c) == "zh" || c == "yue"; };
    return base(a) == base(b) || (chinese(a) && chinese(b));
}

static int count(const QString &s, const QRegularExpression &re)
{
    int n = 0;
    for (auto it = re.globalMatch(s); it.hasNext(); it.next())
        ++n;
    return n;
}

bool langs::echoed(const QString &answer, const QString &line, const QString &src, const QString &tgt)
{
    if (answer.isEmpty() || (line.size() > 15 && answer.compare(line, Qt::CaseInsensitive) == 0))
        return true;
    const QRegularExpression s = script(src == "auto" ? QStringLiteral("zh") : src), t = script(tgt);
    if (s.pattern() == t.pattern() || latin(src)) // Latin names and terms are normal in any language
        return false;
    return count(answer, s) > count(answer, t);
}
