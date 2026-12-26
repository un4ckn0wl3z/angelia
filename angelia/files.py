"""Offline work: media file, subtitle file or web link -> translated .srt."""
import re
import subprocess
import tempfile
from pathlib import Path

import numpy as np

from . import langs
from .speech import RATE, Cue, Speech
from .translate import Translator

SUB_EXT = {".srt", ".ass", ".ssa", ".vtt"}
MEDIA_EXT = {".mp4", ".mkv", ".flv", ".webm", ".mov", ".avi", ".ts", ".m4v", ".wmv",
             ".mp3", ".m4a", ".wav", ".flac", ".aac", ".ogg", ".opus"}
BATCH = 20
NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)


class Cancelled(Exception):
    pass


def ffmpeg():
    import imageio_ffmpeg
    return imageio_ffmpeg.get_ffmpeg_exe()


def _run(args):
    return subprocess.run([ffmpeg(), "-hide_banner", "-nostdin", *args], capture_output=True, creationflags=NO_WINDOW)


def _stamp(t):
    ms = max(0, round(t * 1000))
    return f"{ms // 3600000:02}:{ms // 60000 % 60:02}:{ms // 1000 % 60:02},{ms % 1000:03}"


def write_srt(path, cues):
    body = "\n".join(f"{i}\n{_stamp(c.start)} --> {_stamp(c.end)}\n{c.text}\n" for i, c in enumerate(cues, 1))
    tmp = Path(str(path) + ".part")
    tmp.write_text(body, "utf-8")
    tmp.replace(path)


def parse_srt(text):
    def sec(h, m, s, ms):
        return int(h) * 3600 + int(m) * 60 + int(s) + int(ms) / 1000
    cues = []
    marks = list(re.finditer(r"(\d+):(\d\d):(\d\d)[,.](\d{3})\s*-->\s*(\d+):(\d\d):(\d\d)[,.](\d{3})[^\n]*", text))
    for i, m in enumerate(marks):
        body = text[m.end():marks[i + 1].start() if i + 1 < len(marks) else len(text)]
        if i + 1 < len(marks):
            body = re.sub(r"\n\s*\d+\s*$", "", body)  # number of the next cue
        body = re.sub(r"<[^>]*>|\{[^}]*\}", "", body)
        body = " ".join(body.split())
        if body:
            g = m.groups()
            cues.append(Cue(sec(*g[:4]), sec(*g[4:]), body))
    return cues


def read_subs(path):
    raw = Path(path).read_bytes()
    encodings = ["utf-16"] if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else ["utf-8-sig", "gb18030"]
    for enc in encodings:
        try:
            text = raw.decode(enc)
            break
        except UnicodeDecodeError:
            text = raw.decode("utf-8", "replace")
    text = text.replace("\r\n", "\n")
    if Path(path).suffix.lower() == ".srt":
        return parse_srt(text)
    with tempfile.TemporaryDirectory() as d:
        src = Path(d) / ("in" + Path(path).suffix.lower())
        src.write_text(text, "utf-8")
        return parse_srt(_run(["-i", str(src), "-f", "srt", "-"]).stdout.decode("utf-8", "replace"))


def usable(cues, tag, source, target):
    """Are these subtitles in the source language? `tag` is the track or file label, if any."""
    label = langs.from_tag(tag)
    if not cues or label and (langs.related(label, target) and not langs.related(source, target)
                              or source != "auto" and not langs.related(label, source)):
        return False
    return sum(bool(re.search(langs.script(source), c.text)) for c in cues) >= len(cues) * 0.5


def find_subs(media, source, target):
    """Subtitles next to the file, then subtitle tracks inside it."""
    for p in sorted(media.parent.iterdir()):
        if p.suffix.lower() in SUB_EXT and (p.stem == media.stem or p.stem.startswith(media.stem + ".")) \
                and not p.name.endswith(f".{target}.srt"):
            cues = read_subs(p)
            if usable(cues, p.stem[len(media.stem) + 1:], source, target):
                return cues, f"ไฟล์ซับ {p.name}"
    info = _run(["-i", str(media)]).stderr.decode("utf-8", "replace")
    for n, tag in enumerate(re.findall(r"Stream #0:\d+(?:\[\w+\])?(?:\((\w+)\))?: Subtitle:", info)):
        out = _run(["-i", str(media), "-map", f"0:s:{n}", "-f", "srt", "-"]).stdout
        cues = parse_srt(out.decode("utf-8", "replace").replace("\r\n", "\n"))
        if usable(cues, tag, source, target):
            return cues, "ซับในไฟล์วิดีโอ"
    return None, None


