#include "downloads.h"

#include "config.h"
#include "ui.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

#include <stdexcept>

static QMutex g_mutex; // one download at a time: two users of the same file never race

static std::runtime_error fail(const QString &s) { return std::runtime_error(s.toStdString()); }

QString downloads::path(const QString &name) { return store::dir() + u'/' + name; }

static QString fetch(const Download &d, const QString &what, const Status &status, const Cancelled &cancelled)
{
    const QString dest = downloads::path(d.name);
    QDir().mkpath(QFileInfo(dest).path());
    QFile f(dest + QStringLiteral(".part"));
    if (!f.open(QIODevice::WriteOnly))
        throw fail(ui("เขียนไฟล์ไม่ได้: ", "Can't write the file: ") + f.fileName());
    QNetworkAccessManager net;
    QNetworkRequest q{QUrl(d.url)};
    q.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    q.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Angelia"));
    q.setTransferTimeout(60000);
    QNetworkReply *rep = net.get(q);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QEventLoop loop;
    int shown = -1;
    bool diskFull = false;
    QObject::connect(rep, &QNetworkReply::readyRead, &loop, [&] {
        const QByteArray b = rep->readAll();
        hash.addData(b);
        if (f.write(b) != b.size()) {
            diskFull = true;
            rep->abort();
        }
    });
    QObject::connect(rep, &QNetworkReply::downloadProgress, &loop, [&](qint64 got, qint64 total) {
        const int pct = total > 0 ? int(got * 100 / total) : 0;
        if (pct != shown && status) {
            shown = pct;
            status(ui("ดาวน์โหลด%1 (ครั้งแรกครั้งเดียว) %2%", "Downloading the %1 (first time only) %2%").arg(what).arg(pct));
        }
    });
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (cancelled && cancelled())
            rep->abort();
    });
    poll.start(200);
    QObject::connect(rep, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    const auto err = rep->error();
    const QString why = rep->errorString();
    delete rep;
    f.close();
    if (diskFull)
        throw fail(ui("พื้นที่ดิสก์ไม่พอ", "Not enough disk space"));
    if (cancelled && cancelled())
        throw fail(ui("ยกเลิกแล้ว", "Cancelled"));
    if (err != QNetworkReply::NoError)
        throw fail(ui("ดาวน์โหลด%1ไม่สำเร็จ: %2", "Can't download the %1: %2").arg(what, why));
    if (!d.sha256.isEmpty() && QString::fromLatin1(hash.result().toHex()) != d.sha256) {
        f.remove();
        throw fail(ui("ไฟล์%1ที่โหลดมาไม่ตรงกับต้นฉบับ ลองใหม่อีกครั้ง",
                      "The %1 file downloaded isn't the same as the original. Please try again").arg(what));
    }
    QFile::remove(dest);
    if (!f.rename(dest))
        throw fail(ui("เขียนไฟล์ไม่ได้: ", "Can't write the file: ") + dest);
    return dest;
}

QString downloads::ensure(const Download &d, const QString &what, const Status &status, const Cancelled &cancelled)
{
    QMutexLocker l(&g_mutex);
    const QString p = path(d.name);
    return QFileInfo::exists(p) ? p : fetch(d, what, status, cancelled); // it only gets its name once complete
}

downloads::SpeechModel downloads::speech(bool sense, const Status &status, const Cancelled &c)
{
    const QString what = ui("โมเดลถอดเสียง", "speech model"), hf = QStringLiteral("https://huggingface.co/csukuangfj/");
    SpeechModel m;
    m.vad = ensure({"models/silero_vad.onnx", "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/silero_vad.onnx",
                    "9e2449e1087496d8d4caba907f23e0bd3f78d91fa552479bb9c23ac09cbb1fd6"}, what, status, c);
    if (sense) {
        const QString r = hf + "sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17/resolve/main/";
        m.tokens = ensure({"models/sense-voice/tokens.txt", r + "tokens.txt",
                           "f449eb28dc567533d7fa59be34e2abca8784f771850c78a47fb731a31429a1dc"}, what, status, c);
        m.model = ensure({"models/sense-voice/model.int8.onnx", r + "model.int8.onnx",
                          "c71f0ce00bec95b07744e116345e33d8cbbe08cef896382cf907bf4b51a2cd51"}, what, status, c);
    } else {
        const QString r = hf + "sherpa-onnx-whisper-small/resolve/main/";
        m.tokens = ensure({"models/whisper-small/tokens.txt", r + "small-tokens.txt",
                           "b34b360dbb493e781e479794586d661700670d65564001f23024971d1f2fa126"}, what, status, c);
        m.encoder = ensure({"models/whisper-small/encoder.int8.onnx", r + "small-encoder.int8.onnx",
                            "4cbe7b22fa9026b843b60a68640c747de05bafb1a11b57edc0e66c232d9f33a9"}, what, status, c);
        m.decoder = ensure({"models/whisper-small/decoder.int8.onnx", r + "small-decoder.int8.onnx",
                            "acad50b5c782696e91b55914cc5ab4f756f1532f76e22aa6fc615f39fb69a8ee"}, what, status, c);
    }
    return m;
}

