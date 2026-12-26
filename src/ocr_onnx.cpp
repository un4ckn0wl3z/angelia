// PP-OCR with onnxruntime: one model finds the lines of text, another reads each line. Subtitles are
// level, so a line is an upright box.
#include "ocr.h"

#include "downloads.h"
#include "langs.h"

#include <onnxruntime_cxx_api.h>

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <optional>
#include <thread>
#include <vector>

struct OcrImpl {
    Ort::Env env{ORT_LOGGING_LEVEL_ERROR, "ocr"};
    std::optional<Ort::Session> det, rec;
    std::string detIn, detOut, recIn, recOut;
    QStringList chars; // class 1…n (0: blank)
    QRegularExpression script;
    bool arabic = false, spaced = true;
};

static std::optional<Ort::Session> open(Ort::Env &env, const QString &path)
{
    Ort::SessionOptions o;
    // half the cores at most: the video and a model on the processor need the rest
    o.SetIntraOpNumThreads(std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 4));
    o.AddConfigEntry("session.intra_op.allow_spinning", "0");
    o.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
#ifdef _WIN32
    return Ort::Session(env, path.toStdWString().c_str(), o);
#else
    return Ort::Session(env, path.toUtf8().constData(), o);
#endif
}

OcrImpl *ocrCreate(const QString &lang, const std::function<void(const QString &)> &status, QString *why)
{
    try {
        const Lang *l = langs::find(lang);
        const auto m = downloads::ocr(l ? l->ocr : QString(), status);
        auto impl = std::make_unique<OcrImpl>();
        impl->det = open(impl->env, m.det);
        impl->rec = open(impl->env, m.rec);
        Ort::AllocatorWithDefaultOptions a;
        impl->detIn = impl->det->GetInputNameAllocated(0, a).get();
        impl->detOut = impl->det->GetOutputNameAllocated(0, a).get();
        impl->recIn = impl->rec->GetInputNameAllocated(0, a).get();
        impl->recOut = impl->rec->GetOutputNameAllocated(0, a).get();
        const auto list = impl->rec->GetModelMetadata().LookupCustomMetadataMapAllocated("character", a);
        if (!list)
            throw std::runtime_error("the reading model has no character list");
        impl->chars = QString::fromUtf8(list.get()).split(u'\n');
        if (impl->chars.last().isEmpty()) // the list may end with a line break: the space comes right after it
            impl->chars.removeLast();
        impl->script = langs::script(lang);
        impl->arabic = lang == "ar";
        impl->spaced = !(lang == "zh" || lang == "yue" || lang == "ja");
        return impl.release();
    } catch (const std::exception &e) {
        *why = QString::fromUtf8(e.what());
        return nullptr;
    }
}

// the picture as the models want it: planes B, G, R, −1…1
static void fill(std::vector<float> &t, const QImage &img, int planeW, int planeH)
{
    t.assign(size_t(3) * planeW * planeH, 0.f);
    for (int y = 0; y < img.height(); ++y) {
        const auto *p = reinterpret_cast<const QRgb *>(img.constScanLine(y));
        float *b = t.data() + size_t(y) * planeW, *g = b + size_t(planeW) * planeH, *r = g + size_t(planeW) * planeH;
        for (int x = 0; x < img.width(); ++x) {
            b[x] = float(qBlue(p[x])) / 127.5f - 1.f;
            g[x] = float(qGreen(p[x])) / 127.5f - 1.f;
            r[x] = float(qRed(p[x])) / 127.5f - 1.f;
        }
    }
}

static Ort::Value run(Ort::Session &s, const std::string &in, const std::string &out, std::vector<float> &t, int w, int h)
{
    static const auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const int64_t shape[] = {1, 3, h, w};
    Ort::Value v = Ort::Value::CreateTensor<float>(mem, t.data(), t.size(), shape, 4);
    const char *i = in.c_str(), *o = out.c_str();
    return std::move(s.Run(Ort::RunOptions{nullptr}, &i, &v, 1, &o, 1).front());
}

static QImage scaled(const QImage &i, int w, int h)
{
    return i.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
}

// lean: how far the lines lean, in degrees
static QList<QRect> findLines(OcrImpl *o, const QImage &img, double longest = 960, double *lean = nullptr)
{
    const double k = std::min(1.0, longest / std::max(img.width(), img.height()));
    const int w = std::max(32, int(std::lround(img.width() * k / 32)) * 32), h = std::max(32, int(std::lround(img.height() * k / 32)) * 32);
    std::vector<float> t;
    fill(t, scaled(img, w, h), w, h);
    const Ort::Value v = run(*o->det, o->detIn, o->detOut, t, w, h);
    const auto shape = v.GetTensorTypeAndShapeInfo().GetShape();
    const int ph = int(shape[2]), pw = int(shape[3]);
    const float *p = v.GetTensorData<float>();

    // connected patches of "text here"
    QList<QRect> boxes;
    std::vector<double> leans;
    std::vector<char> seen(size_t(pw) * ph, 0);
    std::vector<int> todo;
    for (int s = 0; s < pw * ph; ++s) {
        if (seen[s] || p[s] <= 0.3f)
            continue;
        int x0 = pw, y0 = ph, x1 = 0, y1 = 0, n = 0;
        double sum = 0, mx = 0, my = 0, mxx = 0, myy = 0, mxy = 0;
        seen[s] = 1;
        todo.assign(1, s);
        while (!todo.empty()) {
            const int c = todo.back(), x = c % pw, y = c / pw;
            todo.pop_back();
            x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
            sum += p[c];
            ++n;
            mx += x, my += y, mxx += double(x) * x, myy += double(y) * y, mxy += double(x) * y;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = y + dy, i = ny * pw + nx;
                    if (nx >= 0 && ny >= 0 && nx < pw && ny < ph && !seen[i] && p[i] > 0.3f) {
                        seen[i] = 1;
                        todo.push_back(i);
                    }
                }
        }
        const double bw = x1 - x0 + 1, bh = y1 - y0 + 1;
        if (std::min(bw, bh) < 3 || sum / n < 0.5)
            continue;
        const double grow = bw * bh * 1.6 / (2 * (bw + bh)); // the model marks the middle of the letters only
        const double sx = double(img.width()) / pw, sy = double(img.height()) / ph;
        const QRect r(QPoint(int((x0 - grow) * sx), int((y0 - grow) * sy)), QPoint(int((x1 + 1 + grow) * sx), int((y1 + 1 + grow) * sy)));
        boxes.append(r.intersected(img.rect()));
        if (std::max(bw, bh) > 60 && std::max(bw, bh) > 5 * std::min(bw, bh)) { // long enough to tell: the line through its middle
            const double cov = mxy - mx * my / n, vx = mxx - mx * mx / n, vy = myy - my * my / n;
            leans.push_back(vx > vy ? std::atan2(cov * sy, vx * sx) : -std::atan2(cov * sx, vy * sy));
        }
    }
    if (lean) {
        *lean = 0;
        if (leans.size() >= 3) {
            std::nth_element(leans.begin(), leans.begin() + qsizetype(leans.size() / 2), leans.end());
            *lean = leans[leans.size() / 2] * 180 / 3.14159265358979;
        }
    }
    return boxes;
}

