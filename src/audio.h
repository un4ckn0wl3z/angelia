#pragma once
// What the PC is playing (or a microphone), as 16 kHz mono.

#include <QList>
#include <QString>

#include <functional>

struct AudioDevice {
    QString id, name;
    bool microphone = false;
};

namespace audio {
constexpr int kRate = 16000;
QList<AudioDevice> devices(QString *why); // speakers first
// Records until stop() is true; "" = whatever the PC plays through now (followed when it changes).
// Silence is sent as zeros, so time never stands still. Returns what went wrong, "" when stopped.
QString record(const QString &id, const std::function<void(const float *, int)> &data, const std::function<bool()> &stop);
} // namespace audio
