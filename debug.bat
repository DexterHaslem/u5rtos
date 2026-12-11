@echo off
setlocal
cd /d "%~dp0"
rem gdb: %gdb%, else the one tools\build-toolchain.bat builds, else clion's.
if not defined GDB if exist "toolchain\sparc64-elf\bin\sparc64-elf-gdb.exe" set "GDB=%~dp0toolchain\sparc64-elf\bin\sparc64-elf-gdb.exe"
if not defined GDB set "GDB=%LOCALAPPDATA%\Programs\CLion\bin\gdb\win\x64\bin\gdb.exe"

call build.bat || exit /b 1

start "u5 qemu" cmake --build --preset debug --target debug
"%GDB%" -q -iex "set auto-load local-gdbinit off" -x .gdbinit -ex "file build/kernel.elf" -ex "target remote localhost:1234"
