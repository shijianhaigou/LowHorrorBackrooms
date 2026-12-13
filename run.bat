@echo off
rem LowHorrorBackrooms 一键启动脚本（双击可用）
cd /d "%~dp0"
if not exist "build\LowHorrorBackrooms.exe" (
    echo [run] executable not found, building first...
    call build.bat
    if errorlevel 1 (
        echo [run] build failed.
        pause
        exit /b 1
    )
)
echo [run] starting LowHorrorBackrooms ...
start "" "build\LowHorrorBackrooms.exe"
