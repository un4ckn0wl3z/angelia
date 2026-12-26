# Angelia

แปลเสียงและซับบนจอแบบ realtime และแปลไฟล์วิดีโอ offline ด้วย LLM ที่เลือกเอง (Ollama ในเครื่อง, Ollama Cloud หรือ API ที่เข้ากับ OpenAI)

*Realtime subtitle translator for anything playing on your computer. Named after Angelia, Greek goddess of messages and daughter of Hermes.*

ใช้กับโปรแกรมอะไรก็ได้: browser, แอป Bilibili, VLC, เกม

| สถานการณ์ | ใช้แท็บ | ทำงานอย่างไร |
|---|---|---|
| คลิปไม่มีซับ | ดูสด → ฟังเสียง | ฟังเสียงที่เครื่องกำลังเล่น → ถอดเป็นข้อความ → แปล |
| คลิปเปิดซับได้ / ซับฝังในภาพ / เกม | ดูสด → อ่านซับบนจอ | ลากกรอบครอบซับ → OCR → แปล |
| ไฟล์ offline หรือลิงก์ | ไฟล์ / ลิงก์ | มีซับก็แปลจากซับ ไม่มีก็ถอดจากเสียง → ได้ `.th.srt` |

## ภาษา

**แปลจาก:** จีน กวางตุ้ง อังกฤษ ญี่ปุ่น เกาหลี ไทย เวียดนาม อินโดนีเซีย มาเลย์ ฮินดี อาหรับ รัสเซีย ยูเครน ฝรั่งเศส เยอรมัน สเปน โปรตุเกส อิตาลี ดัตช์ โปแลนด์ ตุรกี หรือตรวจอัตโนมัติ
**แปลเป็น:** ทุกภาษาข้างต้น ยกเว้นกวางตุ้ง และมีจีนตัวเต็มเพิ่ม

- จีน กวางตุ้ง อังกฤษ ญี่ปุ่น เกาหลี ถอดเสียงด้วย SenseVoice (เร็ว) ภาษาอื่นและ "ตรวจอัตโนมัติ" ใช้ Whisper small (ช้ากว่า) ถ้ารู้ภาษาควรเลือกเอง
- "ตรวจอัตโนมัติ" อ่านซับบนจอได้เฉพาะจีน ญี่ปุ่น และอักษรละติน และถ้าเป็นลิงก์จะถอดจากเสียงเสมอ

## ติดตั้ง

**Windows:** โหลด `Angelia-windows-x64.zip` จากหน้า Releases แตกไฟล์แล้วเปิด `Angelia.exe` (ตัวโปรแกรมไม่ได้ code sign ถ้า Windows SmartScreen เตือน ให้กด More info → Run anyway)

**จาก source (Windows / Linux / macOS):** ติดตั้ง [Python 3.10–3.13](https://www.python.org/downloads/) แล้วเปิด `run.bat` หรือ `./run.sh`

จากนั้นเลือกตัวแปลอย่างใดอย่างหนึ่ง

- **Ollama ในเครื่อง**: ติดตั้ง [Ollama](https://ollama.com/download) แล้วสั่ง `ollama pull gemma4:e4b` (6.6 GB; เครื่องเล็กใช้ `gemma4:e2b`, การ์ดจอแรงใช้ `gemma4:12b`)
- **Ollama Cloud**: สร้าง API key ที่ ollama.com แล้วใส่ในแท็บตั้งค่า
- **API อื่นที่เข้ากับ OpenAI**: ใส่ URL, key และชื่อโมเดล

แล้วไปที่แท็บตั้งค่า → **ดึงรายชื่อโมเดล** → เลือก → **ทดสอบแปล**
โมเดลถอดเสียงจะโหลดเองเมื่อใช้ครั้งแรก (SenseVoice 160 MB, Whisper 640 MB)

## เคล็ดลับ

- ช่อง **หัวข้อ/คำศัพท์** ช่วยให้แปลตรงขึ้น เช่น `คอร์สกีตาร์โปร่ง; 击勾弦 = แฮมเมอร์ออน/พูลออฟ`
- คลิปยาวที่จะดูซ้ำ ใช้แท็บไฟล์/ลิงก์ดีกว่าดูสด: ซับตรงเวลาและแปลโดยเห็นบริบทมากกว่า
- โหมดอ่านซับบนจอ: วางกล่องคำแปลนอกกรอบที่เลือกไว้
- Bilibili ให้ซับ AI เฉพาะคนที่ล็อกอิน: เลือก browser ที่ล็อกอินไว้ในช่อง "ล็อกอินเว็บจาก" (Chrome/Edge บน Windows มักอ่านคุกกี้ไม่ได้ ใช้ Firefox แทน) ถ้าไม่ได้ซับ โปรแกรมจะถอดจากเสียงให้
- จาก source สั่งผ่าน command line ได้: `run.bat clip.mp4` หรือ `./run.sh clip.mp4`

## ข้อจำกัด

- macOS ต้องลง [BlackHole](https://github.com/ExistentialAudio/BlackHole) แล้วเลือกเป็นแหล่งเสียง และต้องอนุญาต Screen Recording สำหรับ OCR
- Linux ต้องใช้ X11 (Wayland อ่านจอไม่ได้)
- อ่านซับเวียดนามบนจอยังสะกดผิดบ้าง
- เสียงดนตรีดังทับคำพูดจะทำให้ถอดเสียงผิดได้
- เลือก Ollama ในเครื่อง = ทุกอย่างอยู่ในเครื่อง; เลือก cloud = ส่งเฉพาะข้อความซับออกไป ไม่ส่งเสียงหรือภาพ
- API key เก็บเป็นข้อความธรรมดาใน `~/.angelia/settings.json`

## พัฒนา

```bash
pip install -r requirements.txt pytest pyinstaller
python -m pytest
python -m PyInstaller packaging/angelia.spec
```

ทำ release: push tag เช่น `v0.1.0` หรือสร้าง release บนเว็บ GitHub แล้ว GitHub Actions จะ test, build, ลองเปิด `.exe` จริง และแนบ zip ให้ใน release (push tag `v0.*` จะได้ pre-release)

โปรแกรมที่ build แล้วมี [FFmpeg](https://ffmpeg.org) (GPL) แยกเป็นไฟล์ของตัวเองรวมอยู่ด้วย
