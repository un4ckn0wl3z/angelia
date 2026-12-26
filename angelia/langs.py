"""Languages: names, scripts and which engine handles each one."""
import re
from dataclasses import dataclass

HAN, LATIN, CYRILLIC = r"[\u3400-\u9fff]", r"[A-Za-z\u00c0-\u024f\u1e00-\u1eff]", r"[\u0400-\u04ff]"


@dataclass(frozen=True)
class Lang:
    name: str       # shown in the UI
    english: str    # used in the LLM prompt
    script: str     # regex for one character
    tags: str       # ISO 639-2 codes found in video files
    ocr: str = ""   # extra recognition model; "" = the bundled one reads it


LANGS = {
    "zh": Lang("จีน", "Chinese", HAN, "chi zho cmn"),
    "yue": Lang("จีนกวางตุ้ง", "Cantonese", HAN, "yue"),
    "en": Lang("อังกฤษ", "English", LATIN, "eng"),
    "ja": Lang("ญี่ปุ่น", "Japanese", r"[\u3040-\u30ff\u3400-\u9fff]", "jpn"),
    "ko": Lang("เกาหลี", "Korean", r"[\uac00-\ud7af]", "kor", "korean"),
    "th": Lang("ไทย", "Thai", r"[\u0e00-\u0e7f]", "tha", "th"),
    "vi": Lang("เวียดนาม", "Vietnamese", LATIN, "vie", "latin"),
    "id": Lang("อินโดนีเซีย", "Indonesian", LATIN, "ind"),
    "ms": Lang("มาเลย์", "Malay", LATIN, "may msa"),
    "hi": Lang("ฮินดี", "Hindi", r"[\u0900-\u097f]", "hin", "devanagari"),
    "ar": Lang("อาหรับ", "Arabic", r"[\u0600-\u06ff]", "ara", "arabic"),
    "ru": Lang("รัสเซีย", "Russian", CYRILLIC, "rus", "eslav"),
    "uk": Lang("ยูเครน", "Ukrainian", CYRILLIC, "ukr", "eslav"),
    "fr": Lang("ฝรั่งเศส", "French", LATIN, "fre fra"),
    "de": Lang("เยอรมัน", "German", LATIN, "ger deu"),
    "es": Lang("สเปน", "Spanish", LATIN, "spa"),
    "pt": Lang("โปรตุเกส", "Portuguese", LATIN, "por"),
    "it": Lang("อิตาลี", "Italian", LATIN, "ita"),
    "nl": Lang("ดัตช์", "Dutch", LATIN, "dut nld"),
    "pl": Lang("โปแลนด์", "Polish", LATIN, "pol"),
    "tr": Lang("ตุรกี", "Turkish", LATIN, "tur"),
}
SOURCES = {"auto": "ตรวจอัตโนมัติ", **{k: v.name for k, v in LANGS.items()}}
TARGETS = {k: v.name for k, v in LANGS.items() if k != "yue"} | {"zh": "จีนตัวย่อ", "zh-TW": "จีนตัวเต็ม"}
SENSEVOICE = {"zh", "yue", "en", "ja", "ko"}  # everything else goes to Whisper


def base(code):
    return code.split("-")[0]


def english(code):
    return {"auto": "foreign-language", "zh": "Simplified Chinese", "zh-TW": "Traditional Chinese (Taiwan)"}.get(code) \
        or LANGS[code].english


def script(code):
    return r"[^\W\d_]" if code == "auto" else LANGS[base(code)].script


def from_tag(tag):
    """'eng', 'zh-CN', 'ai-zh', 'pt_BR' -> our code, or None when unknown."""
    tag = re.split(r"[-_]", tag.lower().removeprefix("ai-"))[0]
    return tag if tag in LANGS else next((k for k, v in LANGS.items() if tag in v.tags.split()), None)


def related(a, b):
    chinese = {"zh", "yue"}
    return base(a) == base(b) or {base(a), base(b)} <= chinese
