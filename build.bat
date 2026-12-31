@echo off
rem Builds build\ContentFolder.dll (64-bit) with Visual Studio's C++ compiler.   build.bat test   also builds and runs the test.
setlocal
set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
if not defined VS echo Visual Studio's C++ tools aren't installed.& exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
rc /nologo /fo build\version.res src\version.rc || exit /b 1
cl /nologo /LD /O2 /MT /EHsc /std:c++17 /W4 /WX /utf-8 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS src\plugin.cpp build\version.res /Fo:build\ /Fe:build\ContentFolder.dll /link user32.lib || exit /b 1
if /i not "%~1"=="test" exit /b 0
cl /nologo /O2 /MT /EHsc /std:c++17 /W4 /utf-8 /D_CRT_SECURE_NO_WARNINGS /Isrc test\host.cpp /Fo:build\ /Fe:build\host.exe || exit /b 1
exit /b 0
