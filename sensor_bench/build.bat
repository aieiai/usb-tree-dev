@echo off
rem Build sensor_bench with MinGW g++ (links winusb / cfgmgr32).
rem
rem __USE_MINGW_ANSI_STDIO=1 makes MinGW use its own printf so %zu / %llu
rem work correctly (msvcrt's printf does not support %zu).
setlocal
cd /d "%~dp0"

set CXX=g++
if exist "D:\Program Files\msys64\mingw64\bin\g++.exe" set CXX="D:\Program Files\msys64\mingw64\bin\g++.exe"

%CXX% -std=c++17 -O2 -Wall -Wextra ^
    -D_WIN32_WINNT=0x0601 -DWIN32_LEAN_AND_MEAN -D__USE_MINGW_ANSI_STDIO=1 ^
    main.cpp -o sensor_bench.exe -lwinusb -lcfgmgr32

if errorlevel 1 (
    echo.
    echo Build failed.
    exit /b 1
)

echo.
echo Build OK: sensor_bench.exe
echo Run:    sensor_bench.exe --help
