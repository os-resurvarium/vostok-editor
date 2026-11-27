@echo off
rem Survarium 0.69d with the 0.47 look (build.py made this folder). Test copy only: local test server (127.0.0.1) and its own settings profile, never the live server.
if not exist "%~dp0game\binaries\x64\survarium.exe" (
    echo This is the template. Start play_047look.bat in the test copy ^(made by build.py^) instead.
    pause
    exit /b 1
)
set SERVER_IP=127.0.0.1
set LANGUAGE=english
for /f %%L in ('powershell -NoProfile -Command "$l = 'english','russian','ukrainian','german','polish','french','spanish','chinese','portuguese','turkish'; if ((Get-Content -Raw -Encoding Unicode '%~dp0launcher.cfg' -ErrorAction Ignore) -match 'language\s+(\d+)') { $l[[int]$matches[1]] }"') do set LANGUAGE=%%L
cd /d "%~dp0game\binaries\x64"
survarium.exe -product_name=Survarium-047look -server=%SERVER_IP%:65000 -localization=%LANGUAGE% -bugtrap_crash_marker -log_to_stdout -log_verbosity=info > "%~dp0game_log.txt" 2>&1
