#include "speech.h"

#include "audio.h"
#include "langs.h"

#include <sherpa-onnx/c-api/c-api.h>

#include <QElapsedTimer>

#include <algorithm>
#include <stdexcept>
#include <thread>

constexpr int kWindow = 512;

Speech::Speech(const QString &lang, bool live, const Status &status, const Cancelled &cancelled)
{
    m_timed = langs::senseVoice(lang);
    const auto files = downloads::speech(m_timed, status, cancelled);
    if (status)
        status(QStringLiteral("กำลังโหลดโมเดลถอดเสียง…"));
    const int cores = std::max(2, int(std::thread::hardware_concurrency()));
    // on Windows sherpa-onnx takes UTF-8 paths too
    const QByteArray model = files.model.toUtf8(), enc = files.encoder.toUtf8(), dec = files.decoder.toUtf8(), tokens = files.tokens.toUtf8(),
                     vad = files.vad.toUtf8(), language = lang == "auto" ? QByteArray("") : lang.toUtf8();
    SherpaOnnxOfflineRecognizerConfig c{};
    c.feat_config.sample_rate = audio::kRate;
    c.feat_config.feature_dim = 80;
    c.decoding_method = "greedy_search";
    c.model_config.tokens = tokens.constData();
    c.model_config.provider = "cpu";
    if (m_timed) {
        c.model_config.sense_voice.model = model.constData();
        c.model_config.sense_voice.language = language.constData();
        c.model_config.sense_voice.use_itn = 1;
        c.model_config.num_threads = std::clamp(cores / 2, 1, 4);
    } else {
        c.model_config.whisper.encoder = enc.constData();
        c.model_config.whisper.decoder = dec.constData();
        c.model_config.whisper.language = language.constData();
        c.model_config.whisper.task = "transcribe";
        c.model_config.whisper.tail_paddings = -1;
        c.model_config.num_threads = std::clamp(cores, 2, 8);
    }
    m_rec = SherpaOnnxCreateOfflineRecognizer(&c);

    SherpaOnnxVadModelConfig v{};
    v.silero_vad.model = vad.constData();
    v.silero_vad.threshold = 0.4f;
    v.silero_vad.min_silence_duration = live ? 0.35f : 0.5f;
    v.silero_vad.min_speech_duration = 0.25f;
    v.silero_vad.max_speech_duration = live ? 7.f : 18.f;
    v.silero_vad.window_size = kWindow;
    v.sample_rate = audio::kRate;
    v.num_threads = 1;
    v.provider = "cpu";
    m_vad = SherpaOnnxCreateVoiceActivityDetector(&v, 60);
    m_cutAfter = live ? 7 * audio::kRate / kWindow : 0;
    if (!m_rec || !m_vad)
        throw std::runtime_error(QStringLiteral("โหลดโมเดลถอดเสียงไม่ได้").toStdString());
}

Speech::~Speech()
{
    if (m_vad)
        SherpaOnnxDestroyVoiceActivityDetector(m_vad);
    if (m_rec)
        SherpaOnnxDestroyOfflineRecognizer(m_rec);
}

QList<Cue> Speech::feed(const float *samples, int n, bool last)
{
    QList<Cue> out;
    if (n > 0)
        m_rest.insert(m_rest.end(), samples, samples + n);
    size_t i = 0;
    for (; i + kWindow <= m_rest.size(); i += kWindow) {
        SherpaOnnxVoiceActivityDetectorAcceptWaveform(m_vad, m_rest.data() + i, kWindow);
        m_talking = SherpaOnnxVoiceActivityDetectorDetected(m_vad) ? m_talking + 1 : 0;
        if (m_cutAfter && m_talking >= m_cutAfter) { // nobody pauses: show what there is, don't keep the viewer waiting
            SherpaOnnxVoiceActivityDetectorFlush(m_vad);
            m_talking = 0;
        }
        drain(out);
    }
    m_rest.erase(m_rest.begin(), m_rest.begin() + qsizetype(i));
    if (last) {
        SherpaOnnxVoiceActivityDetectorFlush(m_vad);
        drain(out);
    }
    return out;
}

void Speech::drain(QList<Cue> &out)
{
    while (!SherpaOnnxVoiceActivityDetectorEmpty(m_vad)) {
        QElapsedTimer clock;
        clock.start();
        const SherpaOnnxSpeechSegment *seg = SherpaOnnxVoiceActivityDetectorFront(m_vad);
        const double start = double(seg->start) / audio::kRate, end = start + double(seg->n) / audio::kRate;
        const SherpaOnnxOfflineStream *s = SherpaOnnxCreateOfflineStream(m_rec);
        if (!m_timed) // the default of 6 cuts off Thai, Chinese and other scripts that take many tokens
            SherpaOnnxOfflineStreamSetOption(s, "max_tokens_per_second", "25");
        SherpaOnnxAcceptWaveformOffline(s, audio::kRate, seg->samples, seg->n);
        SherpaOnnxDecodeOfflineStream(m_rec, s);
        const SherpaOnnxOfflineRecognizerResult *r = SherpaOnnxGetOfflineStreamResult(s);
        QStringList tokens;
        std::vector<float> times;
        if (m_timed && r->timestamps) {
            for (int i = 0; i < r->count; ++i) {
                tokens << QString::fromUtf8(r->tokens_arr[i]);
                times.push_back(r->timestamps[i]);
            }
        } else { // Whisper gives no times, and its tokens can be parts of a letter: the text spread evenly
            // over music it can get stuck saying one thing again and again: once is enough
            static const QRegularExpression stuck(QStringLiteral("(.{2,80}?)\\1{3,}"));
            const QString text = QString::fromUtf8(r->text).replace(stuck, QStringLiteral("\\1"));
            for (qsizetype i = 0; i < text.size(); ++i) {
                tokens << text.mid(i, 1);
                times.push_back(float(double(i) * (end - start) / double(text.size())));
            }
        }
        out += split(tokens, times, start, end);
        SherpaOnnxDestroyOfflineRecognizerResult(r);
        SherpaOnnxDestroyOfflineStream(s);
        SherpaOnnxDestroySpeechSegment(seg);
        SherpaOnnxVoiceActivityDetectorPop(m_vad);
        m_ms = double(clock.nsecsElapsed()) / 1e6;
    }
}

QList<Cue> Speech::split(const QStringList &tokens, const std::vector<float> &times, double start, double end)
{
    static const QString stops = QStringLiteral("。？！?!।؟"), pauses = QStringLiteral("，,、،");
    static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{N}]"));
    QList<Cue> cues;
    QString text;
    double begin = start;
    for (qsizetype i = 0; i < tokens.size(); ++i) {
        text += QString(tokens[i]).replace(u'▁', u' ');
        const bool last = i + 1 == tokens.size();
        const double next = last ? end : start + times[size_t(i) + 1];
        const QString t = tokens[i].trimmed();
        const QChar mark = t.isEmpty() ? QChar() : t.back();
        // "." only ends a sentence before a space: 3.5 and U.S. stay whole
        const bool stop = !mark.isNull() && (stops.contains(mark) || (mark == u'.' && !last && (tokens[i + 1].startsWith(u' ') || tokens[i + 1].startsWith(u'▁'))));
        const bool pause = !mark.isNull() && pauses.contains(mark) && next - begin >= 2.5;
        if (!stop && !pause && !last)
            continue;
        if (text.contains(word))
            cues.append({begin, std::max(next, begin + 0.3), text.trimmed()});
        text.clear();
        begin = next;
    }
    return cues;
}
