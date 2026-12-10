@echo off
rem Double-click to run. Default: 10 seconds at 8000 Hz.
rem With args:  run.bat -f 4000 -t 20   (args are passed through as-is)
setlocal
cd /d "%~dp0"

if not exist sensor_bench.exe (
    echo.
    echo sensor_bench.exe not found. Run build.bat first.
    echo.
    pause
    exit /b 1
)

echo ================================================================
echo   sensor_bench  -  CC sensor report benchmark (native WinUSB)
echo ================================================================
echo   Close the browser sensor-monitor tab before running,
echo   otherwise the CC interface stays busy and cannot be opened.
echo ================================================================
echo.

sensor_bench.exe %*
set RC=%ERRORLEVEL%

echo.
echo (exit code %RC%)
pause
exit /b %RC%
