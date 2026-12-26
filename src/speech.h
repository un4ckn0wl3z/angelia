#pragma once
// Speech to text on this PC (sherpa-onnx): Silero finds the speech, SenseVoice or Whisper writes it down.

#include "downloads.h"

#include <QList>
#include <QString>

#include <vector>

struct Cue {
    double start = 0, end = 0;
    QString text;
};

struct SherpaOnnxOfflineRecognizer;
struct SherpaOnnxVoiceActivityDetector;

class Speech {
public:
    // blocks while models are fetched and loaded; throws std::runtime_error
    Speech(const QString &lang, bool live, const Status &status, const Cancelled &cancelled = {});
    ~Speech();
    Speech(const Speech &) = delete;
    Speech &operator=(const Speech &) = delete;
    // 16 kHz mono; what was finished by it. last: nothing more is coming
    QList<Cue> feed(const float *samples, int n, bool last = false);
    double lastMs() const { return m_ms; } // the last write-down took

    // one stretch of speech cut into subtitle-sized pieces at its punctuation
    static QList<Cue> split(const QStringList &tokens, const std::vector<float> &times, double start, double end);

private:
    void drain(QList<Cue> &out);
    const SherpaOnnxOfflineRecognizer *m_rec = nullptr;
    const SherpaOnnxVoiceActivityDetector *m_vad = nullptr;
    std::vector<float> m_rest;
    bool m_timed = false;
    int m_cutAfter = 0, m_talking = 0; // in windows of 512 samples
    double m_ms = 0;
};
