#include "live.h"

#include "audio.h"
#include "langs.h"
#include "ocr.h"
#include "speech.h"
#include "ui.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QThread>

#include <condition_variable>
#include <mutex>

constexpr int kStableMs = 60;    // the picture unchanged this long: read it
constexpr int kMaxWaitMs = 150;  // video moving behind the text: read anyway this often
constexpr int kDraftMs = 700;    // drafts of what's being said: at most this often
constexpr int kSlowMs = 3000;    // a line taking longer than this deserves advice

Live::Live(QNetworkAccessManager *net, Memory *memory, QObject *parent) : QObject(parent), m_net(net), m_memory(memory)
{
    m_clock.start();
    m_tick.setInterval(15);
    connect(&m_tick, &QTimer::timeout, this, &Live::tick);
    m_hide.setSingleShot(true);
    connect(&m_hide, &QTimer::timeout, this, &Live::hideText);
}

Live::~Live()
{
    stop();
    for (QThread *t : std::as_const(m_threads)) {
        t->wait();
        delete t;
    }
}

void Live::setSettings(const Settings &s)
{
    if (s.src != m_set.src || s.tgt != m_set.tgt || s.topic != m_set.topic || s.words != m_set.words || s.provider != m_set.provider ||
        s.translator().model != m_set.translator().model) {
        m_known.clear();
        m_turns.clear();
        m_speedChecked = false;
    }
    m_set = s;
}

void Live::run(std::function<void()> work)
{
    QThread *t = QThread::create(std::move(work));
    m_threads.append(t);
    connect(t, &QThread::finished, this, [this, t] {
        if (m_threads.removeOne(t))
            t->deleteLater();
    });
    t->start();
}

void Live::begin(Mode m)
{
    stop();
    m_mode = m;
    m_stop = std::make_shared<std::atomic<bool>>(false);
    m_curKey.clear();
    m_waitKey.clear();
    m_pending.clear();
    m_line = {};
    m_draftSrc.clear();
    m_draftOut.clear();
    m_draftShown.clear();
    m_last.clear();
    m_endMs = -1;
    m_draftAt = 0;
    m_empty = 0;
    TranslateRequest r{m_set.context(), m_turns, {}};
    Translators::warm(m_set.translator(), r, m_net); // the model loads while the rest does
}

void Live::startAudio()
{
    begin(Audio);
    struct Queue {
        std::mutex m;
        std::condition_variable cv;
        std::vector<float> samples;
        bool ready = false; // the models are loaded
    };
    auto q = std::make_shared<Queue>();
    auto stop = m_stop;
    // back to this thread, unless this run is over by then
    auto post = [this, stop](std::function<void()> f) {
        QMetaObject::invokeMethod(this, [stop, f = std::move(f)] { if (!*stop) f(); }, Qt::QueuedConnection);
    };
    auto fail = [this, post](const QString &why) {
        post([this, why] {
            this->stop();
            emit failed(why);
        });
    };
    run([q, stop, fail, device = m_set.audioDevice] {
        const QString why = audio::record(
            device,
            [&](const float *s, int n) {
                std::lock_guard l(q->m);
                if (!q->ready)
                    return; // stale by the time it could be read
                q->samples.insert(q->samples.end(), s, s + n);
                q->cv.notify_one();
            },
            [&] { return stop->load(); });
        if (!why.isEmpty())
            fail(ui("ฟังเสียงไม่ได้: ", "Can't hear the sound: ") + why);
    });
    run([this, q, stop, post, fail, lang = m_set.src] {
        try {
            Speech speech(lang, true, [&](const QString &s) { post([this, s] { emit status(s); }); }, [&] { return stop->load(); });
            {
                std::lock_guard l(q->m);
                q->ready = true;
            }
            post([this] { emit status(ui("กำลังฟัง…", "Listening…")); });
            std::vector<float> now;
            while (!*stop) {
                {
                    std::unique_lock l(q->m);
                    q->cv.wait_for(l, std::chrono::milliseconds(200), [&] { return !q->samples.empty(); });
                    now.clear();
                    now.swap(q->samples);
                }
                for (const Heard &h : speech.listen(now.data(), int(now.size())))
                    post([this, h] { onHeard(h.text, h.ms, h.final); });
            }
        } catch (const std::exception &e) {
            fail(QString::fromUtf8(e.what()));
        }
    });
}

