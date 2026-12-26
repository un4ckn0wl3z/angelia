#include "files.h"

#include "audio.h"
#include "langs.h"
#include "memory.h"
#include "ui.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringDecoder>
#include <QTemporaryDir>

#include <algorithm>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#endif

constexpr int kBatch = 20;

static std::runtime_error fail(const QString &s) { return std::runtime_error(s.toStdString()); }

const QStringList &files::subtitleTypes()
{
    static const QStringList l{"srt", "ass", "ssa", "vtt"};
    return l;
}

const QStringList &files::mediaTypes()
{
    static const QStringList l{"mp4", "mkv", "flv", "webm", "mov", "avi", "ts", "m4v", "wmv", "mp3", "m4a", "wav", "flac", "aac", "ogg", "opus"};
    return l;
}

static QString stamp(double t)
{
    const qint64 ms = std::max<qint64>(0, qRound64(t * 1000));
    return QStringLiteral("%1:%2:%3,%4").arg(ms / 3600000, 2, 10, QLatin1Char('0')).arg(ms / 60000 % 60, 2, 10, QLatin1Char('0'))
        .arg(ms / 1000 % 60, 2, 10, QLatin1Char('0')).arg(ms % 1000, 3, 10, QLatin1Char('0'));
}

QString files::writeSrt(const QList<Cue> &cues)
{
    QString s;
    for (qsizetype i = 0; i < cues.size(); ++i)
        s += QStringLiteral("%1\n%2 --> %3\n").arg(i + 1).arg(stamp(cues[i].start), stamp(cues[i].end)) + cues[i].text + QStringLiteral("\n\n");
    return s;
}

QList<Cue> files::parseSrt(const QString &raw)
{
    const QString text = QString(raw).remove(u'\r');
    static const QRegularExpression times(QStringLiteral("(\\d+):(\\d\\d):(\\d\\d)[,.](\\d{3})\\s*-->\\s*(\\d+):(\\d\\d):(\\d\\d)[,.](\\d{3})[^\\n]*"));
    static const QRegularExpression number(QStringLiteral("\\n\\s*\\d+\\s*$")), tags(QStringLiteral("<[^>]*>|\\{[^}]*\\}"));
    QList<QRegularExpressionMatch> marks;
    for (auto it = times.globalMatch(text); it.hasNext();)
        marks << it.next();
    auto sec = [](const QRegularExpressionMatch &m, int i) {
        return m.captured(i).toInt() * 3600 + m.captured(i + 1).toInt() * 60 + m.captured(i + 2).toInt() + m.captured(i + 3).toInt() / 1000.0;
    };
    QList<Cue> cues;
    for (qsizetype i = 0; i < marks.size(); ++i) {
        const bool last = i + 1 == marks.size();
        const qsizetype from = marks[i].capturedEnd();
        QString body = text.mid(from, last ? -1 : marks[i + 1].capturedStart() - from);
        if (!last)
            body.remove(number); // the next one's number
        body = body.remove(tags).simplified();
        if (!body.isEmpty())
            cues.append({sec(marks[i], 1), sec(marks[i], 5), body});
    }
    return cues;
}

QString files::decode(const QByteArray &raw)
{
    if (raw.startsWith("\xff\xfe") || raw.startsWith("\xfe\xff"))
        return QStringDecoder(QStringDecoder::Utf16)(raw);
    QStringDecoder utf8(QStringDecoder::Utf8);
    const QString s = utf8(raw);
    if (!utf8.hasError())
        return s;
#ifdef _WIN32 // many Chinese subtitle files
    const int n = MultiByteToWideChar(54936, 0, raw.constData(), int(raw.size()), nullptr, 0);
    QString gb(n, Qt::Uninitialized);
    MultiByteToWideChar(54936, 0, raw.constData(), int(raw.size()), reinterpret_cast<wchar_t *>(gb.data()), n);
    return gb;
#else
    QStringDecoder gb("GB18030");
    return gb.isValid() ? QString(gb(raw)) : s;
#endif
}

