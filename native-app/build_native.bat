@echo off
setlocal

set SCRIPT_DIR=%~dp0
set PY_EXE=D:\001-MySpace\002-Software\BuildTools\Python38\python.exe
if not exist "%PY_EXE%" set PY_EXE=python

if exist "%SCRIPT_DIR%..\launcher\build_launcher.bat" (
    call "%SCRIPT_DIR%..\launcher\build_launcher.bat"
    if errorlevel 1 exit /b 1
    set LAUNCHER_EXE=%SCRIPT_DIR%..\launcher\WpbtLauncher.exe
) else (
    call "%SCRIPT_DIR%build_launcher.bat"
    if errorlevel 1 exit /b 1
    set LAUNCHER_EXE=%SCRIPT_DIR%WpbtLauncher.exe
)

"%PY_EXE%" "%SCRIPT_DIR%embed_launcher.py" "%LAUNCHER_EXE%" "%SCRIPT_DIR%EmbeddedLauncher.h"
if errorlevel 1 exit /b 1

call "C:\Program Files (x86)\Microsoft Visual Studio\2019\Professional\VC\Auxiliary\Build\vcvarsall.bat" x64
if errorlevel 1 exit /b 1

pushd "%SCRIPT_DIR%"

cl /nologo /utf-8 /W4 /WX /O2 /GS- /Oi- /Zc:wchar_t /DUNICODE /D_UNICODE /c WpbtNativeApp.c
if errorlevel 1 (
    popd
    exit /b 1
)

link /nologo ^
    /SUBSYSTEM:NATIVE ^
    /ENTRY:NtProcessStartup ^
    /NODEFAULTLIB ^
    /MANIFEST:NO ^
    /DYNAMICBASE ^
    /NXCOMPAT ^
    /INTEGRITYCHECK ^
    /RELEASE ^
    /OUT:WpbtNativeApp.exe ^
    WpbtNativeApp.obj ^
    ntdll.lib
if errorlevel 1 (
    popd
    exit /b 1
)

del /Q WpbtNativeApp.obj 2>nul

if exist "%SCRIPT_DIR%WpbtTestCert.pfx" (
    echo === Signing WpbtNativeApp.exe with WpbtTestCert.pfx ===
    signtool sign /fd SHA256 /ph /f "%SCRIPT_DIR%WpbtTestCert.pfx" /p wpbt1234 /v WpbtNativeApp.exe
    if errorlevel 1 (
        popd
        exit /b 1
    )
)

echo.
echo === Build Succeeded: %SCRIPT_DIR%WpbtNativeApp.exe ===
for %%F in ("%SCRIPT_DIR%WpbtNativeApp.exe") do echo Size: %%~zF bytes
dumpbin /HEADERS WpbtNativeApp.exe | findstr /I "machine subsystem characteristics"
dumpbin /IMPORTS WpbtNativeApp.exe | findstr /I ".dll Nt Rtl"

popd
endlocal