bool Live::startScreen(FrameSource *source, QString *why)
{
    begin(Screen);
    m_source = source;
    m_sig.clear();
    m_dirty = false;
    m_seqStable.clear();
    m_ocr = new Ocr(m_set.src, this);
    connect(m_ocr, &Ocr::done, this, [this](const QString &text, qint64 seq, double ms) { onRead(text, m_seqStable.take(seq), ms); });
    connect(m_ocr, &Ocr::status, this, &Live::status);
    connect(m_ocr, &Ocr::ready, this, [this] { emit status(ui("กำลังอ่านซับบนจอ…", "Reading the subtitles on screen…")); });
    connect(m_ocr, &Ocr::failed, this, [this](const QString &e) {
        stop();
        emit failed(ui("อ่านจอไม่ได้: ", "Can't read the screen: ") + e);
    });
    connect(source, &FrameSource::grabbed, this, [this](const QImage &i) { onGrab(i); });
    connect(source, &FrameSource::failed, this, [this](const QString &e) {
        stop();
        emit failed(ui("จับภาพจอไม่ได้: ", "Can't capture the screen: ") + e);
    });
    source->setAreas({m_set.area});
    if (!source->start(why)) {
        stop();
        return false;
    }
    m_tick.start();
    return true;
}

void Live::stop()
{
    if (m_stop)
        *m_stop = true;
    m_mode = Off;
    m_tick.stop();
    m_hide.stop();
    if (m_source) {
        m_source->disconnect(this);
        m_source->stop();
        m_source = nullptr;
    }
    if (m_ocr) {
        m_ocr->disconnect(this);
        m_ocr->deleteLater(); // may be called from its own signal
        m_ocr = nullptr;
    }
    if (m_job)
        m_job->cancel();
    m_job = nullptr;
    if (m_draft)
        m_draft->cancel();
    m_draft = nullptr;
    emit hideText();
}

