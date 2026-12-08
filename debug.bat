@echo off
setlocal
cd /d "%~dp0"
if not defined GDB set "GDB=%LOCALAPPDATA%\Programs\CLion\bin\gdb\win\x64\bin\gdb.exe"

call build.bat || exit /b 1

rem QEMU gets its own window (the QEMU monitor). It starts paused with a GDB
rem stub on localhost:1234; the serial console is telnet localhost:4444.
start "u5 qemu" cmake --build --preset debug --target debug
"%GDB%" -q -iex "set auto-load local-gdbinit off" -x .gdbinit -ex "file build/kernel.elf" -ex "target remote localhost:1234"
