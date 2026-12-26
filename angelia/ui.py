"""Control window and floating subtitle overlay."""
import sys
import threading
from pathlib import Path

from PySide6.QtCore import QObject, QPoint, QRect, QRectF, Qt, QTimer, QUrl, Signal
from PySide6.QtGui import QColor, QDesktopServices, QFont, QGuiApplication, QPainter, QPen, QTextOption
from PySide6.QtWidgets import (
    QApplication, QCheckBox, QComboBox, QFileDialog, QFormLayout, QHBoxLayout, QLabel, QLineEdit, QListWidget,
    QListWidgetItem, QMessageBox, QPushButton, QSizeGrip, QSlider, QTabWidget, QVBoxLayout, QWidget)

from . import config, langs
from .files import MEDIA_EXT, SUB_EXT, Cancelled, process
from .live import Live, list_devices
from .translate import Translator

FONTS = ["Leelawadee UI", "Thonburi", "Noto Sans Thai", "Loma", "Microsoft YaHei UI", "PingFang SC", "Noto Sans CJK SC"]


class Bus(QObject):
    """Carries results from worker threads to the UI thread."""
    text = Signal(int, str)
    translated = Signal(int, str, str)
    status = Signal(int, str)
    job = Signal(object, str, str)
    models = Signal(list, str)
    tested = Signal(str)


class Overlay(QWidget):
    def __init__(self, cfg):
        super().__init__(None, Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.Tool | Qt.WindowDoesNotAcceptFocus)
        self.setAttribute(Qt.WA_TranslucentBackground)
        self.setAttribute(Qt.WA_ShowWithoutActivating)
        self.cfg, self.source, self.shown, self.locked, self.grab_at = cfg, "", "", False, None
        self.capture_hidden = False
        self.grip = QSizeGrip(self)
        self.grip.resize(18, 18)
        self.setMinimumSize(300, 80)
        geo = QRect(*cfg["overlay_geometry"]) if cfg["overlay_geometry"] else None
        if not geo or not QGuiApplication.screenAt(geo.center()):
            s = QGuiApplication.primaryScreen().availableGeometry()
            w, h = int(s.width() * 0.7), 170
            geo = QRect(s.center().x() - w // 2, s.bottom() - h - 60, w, h)
        self.setGeometry(geo)
        self.hide_timer = QTimer(self, singleShot=True, interval=9000, timeout=lambda: self.show_pair("", ""))

    def show_pair(self, source, translated):
        self.source, self.shown = source, translated
        self.hide_timer.start() if source or translated else self.hide_timer.stop()
        self.update()

    def set_locked(self, on):
        """Locked: clicks pass through to the video underneath."""
        self.locked = on
        visible = self.isVisible()
        self.setWindowFlag(Qt.WindowTransparentForInput, on)
        self.grip.setVisible(not on)
        if visible:
            self.show()
            self.hide_from_capture(self.capture_hidden)  # the flag change made a new native window
        self.update()

    def hide_from_capture(self, on):
        self.capture_hidden = on
        if sys.platform == "win32":  # keep our own text out of the OCR area
            import ctypes
            ctypes.windll.user32.SetWindowDisplayAffinity(ctypes.c_void_p(int(self.winId())), 0x11 if on else 0)

    def _draw(self, p, text, size, color, bottom):
        font = QFont()
        font.setFamilies(FONTS)
        font.setPixelSize(size)
        font.setBold(True)
        p.setFont(font)
        opt = QTextOption(Qt.AlignHCenter)
        opt.setWrapMode(QTextOption.WrapAtWordBoundaryOrAnywhere)
        width = self.width() - 32
        box = p.boundingRect(QRectF(0, 0, width, 10000), text, opt)
        area = QRectF(16, bottom - box.height(), width, box.height() + 4)
        p.setPen(Qt.NoPen)
        p.setBrush(QColor(0, 0, 0, 165))
        p.drawRoundedRect(QRectF(16 + (width - box.width()) / 2 - 10, area.top() - 2, box.width() + 20, box.height() + 4), 6, 6)
        p.setPen(QPen(color))
        p.drawText(area, text, opt)
        return area.top() - 6

    def paintEvent(self, _):
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing)
        if not self.locked:
            p.setPen(QPen(QColor(255, 255, 255, 150), 1, Qt.DashLine))
            p.setBrush(QColor(0, 0, 0, 70))
            p.drawRoundedRect(self.rect().adjusted(1, 1, -2, -2), 8, 8)
        size, bottom = self.cfg["font_size"], self.height() - 10
        text = self.shown or ("" if self.locked or self.source else "ลากเพื่อย้าย · ดึงมุมขวาล่างเพื่อปรับขนาด")
        if text:
            bottom = self._draw(p, text, size, QColor("white"), bottom)
        if self.source and self.cfg["show_source"]:
            self._draw(p, self.source, max(12, int(size * 0.65)), QColor("#ffe08a"), bottom)

    def resizeEvent(self, _):
        self.grip.move(self.width() - self.grip.width(), self.height() - self.grip.height())

    def mousePressEvent(self, e):
        self.grab_at = e.globalPosition().toPoint() - self.pos()

    def mouseMoveEvent(self, e):
        if self.grab_at is not None:
            self.move(e.globalPosition().toPoint() - self.grab_at)

    def mouseReleaseEvent(self, _):
        self.grab_at = None


