"""`Angelia --selftest report.txt`: prove a packaged build has everything it needs."""
import re
import subprocess
import traceback

import numpy as np


def run(report):
    results = []

    def check(name, fn):
        try:
            fn()
            results.append(f"ok   {name}")
        except Exception:
            results.append(f"FAIL {name}\n{traceback.format_exc()}")

    def window():
        from . import ui
        app = ui.QApplication.instance() or ui.QApplication([])
        w = ui.Main()
        w.show()
        w.overlay.show_pair("今天我们来学习C和弦", "วันนี้เรียนคอร์ด C")
        w.overlay.show()
        w.overlay.set_locked(True)
        app.processEvents()

    def ocr():
        from PySide6.QtCore import Qt
        from PySide6.QtGui import QColor, QFont, QImage, QPainter
        from .live import load_ocr, read_text
        img = QImage(600, 80, QImage.Format_RGB32)
        img.fill(QColor("black"))
        p = QPainter(img)
        font = QFont()
        font.setPixelSize(40)
        p.setFont(font)
        p.setPen(QColor("white"))
        p.drawText(img.rect(), Qt.AlignCenter, "Guitar lesson 123")
        p.end()
        pixels = np.frombuffer(img.constBits(), np.uint8).reshape(80, 600, 4)[:, :, :3].copy()
        text = read_text(load_ocr("en"), pixels, re.compile("."))
        assert "123" in text, f"OCR read {text!r}"

    def speech():
        from .speech import RATE, Speech
        list(Speech("zh").feed(np.zeros(RATE, np.float32), final=True))

    def ffmpeg():
        from .files import ffmpeg as exe
        subprocess.run([exe(), "-version"], check=True, capture_output=True)

    def imports():
        import mss  # noqa: F401
        import soundcard  # noqa: F401
        import yt_dlp
        yt_dlp.YoutubeDL({"quiet": True}).close()

    for fn in (window, ocr, speech, ffmpeg, imports):  # Qt before soundcard: both initialise COM
        check(fn.__name__, fn)
    text = "\n".join(results)
    with open(report, "w", encoding="utf-8") as f:
        f.write(text + "\n")
    return int("FAIL" in text)
