# Build: python -m PyInstaller packaging/angelia.spec   ->  dist/Angelia/
from PyInstaller.utils.hooks import collect_all, collect_data_files

datas, binaries, hidden = [], [], []
for pkg in ("sherpa_onnx", "rapidocr", "imageio_ffmpeg", "yt_dlp_ejs"):
    d, b, h = collect_all(pkg)
    datas += d
    binaries += b
    hidden += h
datas += collect_data_files("soundcard", includes=["*.h"])  # C headers it reads at import

a = Analysis(["launch.py"], pathex=[".."], datas=datas, binaries=binaries,
             hiddenimports=hidden + ["soundcard", "mss", "yt_dlp"], excludes=["tkinter", "pytest"])
exe = EXE(PYZ(a.pure), a.scripts, exclude_binaries=True, name="Angelia", console=False)
COLLECT(exe, a.binaries, a.datas, name="Angelia")