class RegionPicker(QWidget):
    picked = Signal(tuple)

    def __init__(self, screen):
        super().__init__(None, Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.Tool)
        self.setAttribute(Qt.WA_TranslucentBackground)
        self.setAttribute(Qt.WA_DeleteOnClose)
        self.setCursor(Qt.CrossCursor)
        self.scr, self.a, self.b = screen, None, None
        self.setGeometry(screen.geometry())

    def paintEvent(self, _):
        p = QPainter(self)
        p.fillRect(self.rect(), QColor(0, 0, 0, 90))
        p.setPen(QPen(QColor("#4fc3f7"), 2))
        if self.a:
            p.fillRect(QRect(self.a, self.b).normalized(), QColor(79, 195, 247, 60))
            p.drawRect(QRect(self.a, self.b).normalized())
        else:
            p.drawText(self.rect(), Qt.AlignCenter, "ลากกรอบครอบบริเวณที่ซับขึ้น (Esc = ยกเลิก)")

    def mousePressEvent(self, e):
        self.a = self.b = e.position().toPoint()

    def mouseMoveEvent(self, e):
        self.b = e.position().toPoint()
        self.update()

    def mouseReleaseEvent(self, _):
        r = QRect(self.a, self.b).normalized()
        if r.width() > 30 and r.height() > 15:
            self.picked.emit(to_pixels(r, self.scr.geometry().topLeft(), self.scr.devicePixelRatio()))
        self.close()

    def keyPressEvent(self, e):
        if e.key() == Qt.Key_Escape:
            self.close()


def to_pixels(rect, origin, ratio):
    if sys.platform == "darwin":  # macOS captures in points
        ratio = 1
    return (origin.x() + round(rect.x() * ratio), origin.y() + round(rect.y() * ratio),
            round(rect.width() * ratio), round(rect.height() * ratio))


class DropList(QListWidget):
    dropped = Signal(list)

    def __init__(self):
        super().__init__()
        self.setAcceptDrops(True)

    def dragEnterEvent(self, e):
        if e.mimeData().hasUrls():
            e.acceptProposedAction()

    dragMoveEvent = dragEnterEvent

    def dropEvent(self, e):
        self.dropped.emit([u.toLocalFile() or u.toString() for u in e.mimeData().urls()])


