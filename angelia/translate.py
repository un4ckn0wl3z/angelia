"""Translate subtitle lines with Ollama (local/cloud) or an OpenAI-compatible API."""
import json
import re
import time
import urllib.error
import urllib.request

from . import langs

NUMBERED = re.compile(r"^\s*\**\[?(\d+)\]?\**\s*[|.:)：｜]\s*(.*)$")

PROMPT = """You translate {src} video subtitles into natural, concise spoken {tgt}.
Input lines look like "1|text". Reply with exactly one line per input line, same numbers, as "1|translation".
Never merge, skip or explain lines. Write the translation in {tgt} only, with no romanization.
Lines may come from speech recognition; silently fix obvious mis-hearings using the context.
Use the terms that {tgt} speakers in that field really use.{extra}"""
THAI_GUITAR = " For guitar: chord/和弦 = คอร์ด, fret/品 = เฟรต, string/弦 = สาย, pick/拨片 = ปิ๊ก, strum/扫弦 = ตีคอร์ด, metronome/节拍器 = เมโทรนอม, barre/横按 = ทาบ."


class TranslateError(Exception):
    pass


def _request(url, key, payload=None, timeout=300):
    headers = {"Content-Type": "application/json", "User-Agent": "angelia"}
    if key:
        headers["Authorization"] = f"Bearer {key}"
    data = None if payload is None else json.dumps(payload).encode()
    for attempt in range(4):
        try:
            req = urllib.request.Request(url, data, headers)
            with urllib.request.urlopen(req, timeout=timeout) as r:
                return json.load(r)
        except urllib.error.HTTPError as e:
            body = e.read().decode("utf-8", "replace")[:300]
            if e.code in (429, 500, 502, 503, 529) and attempt < 3:
                time.sleep(2 ** attempt)
                continue
            hint = {401: "API key ไม่ถูกต้องหรือยังไม่ได้ใส่", 403: "API key ไม่มีสิทธิ์ใช้",
                    404: "ไม่พบโมเดลหรือ URL นี้ (Ollama ในเครื่อง: ต้อง ollama pull ก่อน)",
                    429: "ใช้เกินโควตา"}.get(e.code, "เซิร์ฟเวอร์ตอบผิดพลาด")
            raise TranslateError(f"{hint} [HTTP {e.code}] {body}") from e
        except (urllib.error.URLError, OSError) as e:
            raise TranslateError(f"เชื่อมต่อ {url} ไม่ได้ (เปิด Ollama แล้วหรือยัง?): {e}") from e
        except ValueError as e:
            raise TranslateError(f"{url} ไม่ได้ตอบเป็น JSON ตรวจ URL อีกครั้ง") from e


class Translator:
    def __init__(self, cfg):
        self.provider = cfg["provider"]
        p = cfg["providers"][self.provider]
        self.url, self.key, self.model = p["url"].strip().rstrip("/"), p["key"].strip(), p["model"].strip()
        self.src, self.tgt = cfg["source_lang"], cfg["target_lang"]
        if self.src == self.tgt:
            raise TranslateError("ภาษาต้นทางกับภาษาปลายทางเป็นภาษาเดียวกัน")
        topic = cfg["topic"].strip()
        self.system = PROMPT.format(
            src=langs.english(self.src), tgt=langs.english(self.tgt),
            extra=(THAI_GUITAR if self.tgt == "th" else "")
            + (f"\nTopic and preferred terms from the viewer: {topic}" if topic else ""))

    def models(self):
        if self.provider == "openai":
            return sorted(m["id"] for m in _request(self.url + "/models", self.key, timeout=15)["data"])
        return sorted(m["name"] for m in _request(self.url + "/api/tags", self.key, timeout=15)["models"])

    def _chat(self, user):
        if not self.model:
            raise TranslateError("ยังไม่ได้เลือกโมเดลในแท็บตั้งค่า")
        msgs = [{"role": "system", "content": self.system}, {"role": "user", "content": user}]
        try:
            if self.provider == "openai":
                r = _request(self.url + "/chat/completions", self.key, {"model": self.model, "messages": msgs})
                text = r["choices"][0]["message"]["content"]
            else:
                r = _request(self.url + "/api/chat", self.key, {
                    "model": self.model, "messages": msgs, "stream": False, "think": False,
                    "keep_alive": "30m", "options": {"temperature": 0.2, "num_ctx": 8192}})
                text = r["message"]["content"]
        except (KeyError, IndexError, TypeError) as e:
            raise TranslateError(f"รูปแบบคำตอบไม่ตรงที่คาด: {str(r)[:200]}") from e
        return re.sub(r"<think>.*?</think>", "", text or "", flags=re.S).strip()

    def _ask(self, lines, context):
        user = ""
        if context:
            user = "Previous lines, for context only, do not translate:\n" + "\n".join(context) + "\n\nTranslate:\n"
        user += "\n".join(f"{i}|{' '.join(t.split())}" for i, t in enumerate(lines, 1))
        reply = self._chat(user)
        out = {}
        for row in reply.splitlines():
            m = NUMBERED.match(row)
            if m and 1 <= int(m[1]) <= len(lines) and m[2].strip():
                out.setdefault(int(m[1]) - 1, m[2].strip())
        if len(lines) == 1 and not out and reply:
            out[0] = " ".join(reply.split())
        return out

    def _good(self, text, line):
        """False when a small model echoed the source instead of translating."""
        if not text or (len(line) > 15 and text.casefold() == line.casefold()):
            return False
        source, target = (langs.script("zh" if c == "auto" else c) for c in (self.src, self.tgt))
        if source in (langs.LATIN, target):  # Latin names and terms are normal in any language
            return True
        return len(re.findall(source, text)) <= len(re.findall(target, text))

    def translate(self, lines, context=()):
        """Return one translation per input line."""
        context = list(context)
        out = self._ask(lines, context)
        for i, line in enumerate(lines):
            if not self._good(out.get(i), line):
                again = self._ask([line], (context + list(lines[:i]))[-4:]).get(0)
                out[i] = again if self._good(again, line) else (out.get(i) or again or line)
        return [out[i] for i in range(len(lines))]
