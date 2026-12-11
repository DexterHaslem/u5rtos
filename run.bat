@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"
call build.bat || exit /b 1
if "%~1"=="" (
    cmake --build --preset debug --target run
    exit /b
)
if not defined QEMU set "QEMU=C:\Program Files\qemu\qemu-system-sparc64.exe"
set "DRIVES="
set /a N=0
for %%f in (%*) do (
    if !N! geq 4 (
        echo run.bat: at most four disks
        exit /b 1
    )
    if not exist "%%~f" (
        echo run.bat: no such file: %%~f
        exit /b 1
    )
    set DRIVES=!DRIVES! -drive "file=%%~ff,format=raw,if=ide,index=!N!"
    set /a N+=1
)
"%QEMU%" -M sun4u -m 256 -nographic -no-reboot -kernel build\kernel.elf !DRIVES!
