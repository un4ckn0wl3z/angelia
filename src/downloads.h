#pragma once
// Models and tools fetched on first use into Angelia's folder. Everything here blocks: call it off the UI thread.

#include <QString>
#include <QStringList>

#include <functional>

using Status = std::function<void(const QString &)>;
using Cancelled = std::function<bool()>;

struct Download {
    QString name, url, sha256; // name: the path under Angelia's folder; sha256 empty: not checked (always the newest)
};

namespace downloads {
QString path(const QString &name);
// throws std::runtime_error with words for the user
QString ensure(const Download &d, const QString &what, const Status &status, const Cancelled &cancelled = {});

struct SpeechModel {
    QString vad, model, encoder, decoder, tokens; // model: SenseVoice; encoder + decoder: Whisper
};
SpeechModel speech(bool senseVoice, const Status &status, const Cancelled &cancelled = {});

struct OcrModel {
    QString det, rec;
};
OcrModel ocr(const QString &extra, const Status &status, const Cancelled &cancelled = {});

QString ffmpeg(const Status &status, const Cancelled &cancelled = {});
QString ytDlp(const Status &status, const Cancelled &cancelled = {});
} // namespace downloads
