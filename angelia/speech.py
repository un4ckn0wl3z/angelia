"""Offline speech to text with sherpa-onnx: Silero VAD, then SenseVoice (Asian languages, English) or Whisper (the rest)."""
import os
import shutil
import tarfile
import threading
import urllib.request
from dataclasses import dataclass

import numpy as np

from .config import MODELS
from .langs import SENSEVOICE

RATE = 16000
BASE = "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/"
SENSE = "sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17"
WHISPER = "sherpa-onnx-whisper-small"
_lock = threading.Lock()


@dataclass
class Cue:
    start: float
    end: float
    text: str


def download(url, dest, status, what="โมเดลถอดเสียง"):
    tmp = dest.with_name(dest.name + ".part")
    with urllib.request.urlopen(url, timeout=60) as r, open(tmp, "wb") as f:
        total, done, shown = int(r.headers.get("Content-Length") or 0), 0, -1
        while chunk := r.read(1 << 18):
            f.write(chunk)
            done += len(chunk)
            pct = done * 100 // total if total else 0
            if pct != shown:
                shown = pct
                status(f"ดาวน์โหลด{what} (ครั้งแรกครั้งเดียว) {pct}%")
    if total and done != total:
        raise OSError("ดาวน์โหลดโมเดลไม่ครบ ลองใหม่อีกครั้ง")
    tmp.replace(dest)


def ensure_models(name, status=lambda s: None):
    """Fetch the VAD and one recogniser on first use; return their paths."""
    with _lock:
        MODELS.mkdir(parents=True, exist_ok=True)
        vad, model = MODELS / "silero_vad.onnx", MODELS / name
        if not vad.exists():
            download(BASE + "silero_vad.onnx", vad, status)
        if not model.exists():
            archive, unpack = MODELS / (name + ".tar.bz2"), MODELS / "unpack"
            download(BASE + archive.name, archive, status)
            status("กำลังแตกไฟล์โมเดล…")
            shutil.rmtree(unpack, ignore_errors=True)
            with tarfile.open(archive) as t:
                for m in t:  # skip the full-precision copies: hundreds of MB we never load
                    if m.name.endswith(("int8.onnx", "tokens.txt", "LICENSE")):
                        t.extract(m, unpack, filter="data")
            (unpack / name).replace(model)  # only appears once complete
            shutil.rmtree(unpack, ignore_errors=True)
            archive.unlink()
        return vad, model


class Speech:
    def __init__(self, lang, live=False, status=lambda s: None):
        import sherpa_onnx
        self.timed = fast = lang in SENSEVOICE
        vad, model = ensure_models(SENSE if fast else WHISPER, status)
        status("กำลังโหลดโมเดลถอดเสียง…")
        cores = os.cpu_count() or 2
        if fast:
            self.rec = sherpa_onnx.OfflineRecognizer.from_sense_voice(
                model=str(model / "model.int8.onnx"), tokens=str(model / "tokens.txt"),
                language=lang, use_itn=True, num_threads=max(1, min(4, cores // 2)))
        else:
            self.rec = sherpa_onnx.OfflineRecognizer.from_whisper(
                encoder=str(model / "small-encoder.int8.onnx"), decoder=str(model / "small-decoder.int8.onnx"),
                tokens=str(model / "small-tokens.txt"), language="" if lang == "auto" else lang,
                num_threads=max(1, min(8, cores)))
        c = sherpa_onnx.VadModelConfig()
        c.silero_vad.model = str(vad)
        c.silero_vad.threshold = 0.4
        c.silero_vad.min_speech_duration = 0.25
        c.silero_vad.min_silence_duration = 0.35 if live else 0.5
        c.silero_vad.max_speech_duration = 7 if live else 18
        c.sample_rate = RATE
        self.vad = sherpa_onnx.VoiceActivityDetector(c, buffer_size_in_seconds=60)
        self.rest = np.zeros(0, np.float32)
        self.cut_after = 7 * RATE // 512 if live else None
        self.talking = 0  # windows since the current utterance began

    def feed(self, samples, final=False):
        """Feed 16 kHz mono float samples; yield Cues for every finished utterance."""
        buf = np.concatenate([self.rest, samples])
        n = len(buf) // 512 * 512
        for i in range(0, n, 512):
            self.vad.accept_waveform(buf[i:i + 512])
            self.talking = self.talking + 1 if self.vad.is_speech_detected() else 0
            if self.cut_after and self.talking >= self.cut_after:
                self.vad.flush()  # nobody pauses: show what there is rather than keep the viewer waiting
                self.talking = 0
            yield from self._drain()
        self.rest = buf[n:]
        if final:
            self.vad.flush()
            yield from self._drain()

    def _drain(self):
        while not self.vad.empty():
            seg = self.vad.front
            samples, start = np.array(seg.samples, np.float32), seg.start / RATE
            self.vad.pop()
            s = self.rec.create_stream()
            s.accept_waveform(RATE, samples)
            if not self.timed:  # the default of 6 cuts off Thai, Chinese and other token-hungry scripts
                s.set_option("max_tokens_per_second", "25")
            self.rec.decode_stream(s)
            end = start + len(samples) / RATE
            if self.timed:
                tokens, times = s.result.tokens, s.result.timestamps
            else:  # Whisper gives no timings, and its tokens can be fragments of a character: spread the text evenly
                tokens = list(s.result.text)
                times = [i * (end - start) / len(tokens) for i in range(len(tokens))]
            yield from split_cues(tokens, times, start, end)


def split_cues(tokens, times, start, end):
    """Cut one utterance into subtitle-sized cues at punctuation."""
    cues, text, begin = [], "", start
    for i, tok in enumerate(tokens):
        text += tok.replace("▁", " ")
        nxt = start + times[i + 1] if i + 1 < len(times) else end
        mark, last = tok.strip()[-1:], i == len(tokens) - 1
        # "." only ends a sentence before a space, so 3.5 and U.S. stay whole.
        stop = mark in tuple("。？！?!।؟") or (mark == "." and not last and tokens[i + 1][:1] in (" ", "▁"))
        pause = mark in tuple("，,、،") and nxt - begin >= 2.5
        if stop or pause or last:
            clean = text.strip()
            if any(ch.isalnum() for ch in clean):
                cues.append(Cue(begin, max(nxt, begin + 0.3), clean))
            text, begin = "", nxt
    return cues
