@echo off
setlocal

set SCRIPT_DIR=%~dp0
call "C:\Program Files (x86)\Microsoft Visual Studio\2019\Professional\VC\Auxiliary\Build\vcvarsall.bat" x64
if errorlevel 1 exit /b 1

pushd "%SCRIPT_DIR%"
if not exist "..\dist" mkdir "..\dist"

cl /nologo /utf-8 /W4 /WX /O2 /MT /EHsc /DUNICODE /D_UNICODE /c UefiDemoApp.cpp
if errorlevel 1 (
    popd
    exit /b 1
)

link /nologo ^
    /SUBSYSTEM:WINDOWS ^
    /DYNAMICBASE ^
    /NXCOMPAT ^
    /MANIFEST:EMBED ^
    /MANIFESTINPUT:UefiDemoApp.manifest ^
    /OUT:..\dist\UefiDemoApp.exe ^
    UefiDemoApp.obj ^
    d2d1.lib ^
    dwrite.lib ^
    dwmapi.lib ^
    advapi32.lib ^
    shell32.lib ^
    user32.lib ^
    gdi32.lib ^
    kernel32.lib
if errorlevel 1 (
    popd
    exit /b 1
)

del /Q UefiDemoApp.obj 2>nul

echo.
echo === Build Succeeded: ..\dist\UefiDemoApp.exe ===
for %%F in ("..\dist\UefiDemoApp.exe") do echo Size: %%~zF bytes
dumpbin /DEPENDENTS ..\dist\UefiDemoApp.exe

popd
endlocal