QByteArray files::cookies(const QByteArray &raw)
{
    const QString text = decode(raw); // Notepad may have saved it as UTF-16, or with a mark at the start
    if (const QString t = text.trimmed(); t.startsWith(u'[') || t.startsWith(u'{'))
        throw fail(ui("ไฟล์คุกกี้นี้เป็น JSON ต้องส่งออกเป็นแบบ Netscape (cookies.txt)", "These cookies are JSON: export them in the Netscape format (cookies.txt)"));
    static const QRegularExpression space(QStringLiteral("\\s+"));
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QByteArray out = "# Netscape HTTP Cookie File\n";
    int good = 0, old = 0;
    for (QString row : text.split(u'\n')) {
        while (row.endsWith(u'\r'))
            row.chop(1);
        if (row.trimmed().isEmpty() || (row.startsWith(u'#') && !row.startsWith(QStringLiteral("#HttpOnly_"))))
            continue;
        // site, subdomains, path, secure, expires, name, value (which may be empty)
        QStringList f = row.split(u'\t');
        if (f.size() == 1) // pasted somewhere that made spaces of the tabs
            f = row.trimmed().split(space);
        if (f.size() == 6)
            f << QString();
        if (f.size() != 7)
            continue;
        bool number = false;
        const qint64 until = f[4].isEmpty() ? 0 : qint64(f[4].toDouble(&number));
        if (!f[4].isEmpty() && !number)
            continue;
        if (until > 0 && until < now) {
            ++old;
            continue;
        }
        f[4] = QString::number(std::max<qint64>(0, until)); // 0: until the browser closes
        out += f.join(u'\t').toUtf8() + '\n';
        ++good;
    }
    if (!good && old)
        throw fail(ui("คุกกี้ในไฟล์นี้หมดอายุหมดแล้ว ล็อกอินแล้วส่งออก cookies.txt ใหม่", "Every cookie in this file has expired: sign in and export cookies.txt again"));
    if (!good)
        throw fail(ui("ไฟล์นี้ไม่ใช่ cookies.txt แบบ Netscape", "This file isn't a cookies.txt in the Netscape format"));
    return out;
}

QByteArray files::cookiesFrom(const QString &path)
{
    QFile f(path);
    if (path.isEmpty() || !f.open(QIODevice::ReadOnly))
        throw fail(ui("เปิดไฟล์คุกกี้ไม่ได้: ", "Can't open the cookies file: ") + path);
    return cookies(f.read(16 << 20));
}

bool files::usable(const QList<Cue> &cues, const QString &tag, const QString &src, const QString &tgt)
{
    if (cues.isEmpty())
        return false;
    const QString label = langs::fromTag(tag);
    if (!label.isEmpty()) {
        if (src != "auto" && !langs::related(label, src))
            return false;
        if (src == "auto" && langs::related(label, tgt))
            return false;
    }
    const auto re = langs::script(src);
    const auto hits = std::count_if(cues.begin(), cues.end(), [&](const Cue &c) { return c.text.contains(re); });
    return hits * 2 >= cues.size();
}

namespace {

struct Run {
    const Settings &s;
    const Status &status;
    const Cancelled &cancelled;
    QString ff{};

    void check() const
    {
        if (cancelled && cancelled())
            throw fail(ui("ยกเลิกแล้ว", "Cancelled"));
    }

    // a program run to its end, however long; its output as it comes
    int run(QProcess &p, const QString &exe, const QStringList &args, const std::function<void()> &onOutput = {}) const
    {
        p.start(exe, args);
        if (!p.waitForStarted(30000))
            throw fail(ui("เปิด %1 ไม่ได้: %2", "Can't open %1: %2").arg(QFileInfo(exe).fileName(), p.errorString()));
        while (p.state() != QProcess::NotRunning) {
            if (!p.waitForReadyRead(200) && p.state() == QProcess::Running)
                p.waitForFinished(1);
            if (onOutput)
                onOutput();
            if (cancelled && cancelled()) {
                p.kill();
                p.waitForFinished(3000);
                check();
            }
        }
        if (onOutput)
            onOutput();
        return p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
    }

