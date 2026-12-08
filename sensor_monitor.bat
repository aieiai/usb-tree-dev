@echo off
setlocal
cd /d "%~dp0"
set PORT=8002

where python >nul 2>nul
if errorlevel 1 (
  echo Python not found. Serve this folder over http://localhost manually.
  pause
  exit /b 1
)

start "sensor-monitor-server" /min cmd /c "python -m http.server %PORT% --bind 127.0.0.1"
timeout /t 1 /nobreak >nul
start "" "http://localhost:%PORT%/web/sensor-monitor/index.html"
exit /b 0