class Main(QWidget):
    def __init__(self):
        super().__init__()
        self.cfg = config.load()
        self.live, self.run_id, self.closing = None, 0, False
        self.jobs, self.worker = [], None
        self.bus = Bus()
        self.bus.text.connect(self.on_text)
        self.bus.translated.connect(self.on_translated)
        self.bus.status.connect(lambda n, s: n == self.run_id and self.on_live_status(s))
        self.bus.job.connect(self.on_job)
        self.bus.models.connect(self.on_models)
        self.bus.tested.connect(lambda s: self.test_label.setText(s))
        self.overlay = Overlay(self.cfg)
        self.setWindowTitle("Angelia – แปลซับ realtime")
        tabs = QTabWidget()
        tabs.addTab(self.live_tab(), "ดูสด")
        tabs.addTab(self.file_tab(), "ไฟล์ / ลิงก์")
        tabs.addTab(self.settings_tab(), "ตั้งค่า")
        row = QHBoxLayout()
        self.source = self.lang_box("source_lang", langs.SOURCES)
        self.target = self.lang_box("target_lang", langs.TARGETS)
        for w, stretch in ((QLabel("แปลจาก"), 0), (self.source, 1), (QLabel("→ เป็น"), 0), (self.target, 1)):
            row.addWidget(w, stretch)
        v = QVBoxLayout(self)
        v.addLayout(row)
        v.addWidget(tabs)
        self.resize(560, 430)
        self.load_devices()

    def lang_box(self, key, names):
        box = QComboBox()
        for code, name in names.items():
            box.addItem(name, code)
        box.setCurrentIndex(max(0, box.findData(self.cfg[key])))
        box.currentIndexChanged.connect(lambda: self.change_lang(key, box.currentData()))
        return box

    def change_lang(self, key, code):
        self.set(key, code)
        if self.live:  # carry on in the new language
            self.toggle_live()
            self.toggle_live()

    # ---- live -------------------------------------------------------------
    def live_tab(self):
        w = QWidget()
        f = QFormLayout(w)
        self.mode = QComboBox()
        self.mode.addItem("ฟังเสียง (คลิปไม่มีซับ)", "audio")
        self.mode.addItem("อ่านซับบนจอ (คลิปมีซับ / ซับฝัง / เกม)", "ocr")
        f.addRow("วิธีแปล", self.mode)
        self.device = QComboBox()
        refresh = QPushButton("↻", clicked=self.load_devices, maximumWidth=36)
        row = QHBoxLayout()
        row.addWidget(self.device, 1)
        row.addWidget(refresh)
        f.addRow("แหล่งเสียง", row)
        self.region_btn = QPushButton(clicked=self.pick_region)
        self.show_region()
        f.addRow("บริเวณซับ", self.region_btn)
        self.start_btn = QPushButton("▶ เริ่มแปล", clicked=self.toggle_live, minimumHeight=42)
        f.addRow(self.start_btn)
        self.lock = QCheckBox("ล็อกกล่องซับ (คลิกทะลุไปที่วิดีโอได้)", toggled=self.overlay.set_locked)
        f.addRow(self.lock)
        src = QCheckBox("แสดงข้อความต้นฉบับด้วย", checked=self.cfg["show_source"])
        src.toggled.connect(lambda v: self.set("show_source", v))
        f.addRow(src)
        size = QSlider(Qt.Horizontal, minimum=14, maximum=60, value=self.cfg["font_size"])
        size.valueChanged.connect(lambda v: self.set("font_size", v))
        f.addRow("ขนาดตัวอักษร", size)
        self.live_status = QLabel("พร้อม", wordWrap=True)
        f.addRow(self.live_status)
        return w

    def set(self, key, value):
        self.cfg[key] = value
        self.overlay.update()

    def load_devices(self):
        self.device.clear()
        try:
            for id_, label in list_devices():
                self.device.addItem(label, id_)
        except Exception as e:
            self.live_status.setText(f"⚠ หาอุปกรณ์เสียงไม่ได้: {e}")
        i = self.device.findData(self.cfg["audio_device"])
        if i > 0:
            self.device.setCurrentIndex(i)

    def show_region(self):
        r = self.cfg["ocr_region"]
        self.region_btn.setText(f"{r[2]}×{r[3]} ที่ ({r[0]}, {r[1]}) – คลิกเพื่อเลือกใหม่" if r else "คลิกเพื่อเลือกบริเวณบนจอ")

    def pick_region(self):
        self.picker = RegionPicker(self.screen())
        self.picker.picked.connect(self.on_region)
        self.picker.show()
        self.picker.activateWindow()

    def on_region(self, r):
        self.cfg["ocr_region"] = list(r)
        self.show_region()
        self.mode.setCurrentIndex(1)

    def toggle_live(self):
        if self.live:
            return self.stop_live()
        ocr = self.mode.currentData() == "ocr"
        if ocr and not self.cfg["ocr_region"]:
            return self.pick_region()
        if not ocr and self.device.currentIndex() < 0:
            return self.live_status.setText("⚠ ไม่พบแหล่งเสียง")
        if not ocr:
            self.cfg["audio_device"] = self.device.currentData()
        self.save()
        self.run_id += 1
        n, b = self.run_id, self.bus
        self.live = Live(
            config.load(), lambda t: b.text.emit(n, t), lambda s, t: b.translated.emit(n, s, t), lambda s: b.status.emit(n, s),
            audio=None if ocr else self.device.currentData(), region=self.cfg["ocr_region"] if ocr else None)
        self.overlay.show_pair("", "")
        self.overlay.show()
        self.overlay.hide_from_capture(ocr)
        self.live.start()
        self.start_btn.setText("■ หยุด")

    def stop_live(self):
        self.live.stop()
        self.live = None
        self.run_id += 1
        self.overlay.hide()
        self.start_btn.setText("▶ เริ่มแปล")
        self.live_status.setText("หยุดแล้ว")

    def on_text(self, n, text):
        if n == self.run_id:
            # The previous translation stays up until its replacement arrives.
            self.overlay.show_pair(text, self.overlay.shown if text else "")

    def on_translated(self, n, source, translated):
        if n == self.run_id:
            self.overlay.show_pair(source, translated)

    def on_live_status(self, s):
        if s.startswith("⚠") and self.live:
            self.stop_live()
        self.live_status.setText(s)

    # ---- files ------------------------------------------------------------
    def file_tab(self):
        w = QWidget()
        v = QVBoxLayout(w)
        v.addWidget(QLabel("ลากไฟล์วิดีโอ/เสียง/ซับมาวาง หรือวางลิงก์คลิป จะได้ไฟล์ ซับที่แปลแล้ว เช่น .th.srt ไว้ข้างไฟล์เดิม", wordWrap=True))
        row = QHBoxLayout()
        self.link = QLineEdit(placeholderText="https://www.bilibili.com/video/…")
        self.link.returnPressed.connect(self.add_link)
        row.addWidget(self.link, 1)
        row.addWidget(QPushButton("เพิ่มลิงก์", clicked=self.add_link))
        row.addWidget(QPushButton("เลือกไฟล์…", clicked=self.add_files))
        v.addLayout(row)
        self.list = DropList()
        self.list.dropped.connect(lambda items: [self.add_job(i) for i in items])
        self.list.itemDoubleClicked.connect(self.open_job)
        v.addWidget(self.list, 1)
        row = QHBoxLayout()
        bi = QCheckBox("ซับ 2 ภาษา", checked=self.cfg["bilingual_srt"])
        bi.toggled.connect(lambda x: self.set("bilingual_srt", x))
        row.addWidget(bi)
        row.addStretch()
        row.addWidget(QPushButton("ยกเลิกทั้งหมด", clicked=self.cancel_jobs))
        v.addLayout(row)
        return w

    def add_link(self):
        if self.link.text().strip():
            self.add_job(self.link.text().strip())
            self.link.clear()

    def add_files(self):
        exts = " ".join("*" + e for e in sorted(MEDIA_EXT | SUB_EXT))
        for f in QFileDialog.getOpenFileNames(self, "เลือกไฟล์", "", f"วิดีโอ เสียง ซับ ({exts});;ทุกไฟล์ (*)")[0]:
            self.add_job(f)

    def add_job(self, source):
        name = source if source.startswith("http") else Path(source).name
        item = QListWidgetItem(f"{name}\n   รอคิว")
        self.list.addItem(item)
        self.jobs.append({"source": source, "name": name, "item": item, "cancel": threading.Event(), "out": ""})
        self.next_job()

    def next_job(self):
        if self.worker or self.closing or not self.jobs:
            return
        self.save()
        self.worker = job = self.jobs.pop(0)
        cfg = config.load()

        def work():
            try:
                out = process(job["source"], cfg, lambda s: self.bus.job.emit(job, "run", s), job["cancel"].is_set)
                self.bus.job.emit(job, "done", str(out))
            except Cancelled:
                self.bus.job.emit(job, "fail", "ยกเลิกแล้ว")
            except Exception as e:
                self.bus.job.emit(job, "fail", "ยกเลิกแล้ว" if job["cancel"].is_set() else f"⚠ {e}")
        threading.Thread(target=work, daemon=True).start()

    def on_job(self, job, state, text):
        if state == "done":
            job["out"] = text
            job["item"].setData(Qt.UserRole, text)
            text = f"✓ เสร็จ (ดับเบิลคลิกเพื่อเปิดโฟลเดอร์): {Path(text).name}"
        job["item"].setText(f"{job['name']}\n   {text}")
        if state != "run":
            self.worker = None
            self.next_job()

    def cancel_jobs(self):
        for j in self.jobs:
            j["item"].setText(f"{j['name']}\n   ยกเลิกแล้ว")
        self.jobs.clear()
        if self.worker:
            self.worker["cancel"].set()

    def open_job(self, item):
        if item.data(Qt.UserRole):
            QDesktopServices.openUrl(QUrl.fromLocalFile(str(Path(item.data(Qt.UserRole)).parent)))

    # ---- settings ---------------------------------------------------------
    def settings_tab(self):
        w = QWidget()
        f = QFormLayout(w)
        self.provider = QComboBox()
        for k, label in config.PROVIDERS.items():
            self.provider.addItem(label, k)
        f.addRow("ตัวแปล (LLM)", self.provider)
        self.url, self.key = QLineEdit(), QLineEdit(echoMode=QLineEdit.Password)
        self.model = QComboBox(editable=True)
        f.addRow("URL", self.url)
        f.addRow("API key", self.key)
        row = QHBoxLayout()
        row.addWidget(self.model, 1)
        row.addWidget(QPushButton("ดึงรายชื่อโมเดล", clicked=self.fetch_models))
        f.addRow("โมเดล", row)
        row = QHBoxLayout()
        row.addWidget(QPushButton("ทดสอบแปล", clicked=self.test))
        self.test_label = QLabel("", wordWrap=True)
        row.addWidget(self.test_label, 1)
        f.addRow(row)
        self.topic = QLineEdit(self.cfg["topic"], placeholderText="เช่น คอร์สกีตาร์โปร่ง; 击勾弦 = แฮมเมอร์ออน/พูลออฟ")
        f.addRow("หัวข้อ/คำศัพท์", self.topic)
        self.cookies = QComboBox()
        self.cookies.addItem("ไม่ใช้", "")
        for b in ("chrome", "edge", "firefox", "brave", "safari"):
            self.cookies.addItem(b, b)
        self.cookies.setCurrentIndex(max(0, self.cookies.findData(self.cfg["cookies_browser"])))
        f.addRow("ล็อกอินเว็บจาก (ลิงก์)", self.cookies)
        self.shown_provider = self.cfg["provider"]
        self.provider.setCurrentIndex(self.provider.findData(self.shown_provider))
        self.show_provider()
        self.provider.currentIndexChanged.connect(self.change_provider)
        return w

    def show_provider(self):
        p = self.cfg["providers"][self.shown_provider]
        self.url.setText(p["url"])
        self.key.setText(p["key"])
        self.model.clear()
        self.model.setEditText(p["model"])

    def store_provider(self):
        self.cfg["providers"][self.shown_provider] = {
            "url": self.url.text().strip(), "key": self.key.text().strip(), "model": self.model.currentText().strip()}

    def change_provider(self):
        self.store_provider()
        self.shown_provider = self.cfg["provider"] = self.provider.currentData()
        self.show_provider()

    def save(self):
        self.store_provider()
        self.cfg["topic"] = self.topic.text()
        self.cfg["cookies_browser"] = self.cookies.currentData()
        g = self.overlay.geometry()
        self.cfg["overlay_geometry"] = [g.x(), g.y(), g.width(), g.height()]
        config.save(self.cfg)

    def fetch_models(self):
        self.save()
        t = Translator(self.cfg)
        self.test_label.setText("กำลังดึงรายชื่อ…")

        def work():
            try:
                self.bus.models.emit(t.models(), "")
            except Exception as e:
                self.bus.models.emit([], str(e))
        threading.Thread(target=work, daemon=True).start()

    def on_models(self, names, error):
        self.test_label.setText(error or f"พบ {len(names)} โมเดล")
        if names:
            current = self.model.currentText()
            self.model.clear()
            self.model.addItems(names)
            self.model.setEditText(current)

    def test(self):
        self.save()
        try:
            t = Translator(self.cfg)
        except Exception as e:
            return self.test_label.setText(f"⚠ {e}")
        self.test_label.setText("กำลังแปล…")
        sample = {"zh": "今天我们来学习C和弦", "yue": "今日我哋學C和弦", "ja": "今日はCコードを練習します", "th": "วันนี้เราจะมาเรียนคอร์ด C กัน",
                  "ko": "오늘은 C 코드를 배워요"}.get(self.cfg["source_lang"], "Today we learn the C chord")

        def work():
            try:
                self.bus.tested.emit(f"{sample} → {t.translate([sample])[0]}")
            except Exception as e:
                self.bus.tested.emit(f"⚠ {e}")
        threading.Thread(target=work, daemon=True).start()

    def closeEvent(self, e):
        if self.worker and QMessageBox.question(self, "Angelia", "ยังแปลไฟล์ไม่เสร็จ ปิดเลยไหม?") != QMessageBox.Yes:
            return e.ignore()
        self.closing = True
        self.cancel_jobs()
        self.save()
        if self.live:
            self.live.stop()
        self.overlay.close()
        QApplication.quit()


def main():
    app = QApplication(sys.argv)
    app.setQuitOnLastWindowClosed(False)
    w = Main()
    w.show()
    sys.exit(app.exec())