    QString info(const QString &media) const
    {
        QProcess p;
        run(p, ff, {"-hide_banner", "-nostdin", "-i", media});
        return QString::fromUtf8(p.readAllStandardError());
    }

    QList<Cue> toCues(const QStringList &args) const
    {
        QProcess p;
        run(p, ff, QStringList{"-hide_banner", "-nostdin", "-v", "error"} + args + QStringList{"-f", "srt", "-"});
        return files::parseSrt(QString::fromUtf8(p.readAllStandardOutput()));
    }

    QList<Cue> readSubs(const QString &path)
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            throw fail(ui("เปิดไฟล์ไม่ได้: ", "Can't open the file: ") + path);
        const QString text = files::decode(f.readAll()), type = QFileInfo(path).suffix().toLower();
        if (type == "srt")
            return files::parseSrt(text);
        if (ff.isEmpty())
            ff = downloads::ffmpeg(status, cancelled);
        QTemporaryDir d;
        QFile t(d.filePath("in." + type));
        if (!t.open(QIODevice::WriteOnly))
            throw fail(t.errorString());
        t.write(text.toUtf8());
        t.close();
        return toCues({"-i", t.fileName()});
    }

    // beside the file first, then inside it
    QList<Cue> findSubs(const QString &media, QString *from)
    {
        const QFileInfo m(media);
        const QString stem = m.completeBaseName();
        for (const QFileInfo &f : m.dir().entryInfoList(QDir::Files, QDir::Name)) {
            const QString name = f.completeBaseName();
            if (!files::subtitleTypes().contains(f.suffix().toLower()) || (name != stem && !name.startsWith(stem + u'.')) ||
                f.fileName().endsWith(u'.' + s.tgt + ".srt"))
                continue;
            const auto cues = readSubs(f.filePath());
            if (files::usable(cues, name.mid(stem.size() + 1), s.src, s.tgt)) {
                *from = ui("ไฟล์ซับ ", "subtitle file ") + f.fileName();
                return cues;
            }
        }
        static const QRegularExpression track(QStringLiteral("Stream #0:\\d+(?:\\[\\w+\\])?(?:\\((\\w+)\\))?: Subtitle:"));
        const QString about = info(media);
        int n = 0;
        for (auto it = track.globalMatch(about); it.hasNext(); ++n) {
            const QString tag = it.next().captured(1);
            const auto cues = toCues({"-i", media, "-map", QStringLiteral("0:s:%1").arg(n)});
            if (files::usable(cues, tag, s.src, s.tgt)) {
                *from = ui("ซับในไฟล์วิดีโอ", "subtitles in the video file");
                return cues;
            }
        }
        return {};
    }

    QList<Cue> transcribe(const QString &media) const
    {
        Speech speech(s.src, false, status, cancelled);
        static const QRegularExpression length(QStringLiteral("Duration: (\\d+):(\\d\\d):(\\d\\d)"));
        const auto m = length.match(info(media));
        const double total = m.captured(1).toInt() * 3600 + m.captured(2).toInt() * 60 + m.captured(3).toInt();
        QProcess p;
        // the pipe stays full only as far as this much is read: ffmpeg waits, memory doesn't grow with the film
        QList<Cue> cues;
        QByteArray buf;
        qint64 done = 0;
        int shown = -1;
        const int block = audio::kRate * 4;
        p.start(ff, {"-v", "error", "-nostdin", "-i", media, "-vn", "-ac", "1", "-ar", QString::number(audio::kRate), "-f", "f32le", "-"});
        if (!p.waitForStarted(30000))
            throw fail(ui("เปิด ffmpeg ไม่ได้: ", "Can't start ffmpeg: ") + p.errorString());
        while (true) {
            const bool more = p.waitForReadyRead(200) || p.state() != QProcess::NotRunning;
            buf += p.readAllStandardOutput();
            for (; buf.size() >= block || (!more && !buf.isEmpty()); ) {
                const int n = int(std::min<qsizetype>(buf.size(), block) / 4);
                if (cancelled && cancelled()) {
                    p.kill();
                    p.waitForFinished(3000);
                    check();
                }
                cues += speech.feed(reinterpret_cast<const float *>(buf.constData()), n);
                buf.remove(0, std::max(n * 4, 1));
                done += n;
                const int pct = total > 0 ? std::min(99, int(double(done) / audio::kRate * 100 / total)) : 0;
                if (pct != shown)
                    status(ui("ถอดเสียง %1%", "Transcribing %1%").arg(shown = pct));
            }
            if (!more)
                break;
        }
        cues += speech.feed(nullptr, 0, true);
        if (done == 0)
            throw fail(ui("อ่านเสียงจากไฟล์นี้ไม่ได้: ", "Can't read the sound in this file: ") + QString::fromUtf8(p.readAllStandardError()).right(300));
        return cues;
    }

