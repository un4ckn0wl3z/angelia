#pragma once
// Without watching: a media file, a subtitle file or a link → a translated .srt next to it.

#include "config.h"
#include "downloads.h"
#include "speech.h"

#include <QList>
#include <QString>

class Memory;

namespace files {
const QStringList &subtitleTypes(); // "srt", …
const QStringList &mediaTypes();

QList<Cue> parseSrt(const QString &text);
QString writeSrt(const QList<Cue> &cues);
QString decode(const QByteArray &raw); // UTF-8, UTF-16 or GB18030
// a cookies.txt (Netscape format) the way yt-dlp reads it; throws when it isn't one, or everything in it has expired
QByteArray cookies(const QByteArray &raw);
QByteArray cookiesFrom(const QString &path);
// the subtitles are in the source language? tag: the track's or the file's label, "" if none
bool usable(const QList<Cue> &cues, const QString &tag, const QString &src, const QString &tgt);

// blocks; the .srt's path. throws std::runtime_error with words for the user
// memory: the library, or nullptr
QString process(const QString &source, const Settings &s, Memory *memory, const Status &status, const Cancelled &cancelled);
} // namespace files
