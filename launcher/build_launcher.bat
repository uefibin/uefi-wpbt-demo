@echo off
setlocal

set SCRIPT_DIR=%~dp0
call "C:\Program Files (x86)\Microsoft Visual Studio\2019\Professional\VC\Auxiliary\Build\vcvarsall.bat" x64
if errorlevel 1 exit /b 1

pushd "%SCRIPT_DIR%"

cl /nologo /utf-8 /W4 /WX /Os /MT /DUNICODE /D_UNICODE /c WpbtLauncher.c
if errorlevel 1 (
    popd
    exit /b 1
)

link /nologo ^
    /SUBSYSTEM:WINDOWS ^
    /DYNAMICBASE ^
    /NXCOMPAT ^
    /OPT:REF ^
    /OPT:ICF ^
    /OUT:WpbtLauncher.exe ^
    WpbtLauncher.obj ^
    winhttp.lib ^
    advapi32.lib ^
    shell32.lib ^
    kernel32.lib
if errorlevel 1 (
    popd
    exit /b 1
)

del /Q WpbtLauncher.obj 2>nul

echo.
echo === Build Succeeded: %SCRIPT_DIR%WpbtLauncher.exe ===
for %%F in ("%SCRIPT_DIR%WpbtLauncher.exe") do echo Size: %%~zF bytes
dumpbin /DEPENDENTS WpbtLauncher.exe

popd
endlocal
