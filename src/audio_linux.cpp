// PulseAudio / PipeWire through their own command-line tools.
#include "audio.h"

#include <QProcess>

static QString pactl(const QStringList &args)
{
    QProcess p;
    p.start(QStringLiteral("pactl"), args);
    return p.waitForFinished(3000) ? QString::fromUtf8(p.readAllStandardOutput()) : QString();
}

QList<AudioDevice> audio::devices(QString *why)
{
    QList<AudioDevice> speakers, mics;
    for (const QString &row : pactl({"list", "short", "sources"}).split(u'\n', Qt::SkipEmptyParts)) {
        const QString id = row.section(u'\t', 1, 1);
        if (id.endsWith(".monitor"))
            speakers.append({id, id.chopped(8), false});
        else
            mics.append({id, id, true});
    }
    if (speakers.isEmpty() && mics.isEmpty())
        *why = QStringLiteral("needs PulseAudio or PipeWire (pactl, parec)");
    return speakers + mics;
}

QString audio::record(const QString &id, const std::function<void(const float *, int)> &data, const std::function<bool()> &stop)
{
    QProcess p;
    p.start(QStringLiteral("parec"), {"-d", id.isEmpty() ? QStringLiteral("@DEFAULT_MONITOR@") : id, "--format=float32le", "--channels=1",
                                      QStringLiteral("--rate=%1").arg(kRate), "--latency-msec=50"});
    if (!p.waitForStarted(3000))
        return QStringLiteral("can't start parec: ") + p.errorString();
    QByteArray buf;
    while (!stop()) {
        if (!p.waitForReadyRead(100) && p.state() == QProcess::NotRunning)
            return QStringLiteral("parec: ") + QString::fromUtf8(p.readAllStandardError()).trimmed();
        buf += p.readAllStandardOutput();
        const int n = int(buf.size() / 4);
        if (n > 0) {
            data(reinterpret_cast<const float *>(buf.constData()), n);
            buf.remove(0, n * 4);
        }
    }
    p.kill();
    p.waitForFinished(1000);
    return {};
}