// the picture as a small grey grid: enough to see that it changed
static QVector<uchar> signature(const QImage &img)
{
    const QImage s = img.scaled(96, 24, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    QVector<uchar> v;
    v.reserve(96 * 24);
    for (int y = 0; y < s.height(); ++y)
        for (int x = 0; x < s.width(); ++x)
            v.append(s.constScanLine(y)[x]);
    return v;
}

void Live::onGrab(const QImage &img)
{
    const QVector<uchar> sig = signature(img);
    bool changed = sig.size() != m_sig.size();
    for (qsizetype i = 0; !changed && i < sig.size(); ++i)
        changed = std::abs(int(sig[i]) - int(m_sig[i])) > 10;
    if (!changed)
        return;
    m_sig = sig;
    m_img = img;
    m_dirty = true;
    m_lastChange = m_clock.elapsed();
}

void Live::tick()
{
    if (!m_ocr || !m_dirty || m_ocr->busy())
        return;
    const qint64 now = m_clock.elapsed();
    const bool stable = now - m_lastChange >= kStableMs;
    if (!stable && now - m_lastAsk < kMaxWaitMs)
        return;
    m_lastAsk = now;
    // read while moving: once more when it has settled, even if nothing changes after this
    m_dirty = !stable;
    m_seqStable.insert(++m_seq, stable);
    m_ocr->request(m_img, m_seq);
}

void Live::onRead(const QString &text, bool stable, double ms)
{
    if (m_mode != Screen)
        return;
    emit heard(text, ms);
    const QString k = key(text);
    if (k.isEmpty()) {
        m_waitKey.clear();
        if ((stable || ++m_empty >= 2) && !m_curKey.isEmpty()) { // the original is gone: so is the translation
            m_curKey.clear();
            m_hide.start(400);
        }
        return;
    }
    m_empty = 0;
    if (alike(k, m_curKey) > 0.85) { // the same line, maybe read a little differently
        m_hide.stop();
        return;
    }
    if (!stable && alike(k, m_waitKey) <= 0.85) { // read once over a moving picture: a second read must agree
        m_waitKey = k;
        return;
    }
    m_waitKey.clear();
    m_curKey = k;
    m_hide.stop();
    const QString line = QString(text).replace(u'\n', u' ');
    newLine(line, ms);
}

void Live::onHeard(const QString &text, double ms, bool final)
{
    if (m_mode != Audio)
        return;
    emit heard(text, ms);
    if (!final) {
        if (m_set.drafts && !m_job && !m_draft && m_clock.elapsed() - m_draftAt >= kDraftMs && key(text) != key(m_draftSrc))
            draft(text);
        return;
    }
    if (text.isEmpty()) { // it wasn't words after all
        if (m_draft)
            m_draft->cancel();
        m_draft = nullptr;
        m_draftSrc.clear();
        m_draftOut.clear();
        m_draftShown.clear();
        if (!m_job)
            m_hide.start(1500);
        return;
    }
    if (!m_job && m_endMs < 0 && !m_draftSrc.isEmpty() && key(text) == key(m_draftSrc)) { // translated already, or nearly
        if (m_draft) {
            m_endMs = ms;
            return;
        }
        m_line = {m_nextId++, text, {}, {}, ms};
        m_line.firstMs = m_line.doneMs = 0;
        finish(m_draftOut, {});
        return;
    }
    if (m_job || m_endMs >= 0) { // speech isn't thrown away: said together with what comes next
        m_pending += (m_pending.isEmpty() ? QString() : QStringLiteral(" ")) + text;
        m_pendingMs = ms;
        return;
    }
    newLine(text, ms);
}

// the start of a line, before it's all said. Shown, never remembered
void Live::draft(const QString &src)
{
    if (m_set.src == m_set.tgt)
        return;
    m_draftAt = m_clock.elapsed();
    m_draftSrc = src;
    m_draftOut.clear();
    if (const auto hit = known(src)) { // in the library: shown for free; at the end it's found there again
        m_draftSrc.clear();
        m_draftShown = hit->out;
        m_hide.stop();
        emit showText(withLast(hit->out), src, false);
        return;
    }
    TranslateRequest r{m_set.context(), m_turns, src};
    TranslateJob *job = Translators::start(m_set.translator(), r, m_net, this);
    m_draft = job;
    auto show = [this](const QString &t) {
        m_draftShown = t;
        m_hide.stop();
        emit showText(withLast(t), m_draftSrc, false);
    };
    connect(job, &TranslateJob::partial, this, [this, job, show](const QString &t) {
        if (job == m_draft && t.size() > m_draftShown.size()) // the new words come after the old ones: no going back
            show(t);
    });
    connect(job, &TranslateJob::done, this, [this, job, show](const QString &t, const QString &err) {
        job->deleteLater();
        if (job != m_draft)
            return;
        m_draft = nullptr;
        if (m_endMs >= 0) { // all said meanwhile: this is the line
            m_line = {m_nextId++, m_draftSrc, {}, {}, std::exchange(m_endMs, -1)};
            m_line.firstMs = job->firstMs();
            m_line.doneMs = double(QDateTime::currentMSecsSinceEpoch() - job->m_started);
            finish(t, err);
            return;
        }
        if (!err.isEmpty() || t.isEmpty()) {
            m_draftSrc.clear(); // the whole line will tell what's wrong
            return;
        }
        m_draftOut = t;
        show(t);
    });
}

// sound: the line before stays above the new one until there was time to read it
QString Live::withLast(const QString &out) const
{
    return m_mode == Audio && !m_last.isEmpty() && m_clock.elapsed() < m_lastUntil ? m_last + QChar(QChar::LineSeparator) + out : out;
}

void Live::newLine(const QString &src, double ms, bool again)
{
    if (m_job)
        m_job->cancel();
    m_job = nullptr;
    if (m_draft)
        m_draft->cancel();
    m_draft = nullptr;
    m_hide.stop();
    m_line = {m_nextId++, src, {}, {}, ms};
    if (m_set.src == m_set.tgt) {
        finish(src, {});
        return;
    }
    if (const auto hit = again ? std::nullopt : known(src)) {
        m_line.cached = true;
        m_line.by = hit->human ? ui("คลัง (คนแก้)", "library (corrected)") : hit->near ? ui("คลัง (ใกล้เคียง)", "library (nearly the same)") : ui("คลัง", "library");
        finish(hit->out, {});
        return;
    }
    emit lineChanged(m_line);
    TranslateRequest r{m_set.context(), m_turns, src};
    TranslateJob *job = Translators::start(m_set.translator(), r, m_net, this);
    m_job = job;
    connect(job, &TranslateJob::partial, this, [this, job](const QString &t) {
        if (job == m_job && t.size() > m_draftShown.size())
            emit showText(withLast(t), m_line.src, false);
    });
    connect(job, &TranslateJob::done, this, [this, job](const QString &t, const QString &err) {
        job->deleteLater();
        if (job != m_job)
            return;
        m_job = nullptr;
        m_line.firstMs = job->firstMs();
        m_line.doneMs = double(QDateTime::currentMSecsSinceEpoch() - job->m_started);
        finish(t, err);
    });
}

void Live::finish(const QString &text, const QString &error)
{
    m_line.final = true;
    m_line.out = text;
    m_line.error = error.isEmpty() && text.isEmpty() ? ui("ตัวแปลไม่ตอบอะไรกลับมา", "The translator gave no answer") : error;
    if (m_line.error.isEmpty()) {
        if (!m_line.cached && m_set.src != m_set.tgt) {
            m_line.by = m_set.translator().label();
            m_known.insert(key(m_line.src), text);
            if (m_set.library && !langs::echoed(text, m_line.src, m_set.src, m_set.tgt))
                m_memory->put(Memory::pair(m_set.src, m_set.tgt), m_line.src, text, m_line.by);
        }
        m_turns.append({m_line.src, text});
        const int keep = std::max(1, m_set.historyLines);
        if (m_turns.size() > 2 * keep)
            m_turns.remove(0, m_turns.size() - keep);
        emit showText(withLast(text), m_line.src, true);
        m_last = text;
        m_lastUntil = m_clock.elapsed() + std::clamp(int(text.size()) * 60, 1500, 4500);
        if (!m_line.cached && !m_speedChecked && m_line.src != text)
            checkSpeed();
    } else {
        emit showText(QStringLiteral("⚠ ") + m_line.error, m_line.src, true);
        emit status(ui("⚠ แปลไม่ได้: ", "⚠ Can't translate: ") + m_line.error);
    }
    m_draftSrc.clear();
    m_draftOut.clear();
    m_draftShown.clear();
    emit lineChanged(m_line);
    if (m_mode != Audio)
        return;
    m_hide.start(std::clamp(int(text.size()) * 90, 4000, 9000)); // speech leaves no "gone" to see: time enough to read
    if (!m_pending.isEmpty()) {
        const QString next = std::exchange(m_pending, {});
        newLine(next, m_pendingMs);
    }
}

std::optional<Memory::Hit> Live::known(const QString &src)
{
    if (m_set.library) {
        const auto hit = m_memory->find(Memory::pair(m_set.src, m_set.tgt), src);
        return hit && m_set.fits(src, hit->out, hit->human) ? hit : std::nullopt;
    }
    const QString had = m_known.value(key(src)); // without the library: only since Angelia opened
    return had.isEmpty() ? std::nullopt : std::optional(Memory::Hit{had, {}, false, false});
}

void Live::corrected(const QString &src, const QString &out)
{
    m_known.insert(key(src), out);
    for (Turn &t : m_turns)
        if (t.src == src)
            t.out = out;
}

void Live::checkSpeed()
{
    m_speedChecked = true;
    const double took = m_line.doneMs;
    const auto stop = m_stop;
    Translators::onGpu(m_set.translator(), m_net, this, [this, took, stop](double part) {
        if (!stop || *stop)
            return;
        if (part >= 0 && part < 0.95)
            emit status(ui("⚠ โมเดลอยู่บนการ์ดจอแค่ %1% (ที่เหลือใช้ CPU) จึงแปลช้า: เลือกรุ่นเล็กลงหรือใช้ Ollama Cloud",
                           "⚠ Only %1% of the model is on the graphics card (the rest runs on the CPU), so it's slow: choose a smaller one or use Ollama Cloud").arg(int(part * 100)));
        else if (took > kSlowMs)
            emit status(ui("⚠ แปลบรรทัดละ %1 วินาที: ลองรุ่นเล็กลงหรือ Ollama Cloud",
                           "⚠ %1 seconds a line: try a smaller model or Ollama Cloud").arg(took / 1000, 0, 'f', 1));
    });
}

void Live::retranslate()
{
    if (m_mode != Off && !m_line.src.isEmpty()) {
        const QString src = m_line.src;
        if (!m_turns.isEmpty() && m_turns.last().src == src)
            m_turns.removeLast();
        newLine(src, m_line.readMs, true);
    }
}