def transcribe(media, lang, status, cancelled):
    speech = Speech(lang, status=status)
    info = _run(["-i", str(media)]).stderr.decode("utf-8", "replace")
    m = re.search(r"Duration: (\d+):(\d\d):(\d\d)", info)
    total = int(m[1]) * 3600 + int(m[2]) * 60 + int(m[3]) if m else 0
    with tempfile.TemporaryFile() as err:
        p = subprocess.Popen([ffmpeg(), "-v", "error", "-nostdin", "-i", str(media), "-vn", "-ac", "1", "-ar", str(RATE),
                              "-f", "s16le", "-"], stdout=subprocess.PIPE, stderr=err, creationflags=NO_WINDOW)
        cues, done = [], 0
        try:
            while True:
                chunk = p.stdout.read(RATE * 2 * 10)
                if cancelled():
                    raise Cancelled
                cues += speech.feed(np.frombuffer(chunk, "<i2").astype(np.float32) / 32768, final=not chunk)
                if not chunk:
                    break
                done += len(chunk) / 2 / RATE
                status(f"ถอดเสียง {min(99, int(done * 100 / total)) if total else 0}%")
        finally:
            p.kill()
            p.wait()
            p.stdout.close()
        if not done:
            err.seek(0)
            raise RuntimeError("อ่านเสียงจากไฟล์นี้ไม่ได้: " + err.read().decode("utf-8", "replace")[-300:])
    return cues


def download(url, cfg, status, cancelled):
    import yt_dlp

    def hook(d):
        if cancelled():
            raise Cancelled
        if d["status"] == "downloading":
            status("ดาวน์โหลดคลิป " + re.sub(r"\x1b\[[\d;]*m", "", d.get("_percent_str", "")).strip())

    out = Path(cfg["download_dir"])
    out.mkdir(parents=True, exist_ok=True)
    lang = cfg["source_lang"]
    opts = {
        "format": "bv*[height<=1080]+ba/b", "merge_output_format": "mp4", "noplaylist": True,
        "outtmpl": str(out / "%(title).120B [%(id)s].%(ext)s"), "windowsfilenames": True,
        "writesubtitles": lang != "auto",  # with "auto" there is no telling which of a site's subtitles is the original
        "subtitleslangs": [r"(ai-)?(yue|zh).*" if langs.related(lang, "zh") else rf"(ai-)?{lang}([-_].*)?"],
        "ffmpeg_location": ffmpeg(), "progress_hooks": [hook], "quiet": True, "noprogress": True, "no_warnings": True,
    }
    if cfg["cookies_browser"]:
        opts["cookiesfrombrowser"] = (cfg["cookies_browser"],)
    status("กำลังเปิดลิงก์…")
    with yt_dlp.YoutubeDL(opts) as y:
        info = y.extract_info(url, download=True)
        if info.get("entries"):
            info = next(iter(info["entries"]))
        return Path(info["requested_downloads"][0]["filepath"])


def translate_cues(cues, translator, status, cancelled):
    out = []
    for i in range(0, len(cues), BATCH):
        if cancelled():
            raise Cancelled
        status(f"แปล {i}/{len(cues)} บรรทัด")
        part = cues[i:i + BATCH]
        done = translator.translate([c.text for c in part], [c.text for c in cues[max(0, i - 3):i]])
        out += [Cue(c.start, c.end, t) for c, t in zip(part, done)]
    return out


def process(source, cfg, status=print, cancelled=lambda: False):
    """Return the path of the translated .srt made for a file or link."""
    source, lang, target = str(source).strip().strip('"'), cfg["source_lang"], cfg["target_lang"]
    translator = Translator(cfg)
    path = download(source, cfg, status, cancelled) if re.match(r"https?://", source) else Path(source)
    if not path.is_file():
        raise RuntimeError(f"ไม่พบไฟล์ {path}")
    if path.suffix.lower() in SUB_EXT:
        cues, origin = read_subs(path), "ไฟล์ซับ"
    else:
        cues, origin = find_subs(path, lang, target)
        if not cues:
            origin = "ถอดจากเสียง"
            cues = transcribe(path, lang, status, cancelled)
            if cues:  # kept, so a re-run skips straight to translating
                write_srt(path.with_name(f"{path.stem}.{lang}.srt"), cues)
    if not cues:
        raise RuntimeError("ไม่พบคำพูดหรือซับในไฟล์นี้")
    status(f"ที่มา: {origin} ({len(cues)} บรรทัด)")
    result = translate_cues(cues, translator, status, cancelled)
    if cfg["bilingual_srt"]:
        result = [Cue(t.start, t.end, f"{t.text}\n{c.text}") for t, c in zip(result, cues)]
    stem = path.stem
    if path.suffix.lower() in SUB_EXT and "." in stem and langs.from_tag(stem.rsplit(".", 1)[1]):
        stem = stem.rsplit(".", 1)[0]
    out = path.with_name(f"{stem}.{target}.srt")
    if out == path:
        raise RuntimeError("ไฟล์นี้เป็นภาษาปลายทางอยู่แล้ว")
    write_srt(out, result)
    return out
