@echo off
rem One-click build wrapper (keeps double-click usage simple).
rem Options are forwarded to tools\build.ps1, e.g.  build.bat -Config Debug -Clean
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\build.ps1" %*
if errorlevel 1 (
    echo.
    echo [build] FAILED - see the messages above.
    pause
)
