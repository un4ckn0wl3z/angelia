@echo off
chcp 65001 >nul
cd /d "%~dp0"
if not exist .venv\ready (
  py -3 -m venv .venv || (echo Install Python 3.10-3.13 from python.org first & pause & exit /b 1)
  .venv\Scripts\python -m pip install -r requirements.txt || (pause & exit /b 1)
  echo ok> .venv\ready
)
.venv\Scripts\python -X utf8 -m angelia %*
if errorlevel 1 pause
