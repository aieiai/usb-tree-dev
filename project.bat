@echo off
setlocal
cd /d "%~dp0"

rem Locate the generated SEGGER Embedded Studio project
set "PROJ="
for %%f in ("%~dp0build\segger_embedded_studio\*.emProject") do (
    if not defined PROJ set "PROJ=%%~ff"
)
if not defined PROJ (
    echo SES project not found: build\segger_embedded_studio\*.emProject
    echo Generate it first: python script\build.py
    pause
    exit /b 1
)

rem Locate emStudio.exe: env var > PATH > registry > default install dirs
set "EMSTUDIO="
if defined SEGGER_STUDIO_PATH if exist "%SEGGER_STUDIO_PATH%\bin\emStudio.exe" set "EMSTUDIO=%SEGGER_STUDIO_PATH%\bin\emStudio.exe"
if not defined EMSTUDIO for /f "delims=" %%i in ('where emStudio.exe 2^>nul') do if not defined EMSTUDIO set "EMSTUDIO=%%i"
if not defined EMSTUDIO (
    for /f "tokens=2,*" %%a in ('reg query "HKLM\SOFTWARE\SEGGER\SEGGER Embedded Studio\Installer" /s /v DestDir 2^>nul ^| findstr /i "REG_SZ"') do (
        if not defined EMSTUDIO if exist "%%b\bin\emStudio.exe" set "EMSTUDIO=%%b\bin\emStudio.exe"
    )
)
if not defined EMSTUDIO (
    for %%d in (C D E F G) do (
        if not defined EMSTUDIO if exist "%%d:\Program Files\SEGGER" (
            for /d %%v in ("%%d:\Program Files\SEGGER\SEGGER Embedded Studio*") do (
                if not defined EMSTUDIO if exist "%%v\bin\emStudio.exe" set "EMSTUDIO=%%v\bin\emStudio.exe"
            )
        )
    )
)
if not defined EMSTUDIO (
    echo SEGGER Embedded Studio not found.
    echo Install it, or set SEGGER_STUDIO_PATH to the SES install directory.
    pause
    exit /b 1
)

echo Opening SES project: %PROJ%
start "" "%EMSTUDIO%" "%PROJ%"
exit /b 0