    QString download(const QString &url) const
    {
        const QString exe = downloads::ytDlp(status, cancelled);
        if (!QDir().mkpath(s.downloadDir))
            throw fail(ui("สร้างโฟลเดอร์ไม่ได้: ", "Can't make the folder: ") + s.downloadDir);
        QStringList a{"--no-playlist", "--windows-filenames", "--newline", "--encoding", "utf-8", "--no-simulate",
                      "-f", "bv*[height<=1080]+ba/b", "--merge-output-format", "mp4", "-P", s.downloadDir, "-o", "%(title).100B [%(id)s].%(ext)s",
                      "--ffmpeg-location", ff, "--print", "after_move:ANGELIA-FILE:%(filepath)s", "--progress"};
        if (s.src != "auto") { // with "auto" there's no telling which of a site's subtitles is the original
            const QString lang = langs::related(s.src, "zh") ? QStringLiteral("(yue|zh)") : s.src;
            a << "--write-subs" << "--sub-langs" << QStringLiteral("(ai-)?%1([-_].*)?").arg(lang);
        }
        // a copy, gone afterwards: yt-dlp writes the site's new cookies back into the file it's given
        QTemporaryDir tmp;
        if (s.cookies == "file") {
            const QByteArray text = files::cookiesFrom(s.cookieFile);
            QFile f(tmp.filePath("cookies.txt"));
            if (!tmp.isValid() || !f.open(QIODevice::WriteOnly) || f.write(text) != text.size())
                throw fail(ui("เตรียมไฟล์คุกกี้ไม่ได้: ", "Can't prepare the cookies: ") + f.errorString());
            f.close();
            a << "--cookies" << f.fileName();
        } else if (!s.cookies.isEmpty())
            a << "--cookies-from-browser" << s.cookies;
        a << "--" << url;
        status(ui("กำลังเปิดลิงก์…", "Opening the link…"));
        QProcess p;
        QByteArray buf;
        QString file;
        static const QRegularExpression pct(QStringLiteral("\\[download\\]\\s+(\\d+)(?:\\.\\d+)?%"));
        int shown = -1;
        const int code = run(p, exe, a, [&] {
            buf += p.readAllStandardOutput();
            qsizetype nl;
            while ((nl = buf.indexOf('\n')) >= 0) {
                const QString row = QString::fromUtf8(buf.left(nl)).trimmed();
                buf.remove(0, nl + 1);
                if (row.startsWith("ANGELIA-FILE:"))
                    file = row.mid(13);
                else if (const auto m = pct.match(row); m.hasMatch() && m.captured(1).toInt() != shown)
                    status(ui("ดาวน์โหลดคลิป %1%", "Downloading the video %1%").arg(shown = m.captured(1).toInt()));
            }
        });
        if (code != 0 || file.isEmpty()) {
            const QStringList err = QString::fromUtf8(p.readAllStandardError()).split(u'\n', Qt::SkipEmptyParts);
            throw fail(ui("โหลดคลิปไม่ได้: ", "Can't download the video: ") + (err.isEmpty() ? QString::number(code) : err.last().trimmed()));
        }
        return file;
    }
};

void save(const QString &path, const QList<Cue> &cues)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(files::writeSrt(cues).toUtf8()) < 0 || !f.commit())
        throw fail(ui("เขียนไฟล์ไม่ได้: %1 (%2)", "Can't write the file: %1 (%2)").arg(path, f.errorString()));
}

} // namespace

