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

// while watching: what's being said, read again and again until it's finished
struct Heard {
    QString text;
    bool final = false; // false: still talking, the text may change
    double ms = 0;      // the write-down took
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
    // the same while watching: no waiting for a pause
    QList<Heard> listen(const float *samples, int n);

    // one stretch of speech cut into subtitle-sized pieces at its punctuation
    static QList<Cue> split(const QStringList &tokens, const std::vector<float> &times, double start, double end);

private:
    struct Text {
        QStringList tokens;
        std::vector<float> times; // seconds from the start of the samples
        double ms = 0;
        QString all() const;
    };
    Text read(const float *samples, int n) const;
    void drain(QList<Cue> &out);
    void readNow(QList<Heard> &out, bool ended);
    const SherpaOnnxOfflineRecognizer *m_rec = nullptr;
    const SherpaOnnxVoiceActivityDetector *m_vad = nullptr;
    std::vector<float> m_rest;
    bool m_timed = false;
    // while watching
    std::vector<float> m_now; // what's being said (when nobody talks: the last moment, a word's start is in it)
    bool m_talking = false;
    size_t m_readAt = 0;      // samples there were at the last read
    double m_lastMs = 0;
    QString m_agreed;         // the finished sentences the last read saw at the front
};
