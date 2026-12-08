@echo off
rem Builds the sparc64-elf cross toolchain into C:\cross\sparc64-elf via msys2 MINGW64.
rem Args are passed through: build-toolchain.bat [fetch|binutils|gcc|strip|all]
setlocal
cd /d "%~dp0"
call C:\msys64\msys2_shell.cmd -mingw64 -defterm -no-start -here -c "./build-toolchain.sh %*"