QString files::process(const QString &source, const Settings &s, Memory *memory, const Status &status, const Cancelled &cancelled)
{
    if (s.src == s.tgt)
        throw fail(ui("ภาษาต้นทางกับภาษาปลายทางเป็นภาษาเดียวกัน", "The original and the translation are the same language"));
    if (!s.translator().valid())
        throw fail(ui("ยังตั้งตัวแปลไม่ครบ (แท็บตัวแปล)", "The translator isn't set up yet (Translator tab)"));
    Run r{s, status, cancelled};
    QString path = source;
    if (source.startsWith("http://") || source.startsWith("https://")) {
        r.ff = downloads::ffmpeg(status, cancelled);
        path = r.download(source);
    }
    const QFileInfo f(path);
    if (!f.isFile())
        throw fail(ui("ไม่พบไฟล์ ", "File not found: ") + path);
    const bool subs = subtitleTypes().contains(f.suffix().toLower());
    QString stem = f.completeBaseName(), from = ui("ไฟล์ซับ", "subtitle file");
    if (subs && stem.contains(u'.') && !langs::fromTag(stem.section(u'.', -1)).isEmpty())
        stem = stem.section(u'.', 0, -2); // film.zh.srt → film.th.srt
    const QString out = f.dir().filePath(stem + u'.' + s.tgt + ".srt");
    if (subs && QFileInfo(out) == f)
        throw fail(ui("ไฟล์นี้เป็นภาษาปลายทางอยู่แล้ว", "This file is already in the language you translate to"));

    QList<Cue> cues;
    if (subs) {
        cues = r.readSubs(path);
    } else {
        if (r.ff.isEmpty())
            r.ff = downloads::ffmpeg(status, cancelled);
        cues = r.findSubs(path, &from);
        if (cues.isEmpty()) {
            from = ui("ถอดจากเสียง", "from the sound");
            cues = r.transcribe(path);
            if (!cues.isEmpty()) // kept: another try goes straight to translating
                save(f.dir().filePath(f.completeBaseName() + u'.' + s.src + ".srt"), cues);
        }
    }
    if (cues.isEmpty())
        throw fail(ui("ไม่พบคำพูดหรือซับในไฟล์นี้", "No speech or subtitles found in this file"));

    QNetworkAccessManager net;
    QList<Cue> done;
    for (qsizetype i = 0; i < cues.size(); i += kBatch) {
        status(ui("%1 · แปล %2/%3 บรรทัด", "%1 · %2/%3 lines translated").arg(from).arg(i).arg(cues.size()));
        QStringList lines, before;
        for (qsizetype k = std::max<qsizetype>(0, i - 3); k < i; ++k)
            before << cues[k].text;
        for (qsizetype k = i; k < std::min(cues.size(), i + kBatch); ++k)
            lines << cues[k].text;
        // what the library has isn't asked for again (only the very same words: a file has no reading errors to forgive)
        const QString pair = Memory::pair(s.src, s.tgt);
        QStringList t(lines.size()), ask;
        QList<qsizetype> where;
        for (qsizetype k = 0; k < lines.size(); ++k) {
            const auto hit = memory ? memory->find(pair, lines[k], false) : std::nullopt;
            if (hit && s.fits(lines[k], hit->out, hit->human)) {
                t[k] = hit->out;
            } else {
                where << k;
                ask << lines[k];
            }
        }
        r.check();
        if (!ask.isEmpty()) {
            const QStringList got = Translators::batch(s.translator(), s.context(), ask, before, &net, cancelled);
            for (qsizetype k = 0; k < got.size(); ++k) {
                t[where[k]] = got[k];
                if (memory && !langs::echoed(got[k], ask[k], s.src, s.tgt))
                    memory->put(pair, ask[k], got[k], s.translator().label());
            }
        }
        for (qsizetype k = 0; k < t.size(); ++k)
            done.append({cues[i + k].start, cues[i + k].end, s.bilingual ? t[k] + u'\n' + lines[k] : t[k]});
    }
    save(out, done);
    return out;
}
