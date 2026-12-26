"""Live mode: system audio or an on-screen subtitle area -> text -> translation."""
import difflib
import queue
import re
import sys
import threading
import time
import warnings

import numpy as np

from . import langs
from .config import MODELS
from .speech import RATE, Speech, download
from .translate import Translator


def _com_init():
    if sys.platform == "win32":  # WASAPI needs COM in every thread that touches it
        import ctypes
        ctypes.windll.ole32.CoInitializeEx(None, 0)


def list_devices():
    """[(id, label)] with the default speaker's loopback first. Runs off the UI thread because of COM."""
    found, error = [], []

    def work():
        try:
            _com_init()
            import soundcard as sc
            with warnings.catch_warnings():
                warnings.simplefilter("ignore")
                mics = sc.all_microphones(include_loopback=True)
            try:
                default = sc.default_speaker()
                keys = (default.name, str(default.id))
            except Exception:
                keys = ()
            loop = [m for m in mics if getattr(m, "isloopback", False)]
            loop.sort(key=lambda m: not any(k in m.name or k in str(m.id) for k in keys))
            found.extend((str(m.id), "🔊 เสียงในเครื่อง: " + m.name) for m in loop)
            found.extend((str(m.id), "🎤 " + m.name) for m in mics if m not in loop)
        except Exception as e:
            error.append(e)
    t = threading.Thread(target=work)
    t.start()
    t.join()
    if error:
        raise error[0]
    return found


class Live:
    """Start with audio=device id, or region=(left, top, width, height) in screen pixels."""

    def __init__(self, cfg, on_text, on_translated, on_status, audio=None, region=None):
        self.cfg, self.on_text, self.on_translated, self.on_status = cfg, on_text, on_translated, on_status
        self.stop_event = threading.Event()
        self.texts, self.audio = queue.Queue(), queue.Queue()
        jobs = [(self._translate, ())]
        jobs += [(self._ocr, (region,))] if region else [(self._capture, (audio,)), (self._recognize, ())]
        self.threads = [threading.Thread(target=self._guard, args=j, daemon=True) for j in jobs]

    def start(self):
        for t in self.threads:
            t.start()

    def stop(self):
        self.stop_event.set()

    def _guard(self, fn, args):
        try:
            fn(*args)
        except Exception as e:
            if not self.stop_event.is_set():
                self.on_status(f"⚠ {e}")
            self.stop_event.set()

    def _emit(self, text):
        self.on_text(text)
        if text:
            self.texts.put(text)

    def _capture(self, device):
        _com_init()
        import soundcard as sc
        warnings.filterwarnings("ignore", module="soundcard")  # harmless "data discontinuity"
        mic = sc.get_microphone(device, include_loopback=True)
        with mic.recorder(samplerate=RATE, blocksize=RATE // 10) as rec:
            while not self.stop_event.is_set():
                self.audio.put(rec.record(numframes=RATE // 10).mean(axis=1).astype(np.float32))

    def _recognize(self):
        speech = Speech(self.cfg["source_lang"], live=True, status=self.on_status)
        while not self.audio.empty():  # sound that piled up while the model loaded is stale
            self.audio.get_nowait()
        self.on_status("กำลังฟัง…")
        while not self.stop_event.is_set():
            try:
                chunk = self.audio.get(timeout=0.3)
            except queue.Empty:
                continue
            cues = list(speech.feed(chunk))
            if cues:
                self._emit(" ".join(c.text for c in cues))

    def _ocr(self, region):
        import mss
        self.on_status("กำลังโหลด OCR…")
        lang = self.cfg["source_lang"]
        ocr, wanted = load_ocr(lang, self.on_status), re.compile(langs.script(lang))
        box = dict(zip(("left", "top", "width", "height"), region))
        settle = Settler()
        last_img, text = None, ""
        self.on_status("กำลังอ่านซับบนจอ…")
        with mss.mss() as screen:
            while not self.stop_event.is_set():
                began = time.monotonic()
                img = np.asarray(screen.grab(box))[:, :, :3]
                small = img[::4, ::4].astype(np.int16)
                if last_img is None or np.abs(small - last_img).mean() > 1:
                    text = read_text(ocr, img, wanted)
                    last_img = small
                new = settle.push(text)
                if new is not None:
                    self._emit(new)
                self.stop_event.wait(max(0.02, 0.3 - (time.monotonic() - began)))

    def _translate(self):
        translator, context = Translator(self.cfg), []
        while not self.stop_event.is_set():
            try:
                lines = [self.texts.get(timeout=0.3)]
            except queue.Empty:
                continue
            while not self.texts.empty():  # fell behind: do everything waiting in one request
                lines.append(self.texts.get_nowait())
            done = translator.translate(lines, context[-4:])
            context = (context + lines)[-4:]
            if not self.stop_event.is_set():
                self.on_translated("\n".join(lines[-2:]), "\n".join(done[-2:]))


class Settler:
    """Report on-screen text once it has stopped changing, ignoring small OCR jitter."""

    def __init__(self):
        self.pending, self.shown = "", ""

    @staticmethod
    def same(a, b):
        return a == b or (bool(a) and bool(b) and difflib.SequenceMatcher(None, a, b).ratio() > 0.85)

    def push(self, text):
        stable, self.pending = self.same(text, self.pending), text
        if stable and not self.same(text, self.shown):
            self.shown = text
            return text
        return None


OCR_URL = "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv5/rec/"


def load_ocr(lang, status=lambda s: None):
    """The bundled model reads Chinese, Japanese and most Latin text; other scripts fetch a small extra one."""
    from rapidocr import RapidOCR
    # The defaults blow a thin subtitle strip up to 736 px high: ten times slower, and it misreads Thai and Hindi.
    params = {"Global.log_level": "error", "Global.use_cls": False, "Det.limit_type": "max", "Det.limit_side_len": 960}
    extra = "" if lang == "auto" else langs.LANGS[lang].ocr
    if extra:
        path = MODELS / f"{extra}_PP-OCRv5_rec_mobile.onnx"
        if not path.exists():
            MODELS.mkdir(parents=True, exist_ok=True)
            download(OCR_URL + path.name, path, status, "โมเดลอ่านตัวหนังสือ")
        params["Rec.model_path"] = str(path)
    return RapidOCR(params=params)


def read_text(ocr, img, wanted):
    r = ocr(img)
    if r.boxes is None or r.txts is None:
        return ""
    rtl = bool(re.search(wanted, "\u0627")) and not re.search(wanted, "a")  # Arabic
    rows = []
    for box, text, score in zip(r.boxes, r.txts, r.scores):
        if float(score) > 0.6 and wanted.search(text):
            x = min(p[0] for p in box)
            rows.append((round(min(p[1] for p in box) / 20), -x if rtl else x, unmirror(text) if rtl else text.strip()))
    return " ".join(text for *_, text in sorted(rows))


def unmirror(text):
    """The Arabic model returns letters in left-to-right screen order; numbers and Latin words are already right."""
    return re.sub(r"[A-Za-z0-9][A-Za-z0-9.,:%-]*", lambda m: m[0][::-1], text.strip()[::-1])
