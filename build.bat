@echo off
setlocal
cd /d "%~dp0"
cmake --preset debug || exit /b 1
cmake --build --preset debug || exit /b 1