downloads::OcrModel downloads::ocr(const QString &extra, const Status &status, const Cancelled &c)
{
    const QString what = ui("โมเดลอ่านตัวหนังสือ", "text reading model");
    const QString r = QStringLiteral("https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/");
    static const QHash<QString, QString> sha = {
        {"korean", "cd6e2ea50f6943ca7271eb8c56a877a5a90720b7047fe9c41a2e541a25773c9b"},
        {"latin", "b20bd37c168a570f583afbc8cd7925603890efbcdc000a59e22c269d160b5f5a"},
        {"eslav", "08705d6721849b1347d26187f15a5e362c431963a2a62bfff4feac578c489aab"},
        {"th", "de541dd83161c241ff426f7ecfd602a0ba77d686cf3ab9a6c255ea82fd08006e"},
        {"arabic", "c1192e632d0baa9146ae5b756a0e635e3dc63c1733737ebfd1629e87144e9295"},
        {"devanagari", "d6f0a906580e3fa6b324a318718f1f31f268b6ea8ef985f91c2012a37f52c91e"},
    };
    OcrModel m;
    m.det = ensure({"models/ocr/PP-OCRv6_det_small.onnx", r + "PP-OCRv6/det/PP-OCRv6_det_small.onnx",
                    "090f04abcd9d9a7498bc4ebf677e4cb9bdce1fe4197ddb7e529f1ef44e1ff94f"}, what, status, c);
    if (extra.isEmpty()) {
        m.rec = ensure({"models/ocr/PP-OCRv6_rec_small.onnx", r + "PP-OCRv6/rec/PP-OCRv6_rec_small.onnx",
                        "6f327246b50388f3c176ae304bd95767ea6dc0c9ae92153ef8cbe210b3c14884"}, what, status, c);
    } else {
        const QString f = extra + "_PP-OCRv5_rec_mobile.onnx";
        m.rec = ensure({"models/ocr/" + f, r + "PP-OCRv5/rec/" + f, sha.value(extra)}, what, status, c);
    }
    return m;
}

QString downloads::ffmpeg(const Status &status, const Cancelled &c)
{
#ifdef _WIN32
    QMutexLocker l(&g_mutex);
    const QString exe = path(QStringLiteral("tools/ffmpeg.exe"));
    if (QFileInfo::exists(exe))
        return exe;
    // a small ffmpeg.exe, packed (a zip) by the imageio project
    const QString zip = fetch({"tools/ffmpeg.zip",
                               "https://files.pythonhosted.org/packages/d9/07/73b19acba7237928a8199c5526d9370b842bf51db457c4cbe835d7d2b9cd/"
                               "imageio_ffmpeg-0.8.2-py3-none-win_amd64.whl",
                               "c5d528e1daa9c17c71d7a600c31e1a0983ca739a20dd014159b2b7431b0b1ea7"}, QStringLiteral(" ffmpeg"), status, c);
    const QString tmp = path(QStringLiteral("tools/unpack"));
    QDir(tmp).removeRecursively();
    QDir().mkpath(tmp);
    // Windows' own tar (Windows 10 1803 and newer) reads zips
    const QString tar = qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows")) + QStringLiteral("/System32/tar.exe");
    QProcess p;
    p.start(tar, {"-xf", QDir::toNativeSeparators(zip), "-C", QDir::toNativeSeparators(tmp)});
    p.waitForFinished(120000);
    const QDir bin(tmp + QStringLiteral("/imageio_ffmpeg/binaries"));
    const QStringList found = bin.entryList({"ffmpeg*.exe"}, QDir::Files);
    const bool ok = !found.isEmpty() && QFile::rename(bin.filePath(found.first()), exe);
    QDir(tmp).removeRecursively();
    QFile::remove(zip);
    if (!ok)
        throw fail(ui("แตกไฟล์ ffmpeg ไม่ได้: ", "Can't unpack ffmpeg: ") + QString::fromLocal8Bit(p.readAllStandardError()));
    return exe;
#else
    Q_UNUSED(status);
    Q_UNUSED(c);
    const QString exe = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (exe.isEmpty())
        throw fail(ui("ต้องติดตั้ง ffmpeg ก่อน", "ffmpeg must be installed first"));
    return exe;
#endif
}

QString downloads::ytDlp(const Status &status, const Cancelled &c)
{
#ifdef _WIN32
    const QString name = QStringLiteral("tools/yt-dlp.exe"), file = QStringLiteral("yt-dlp.exe");
#else
    const QString name = QStringLiteral("tools/yt-dlp"), file = QStringLiteral("yt-dlp_linux");
#endif
    QMutexLocker l(&g_mutex);
    const QFileInfo have(path(name));
    // sites change often: a copy older than two weeks is fetched again (kept if that fails)
    if (have.exists() && have.lastModified().daysTo(QDateTime::currentDateTime()) < 14)
        return have.filePath();
    try {
        const QString p = fetch({name, "https://github.com/yt-dlp/yt-dlp/releases/latest/download/" + file, {}}, QStringLiteral(" yt-dlp"), status, c);
        QFile::setPermissions(p, QFile::permissions(p) | QFile::ExeOwner);
        return p;
    } catch (const std::runtime_error &) {
        if (have.exists() && !(c && c()))
            return have.filePath();
        throw;
    }
}
