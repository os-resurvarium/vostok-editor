@echo off
rem build.bat [preset] [cmake options]: preset dev (default), release, check or package; e.g. build.bat dev -DVOSTOK_VORBIS=OFF
rem Output: build\<preset>\bin. vcvars64 also puts Visual Studio's CMake and Ninja on the PATH.
setlocal
set "HERE=%~dp0"
rem The first word is the preset, the rest goes to cmake unchanged (cmd's %1, %2 ... would split -DNAME=VALUE at the "=").
set "PRESET=dev"
set "OPTIONS="
set "ARGUMENTS=%*"
if defined ARGUMENTS for /f "tokens=1,* delims= " %%a in ("%ARGUMENTS%") do (
    set "PRESET=%%a"
    set "OPTIONS=%%b"
)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS ( echo no Visual Studio C++ tools found & exit /b 1 )
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1
where cmake >nul 2>&1 || ( echo CMake not found: install Visual Studio's "C++ CMake tools for Windows" & exit /b 1 )
cd /d "%HERE%"
cmake --preset %PRESET% %OPTIONS% || exit /b 1
cmake --build --preset %PRESET%
exit /b %ERRORLEVEL%
