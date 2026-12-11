@echo off
setlocal
cd /d "%~dp0"
if not defined MSYS2 set "MSYS2=C:\msys64"
call "%MSYS2%\msys2_shell.cmd" -mingw64 -defterm -no-start -here -c "./build-toolchain.sh %*"
