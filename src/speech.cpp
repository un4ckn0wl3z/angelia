#include "speech.h"

#include "audio.h"
#include "langs.h"
#include "ui.h"

#include <sherpa-onnx/c-api/c-api.h>

#include <QElapsedTimer>

#include <algorithm>
#include <stdexcept>
#include <thread>

constexpr int kWindow = 512;
// while watching, in samples
constexpr size_t kBefore = audio::kRate / 2;         // kept from before speech is noticed
constexpr size_t kFirst = kBefore + audio::kRate / 2; // the first read
constexpr size_t kEvery = audio::kRate / 2;          // then about this often
constexpr size_t kSettle = audio::kRate * 5;         // finished sentences can go from here on
constexpr size_t kLong = audio::kRate * 7;           // nobody pauses: cut

Speech::Speech(const QString &lang, bool live, const Status &status, const Cancelled &cancelled)
{
    m_timed = langs::senseVoice(lang);
    const auto files = downloads::speech(m_timed, status, cancelled);
    if (status)
        status(ui("กำลังโหลดโมเดลถอดเสียง…", "Loading the speech model…"));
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
    v.silero_vad.max_speech_duration = live ? 30.f : 18.f;
    v.silero_vad.window_size = kWindow;
    v.sample_rate = audio::kRate;
    v.num_threads = 1;
    v.provider = "cpu";
    m_vad = SherpaOnnxCreateVoiceActivityDetector(&v, 60);
    if (!m_rec || !m_vad)
        throw std::runtime_error(ui("โหลดโมเดลถอดเสียงไม่ได้", "Can't load the speech model").toStdString());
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
        drain(out);
    }
    m_rest.erase(m_rest.begin(), m_rest.begin() + qsizetype(i));
    if (last) {
        SherpaOnnxVoiceActivityDetectorFlush(m_vad);
        drain(out);
    }
    return out;
}

QString Speech::Text::all() const { return tokens.join(QString()).replace(u'▁', u' ').trimmed(); }

Speech::Text Speech::read(const float *samples, int n) const
{
    QElapsedTimer clock;
    clock.start();
    const SherpaOnnxOfflineStream *s = SherpaOnnxCreateOfflineStream(m_rec);
    if (!m_timed) // the default of 6 cuts off Thai, Chinese and other scripts that take many tokens
        SherpaOnnxOfflineStreamSetOption(s, "max_tokens_per_second", "25");
    SherpaOnnxAcceptWaveformOffline(s, audio::kRate, samples, n);
    SherpaOnnxDecodeOfflineStream(m_rec, s);
    const SherpaOnnxOfflineRecognizerResult *r = SherpaOnnxGetOfflineStreamResult(s);
    Text t;
    if (m_timed && r->timestamps) {
        for (int i = 0; i < r->count; ++i) {
            t.tokens << QString::fromUtf8(r->tokens_arr[i]);
            t.times.push_back(r->timestamps[i]);
        }
    } else { // Whisper gives no times, and its tokens can be parts of a letter: the text spread evenly
        // over music it can get stuck saying one thing again and again: once is enough
        static const QRegularExpression stuck(QStringLiteral("(.{2,80}?)\\1{3,}"));
        const QString text = QString::fromUtf8(r->text).replace(stuck, QStringLiteral("\\1"));
        for (qsizetype i = 0; i < text.size(); ++i) {
            t.tokens << text.mid(i, 1);
            t.times.push_back(float(double(i) * n / audio::kRate / double(text.size())));
        }
    }
    SherpaOnnxDestroyOfflineRecognizerResult(r);
    SherpaOnnxDestroyOfflineStream(s);
    t.ms = double(clock.nsecsElapsed()) / 1e6;
    return t;
}

void Speech::drain(QList<Cue> &out)
{
    while (!SherpaOnnxVoiceActivityDetectorEmpty(m_vad)) {
        const SherpaOnnxSpeechSegment *seg = SherpaOnnxVoiceActivityDetectorFront(m_vad);
        const double start = double(seg->start) / audio::kRate, end = start + double(seg->n) / audio::kRate;
        const Text t = read(seg->samples, seg->n);
        out += split(t.tokens, t.times, start, end);
        SherpaOnnxDestroySpeechSegment(seg);
        SherpaOnnxVoiceActivityDetectorPop(m_vad);
    }
}

