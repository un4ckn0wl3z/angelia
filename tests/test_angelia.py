import json
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import pytest

from angelia import config, files
from angelia.live import Settler, unmirror
from angelia.speech import split_cues
from angelia.translate import TranslateError, Translator


@pytest.fixture
def llm():
    """Fake Ollama. `reply` maps the numbered input lines to the model's raw answer."""
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a): pass

        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            srv.seen.append((self.path, self.headers.get("Authorization"), body))
            text = body["messages"][-1]["content"].split("Translate:\n")[-1]
            code, answer = srv.reply(text.splitlines())
            msg = {"role": "assistant", "content": answer}
            out = json.dumps({"message": msg, "choices": [{"message": msg}]}).encode()
            self.send_response(code)
            self.end_headers()
            self.wfile.write(out)
    srv = HTTPServer(("127.0.0.1", 0), H)
    srv.seen, srv.reply = [], lambda rows: (200, "\n".join(r.split("|")[0] + "|ไทย " + r.split("|")[0] for r in rows))
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    yield srv
    srv.shutdown()


@pytest.fixture
def cfg(llm):
    c = config.load()
    for p in c["providers"].values():
        p.update(url=f"http://127.0.0.1:{llm.server_port}", model="m", key="")
    return c


def test_ollama_request_and_key(cfg, llm):
    cfg["provider"] = "ollama_cloud"
    cfg["providers"]["ollama_cloud"]["key"] = "k"
    assert Translator(cfg).translate(["你好", "再见"], ["前"]) == ["ไทย 1", "ไทย 2"]
    path, auth, _ = llm.seen[0]
    assert (path, auth) == ("/api/chat", "Bearer k")


def test_openai_compatible(cfg, llm):
    cfg["provider"] = "openai"
    assert Translator(cfg).translate(["你好"]) == ["ไทย 1"]
    assert llm.seen[0][0] == "/chat/completions"


def test_missing_and_echoed_lines_are_retried(cfg, llm):
    def reply(rows):
        return 200, "<think>1|ผิด</think>1|หนึ่ง\n3|你好" if len(rows) == 3 else "1|ซ่อม"
    llm.reply = reply
    assert Translator(cfg).translate(["一", "二", "三"]) == ["หนึ่ง", "ซ่อม", "ซ่อม"]


def test_errors_are_explained(cfg, llm):
    llm.reply = lambda rows: (401, "")
    with pytest.raises(TranslateError, match="API key"):
        Translator(cfg).translate(["一"])


def test_gbk_subtitle_file(cfg, tmp_path):
    p = tmp_path / "课.zh.srt"
    p.write_bytes("1\r\n00:00:01,000 --> 00:00:02,500\r\n你好\r\n第二行\r\n\r\n2\r\n00:00:03,000 --> 00:00:04,000\r\n<i>再见</i>\r\n".encode("gb18030"))
    assert [c.text for c in files.read_subs(p)] == ["你好 第二行", "再见"]
    out = files.process(p, cfg, lambda s: None)
    assert out.name == "课.th.srt"
    assert "00:00:01,000 --> 00:00:02,500\nไทย 1" in out.read_text("utf-8")


def test_embedded_track_skips_other_languages(cfg, tmp_path):
    for n, t in (("en", "Hello"), ("zh", "你好")):
        (tmp_path / f"{n}.srt").write_text(f"1\n00:00:00,500 --> 00:00:01,000\n{t}\n", "utf-8")
    d = tmp_path / "v"
    d.mkdir()
    v = d / "clip.mkv"
    subprocess.run([files.ffmpeg(), "-v", "error", "-f", "lavfi", "-i", "color=s=64x64:d=2", "-i", tmp_path / "en.srt",
                    "-i", tmp_path / "zh.srt", "-map", "0", "-map", "1", "-map", "2", v], check=True)
    cues, origin = files.find_subs(v, "zh", "th")
    assert [c.text for c in cues] == ["你好"] and "ในไฟล์" in origin
    assert files.process(v, cfg, lambda s: None).name == "clip.th.srt"


def test_split_cues():
    cues = split_cues(list("你好。再见"), [0, .3, .6, .8, 1.0], 10, 11.5)
    assert [(c.start, c.end, c.text) for c in cues] == [(10, 10.8, "你好。"), (10.8, 11.5, "再见")]


def test_settler_waits_and_ignores_jitter():
    s = Settler()
    assert [s.push(t) for t in ["今天", "今天我们学习和弦", "今天我们学习和弦", "今天我们学习和弦.", "", ""]] == \
        [None, None, "今天我们学习和弦", None, None, ""]


def test_track_choice_uses_labels_when_scripts_match():
    fr = [files.Cue(0, 1, "Bonjour")]
    assert files.usable(fr, "fre", "fr", "th") and not files.usable(fr, "fre", "en", "th")
    assert files.usable(fr, "", "en", "th")  # unlabelled Latin text gets the benefit of the doubt
    assert files.usable(fr, "fr", "auto", "th") and not files.usable(fr, "fr", "auto", "fr")
    assert files.usable([files.Cue(0, 1, "你好")], "ai-zh", "yue", "en")


def test_other_target_language(cfg, llm, tmp_path):
    cfg.update(source_lang="en", target_lang="zh-TW")
    llm.reply = lambda rows: (200, "1|你好")
    p = tmp_path / "a.en.srt"
    p.write_text("1\n00:00:01,000 --> 00:00:02,000\nHello\n", "utf-8")
    assert files.process(p, cfg, lambda s: None).name == "a.zh-TW.srt"
    system = llm.seen[0][2]["messages"][0]["content"]
    assert "Traditional Chinese" in system and "Thai" not in system


def test_same_language_is_refused(cfg):
    cfg.update(source_lang="th", target_lang="th")
    with pytest.raises(TranslateError):
        Translator(cfg)


def test_split_keeps_decimals():
    text = "It costs 3.5 baht. Next one"
    assert [c.text for c in split_cues(list(text), [i / 10 for i in range(len(text))], 0, 3)] == \
        ["It costs 3.5 baht.", "Next one"]


def test_arabic_reading_order():
    assert unmirror("C 12 مويلا") == "اليوم 12 C"