static QString readLine(OcrImpl *o, const QImage &line)
{
    const int w = std::clamp(int(std::ceil(48.0 * line.width() / line.height())), 8, 3200);
    const int padded = std::max(320, w);
    std::vector<float> t;
    fill(t, scaled(line, w, 48), padded, 48);
    const Ort::Value v = run(*o->rec, o->recIn, o->recOut, t, padded, 48);
    const auto shape = v.GetTensorTypeAndShapeInfo().GetShape();
    const int steps = int(shape[1]), classes = int(shape[2]);
    const float *p = v.GetTensorData<float>();
    QString s;
    double sum = 0;
    int n = 0, last = 0;
    for (int i = 0; i < steps; ++i, p += classes) {
        const int c = int(std::max_element(p, p + classes) - p);
        if (c != 0 && c != last) {
            s += c <= o->chars.size() ? o->chars[c - 1] : QStringLiteral(" ");
            sum += p[c];
            ++n;
        }
        last = c;
    }
    s = s.trimmed();
    if (n == 0 || sum / n < 0.6 || !s.contains(o->script))
        return {};
    if (o->arabic) { // read in screen order: turned round, but numbers and Latin words are right already
        std::reverse(s.begin(), s.end());
        static const QRegularExpression ltr(QStringLiteral("[A-Za-z0-9][A-Za-z0-9.,:%-]*"));
        for (auto it = ltr.globalMatch(QString(s)); it.hasNext();) {
            const auto m = it.next();
            std::reverse(s.begin() + m.capturedStart(), s.begin() + m.capturedEnd());
        }
    }
    return s;
}

QString ocrRead(OcrImpl *o, const QImage &img)
{
    if (img.isNull() || img.width() < 16 || img.height() < 8)
        return {};
    try {
        QList<QRect> boxes = findLines(o, img);
        std::sort(boxes.begin(), boxes.end(), [](const QRect &a, const QRect &b) { return a.center().y() < b.center().y(); });
        QStringList rows;
        for (qsizetype i = 0; i < boxes.size();) { // boxes side by side make one row
            const int y = boxes[i].center().y(), tall = boxes[i].height();
            qsizetype e = i + 1;
            while (e < boxes.size() && boxes[e].center().y() - y < tall / 2)
                ++e;
            std::sort(boxes.begin() + i, boxes.begin() + e, [&](const QRect &a, const QRect &b) { return (a.x() < b.x()) != o->arabic; });
            QStringList parts;
            for (; i < e; ++i)
                if (const QString s = readLine(o, img.copy(boxes[i])); !s.isEmpty())
                    parts << s;
            if (!parts.isEmpty())
                rows << parts.join(u' ');
        }
        return rows.join(u'\n');
    } catch (const std::exception &e) {
        qWarning("ocr: %s", e.what());
        return {};
    }
}

QVector<PageLine> ocrPage(OcrImpl *o, const QImage &page, const std::function<bool()> &cancelled)
{
    constexpr double kLongest = 1600; // small print needs more than a subtitle does
    QImage img = page;
    double lean = 0;
    QList<QRect> boxes = findLines(o, img, kLongest, &lean);
    if (std::abs(lean) > 0.4 && std::abs(lean) < 20) { // same size, so places stay about right on the page as it's shown
        QImage flat(img.size(), QImage::Format_RGB32);
        flat.fill(Qt::white);
        QPainter p(&flat);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.translate(img.width() / 2.0, img.height() / 2.0);
        p.rotate(-lean);
        p.drawImage(QPointF(-img.width() / 2.0, -img.height() / 2.0), img);
        p.end();
        img = flat;
        boxes = findLines(o, img, kLongest);
    }
    QVector<PageLine> lines;
    for (const QRect &r : std::as_const(boxes)) {
        if (cancelled && cancelled())
            return {};
        QImage line = img.copy(r);
        if (r.height() * 2 > r.width() * 3) // running down: laid on its side, as the model learned them
            line = line.transformed(QTransform().rotate(-90));
        if (const QString s = readLine(o, line); !s.isEmpty())
            lines.append({r, s});
    }
    return lines;
}

void ocrDestroy(OcrImpl *impl) { delete impl; }
