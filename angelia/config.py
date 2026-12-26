"""Settings, stored as JSON in ~/.angelia/settings.json."""
import copy
import json
import os
from pathlib import Path

HOME = Path(os.environ.get("ANGELIA_HOME", Path.home() / ".angelia"))
MODELS = HOME / "models"
SETTINGS = HOME / "settings.json"

PROVIDERS = {
    "ollama": "Ollama (ในเครื่อง)",
    "ollama_cloud": "Ollama Cloud",
    "openai": "API อื่นที่เข้ากับ OpenAI",
}
DEFAULTS = {
    "source_lang": "zh",
    "target_lang": "th",
    "topic": "",
    "provider": "ollama",
    "providers": {
        "ollama": {"url": "http://localhost:11434", "key": "", "model": "gemma4:e4b"},
        "ollama_cloud": {"url": "https://ollama.com", "key": "", "model": "gemma4:31b"},
        "openai": {"url": "https://api.openai.com/v1", "key": "", "model": ""},
    },
    "font_size": 26,
    "show_source": True,
    "bilingual_srt": False,
    "audio_device": "",
    "ocr_region": None,
    "overlay_geometry": None,
    "download_dir": str(Path.home() / "Videos" / "Angelia"),
    "cookies_browser": "",
}


def _merge(base, extra):
    for k, v in extra.items():
        if isinstance(v, dict) and isinstance(base.get(k), dict):
            _merge(base[k], v)
        else:
            base[k] = v
    return base


def load():
    cfg = copy.deepcopy(DEFAULTS)
    try:
        _merge(cfg, json.loads(SETTINGS.read_text("utf-8")))
    except (OSError, ValueError):
        pass
    return cfg


def save(cfg):
    HOME.mkdir(parents=True, exist_ok=True)
    tmp = SETTINGS.with_suffix(".tmp")
    tmp.touch(mode=0o600)  # holds API keys
    tmp.write_text(json.dumps(cfg, ensure_ascii=False, indent=2), "utf-8")
    tmp.replace(SETTINGS)
