// WASAPI: a speaker's own output ("loopback"), or a microphone.
#include "audio.h"

#include <QElapsedTimer>
#include <QThread>

#include <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <propidl.h>
#include <propsys.h>
#include <wrl/client.h>

#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

// PKEY_Device_FriendlyName (its own header needs a certain order of others)
const PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

struct Com { // this thread's use of COM
    // S_FALSE (already on) and RPC_E_CHANGED_MODE (on in another mode) are both fine to work with
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com()
    {
        if (SUCCEEDED(hr))
            CoUninitialize();
    }
};

QString hex(const char *what, HRESULT hr) { return QStringLiteral("%1 (0x%2)").arg(QLatin1String(what)).arg(quint32(hr), 8, 16, QLatin1Char('0')); }

ComPtr<IMMDeviceEnumerator> enumerator()
{
    ComPtr<IMMDeviceEnumerator> e;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e));
    return e;
}

QString idOf(IMMDevice *d)
{
    LPWSTR s = nullptr;
    if (FAILED(d->GetId(&s)))
        return {};
    const QString r = QString::fromWCharArray(s);
    CoTaskMemFree(s);
    return r;
}

struct Stream {
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    QString device;
};

HRESULT open(const QString &id, Stream &s, const char **step)
{
    *step = "no audio system";
    auto e = enumerator();
    if (!e)
        return E_FAIL;
    ComPtr<IMMDevice> d;
    *step = "no such audio device";
    HRESULT hr = id.isEmpty() ? e->GetDefaultAudioEndpoint(eRender, eConsole, &d) : e->GetDevice(reinterpret_cast<LPCWSTR>(id.utf16()), &d);
    if (FAILED(hr))
        return hr;
    s.device = idOf(d.Get());
    ComPtr<IMMEndpoint> ep;
    EDataFlow flow = eRender;
    if (SUCCEEDED(d.As(&ep)))
        ep->GetDataFlow(&flow);
    *step = "can't open the audio device";
    if (FAILED(hr = d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &s.client)))
        return hr;
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    f.nChannels = 1;
    f.nSamplesPerSec = audio::kRate;
    f.wBitsPerSample = 32;
    f.nBlockAlign = 4;
    f.nAvgBytesPerSec = audio::kRate * 4;
    // Windows turns whatever the device plays into 16 kHz mono
    DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (flow == eRender)
        flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    *step = "can't record this device";
    if (FAILED(hr = s.client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 5000000, 0, &f, nullptr))) // 0.5 s
        return hr;
    if (FAILED(hr = s.client->GetService(IID_PPV_ARGS(&s.capture))))
        return hr;
    return s.client->Start();
}

} // namespace

QList<AudioDevice> audio::devices(QString *why)
{
    Com com;
    QList<AudioDevice> out;
    auto e = enumerator();
    if (!e) {
        *why = QStringLiteral("Windows audio is not running");
        return out;
    }
    for (const EDataFlow flow : {eRender, eCapture}) {
        ComPtr<IMMDeviceCollection> all;
        if (FAILED(e->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &all)))
            continue;
        UINT n = 0;
        all->GetCount(&n);
        for (UINT i = 0; i < n; ++i) {
            ComPtr<IMMDevice> d;
            if (FAILED(all->Item(i, &d)))
                continue;
            AudioDevice a{idOf(d.Get()), {}, flow == eCapture};
            ComPtr<IPropertyStore> props;
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &props)) && SUCCEEDED(props->GetValue(kFriendlyName, &v)) && v.vt == VT_LPWSTR)
                a.name = QString::fromWCharArray(v.pwszVal);
            PropVariantClear(&v);
            out.append(a);
        }
    }
    return out;
}

QString audio::record(const QString &id, const std::function<void(const float *, int)> &data, const std::function<bool()> &stop)
{
    Com com;
    Stream s;
    const char *step = "";
    HRESULT hr = open(id, s, &step);
    if (FAILED(hr))
        return hex(step, hr);
    auto e = enumerator();
    const std::vector<float> zeros(size_t{kRate}, 0.f);
    QElapsedTimer clock, look;
    clock.start();
    look.start();
    qint64 sent = 0; // samples given since clock started
    while (!stop()) {
        if (!s.capture) { // unplugged, or the format changed: opened again once it's back
            QThread::msleep(300);
            if (SUCCEEDED(open(id, s, &step))) {
                clock.restart();
                sent = 0;
            } else {
                s = {};
            }
            continue;
        }
        QThread::msleep(20);
        UINT32 n = 0;
        while (SUCCEEDED(hr = s.capture->GetNextPacketSize(&n)) && n > 0) {
            BYTE *p = nullptr;
            DWORD flags = 0;
            if (FAILED(hr = s.capture->GetBuffer(&p, &n, &flags, nullptr, nullptr)))
                break;
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                for (UINT32 left = n; left > 0;) {
                    const UINT32 k = std::min<UINT32>(left, kRate);
                    data(zeros.data(), int(k));
                    left -= k;
                }
            } else {
                data(reinterpret_cast<const float *>(p), int(n));
            }
            sent += n;
            s.capture->ReleaseBuffer(n);
        }
        if (FAILED(hr)) {
            s = {};
            continue;
        }
        // nothing playing: Windows sends nothing at all, so the quiet is made here
        const qint64 due = clock.elapsed() * kRate / 1000 - sent;
        if (due > kRate / 4) {
            const int k = int(std::min<qint64>(due, kRate));
            data(zeros.data(), k);
            sent += k;
        } else if (due < -kRate) { // the device's clock runs ahead of ours
            clock.restart();
            sent = 0;
        }
        if (id.isEmpty() && look.elapsed() > 1500) { // headphones put on: follow them
            look.restart();
            ComPtr<IMMDevice> d;
            if (e && SUCCEEDED(e->GetDefaultAudioEndpoint(eRender, eConsole, &d)) && idOf(d.Get()) != s.device)
                s = {};
        }
    }
    if (s.client)
        s.client->Stop();
    return {};
}