QList<Heard> Speech::listen(const float *samples, int n)
{
    QList<Heard> out;
    m_rest.insert(m_rest.end(), samples, samples + n);
    size_t i = 0;
    for (; i + kWindow <= m_rest.size(); i += kWindow) {
        SherpaOnnxVoiceActivityDetectorAcceptWaveform(m_vad, m_rest.data() + i, kWindow);
        while (!SherpaOnnxVoiceActivityDetectorEmpty(m_vad)) // only asked whether someone talks; the sound is kept here
            SherpaOnnxVoiceActivityDetectorPop(m_vad);
        m_now.insert(m_now.end(), m_rest.begin() + qsizetype(i), m_rest.begin() + qsizetype(i + kWindow));
        const bool talking = SherpaOnnxVoiceActivityDetectorDetected(m_vad);
        if (m_talking && !talking) {
            readNow(out, true);
        } else if (!talking && m_now.size() > kBefore) {
            m_now.erase(m_now.begin(), m_now.end() - qsizetype(kBefore));
        } else if (talking && m_now.size() >= kLong + 2 * audio::kRate) { // a backlog in one go
            readNow(out, false);
        }
        m_talking = talking;
    }
    m_rest.erase(m_rest.begin(), m_rest.begin() + qsizetype(i));
    // a slow PC (or Whisper) reads less often: never more than about a third of the time
    const size_t every = std::max(kEvery, size_t(m_lastMs * 3 * audio::kRate / 1000));
    if (m_talking && m_now.size() >= kFirst && m_now.size() >= m_readAt + every)
        readNow(out, false);
    return out;
}

void Speech::readNow(QList<Heard> &out, bool ended)
{
    static const QString stops = QStringLiteral("。？！?!।؟"), pauses = QStringLiteral("，,、،");
    static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{N}]"));
    const Text t = read(m_now.data(), int(m_now.size()));
    m_lastMs = t.ms;
    m_readAt = m_now.size();
    const bool tooLong = m_now.size() >= kLong;
    qsizetype cut = 0; // tokens that are finished
    if (!ended && m_timed) { // sentences with more said after them don't wait for the rest
        qsizetype stop = 0, pause = 0;
        for (qsizetype i = 0; i + 4 < t.tokens.size(); ++i) {
            const QString k = t.tokens[i].trimmed();
            if (k.isEmpty())
                continue;
            if (stops.contains(k.back()) || (k.back() == u'.' && t.tokens[i + 1].startsWith(u'▁')))
                stop = i + 1;
            else if (pauses.contains(k.back()))
                pause = i + 1;
        }
        const QString front = t.tokens.mid(0, stop).join(QString());
        // seen twice the same — but not too soon: what's around a word helps to hear it right
        if (stop > 0 && (tooLong || (front == m_agreed && m_now.size() >= kSettle)))
            cut = stop;
        else if (tooLong)
            cut = pause;
        m_agreed = cut ? QString() : front;
    }
    auto say = [&](const QString &text, bool final) {
        if (final || text.contains(word))
            out.append({text.contains(word) ? text : QString(), final, t.ms});
    };
    if (ended || (tooLong && cut == 0)) {
        say(t.all(), true);
        m_now.clear();
        m_readAt = 0;
        m_agreed.clear();
        return;
    }
    if (cut == 0) {
        say(t.all(), false);
        return;
    }
    Text done{t.tokens.mid(0, cut), {}, 0}, rest{t.tokens.mid(cut), {}, 0};
    say(done.all(), true);
    say(rest.all(), false);
    const size_t gone = std::min(m_now.size(), size_t(std::max(0.f, t.times[size_t(cut)] - 0.1f) * audio::kRate));
    m_now.erase(m_now.begin(), m_now.begin() + qsizetype(gone));
    m_readAt = m_now.size();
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
