#!/bin/sh
set -e
cd "$(dirname "$0")"
if [ -z "$GDB" ]; then
    for g in toolchain/sparc64-elf/bin/sparc64-elf-gdb gdb-multiarch; do
        if command -v "$g" >/dev/null 2>&1; then GDB=$g; break; fi
    done
fi
[ -n "$GDB" ] || { echo "debug.sh: no gdb: run tools/build-toolchain.sh, or set GDB" >&2; exit 1; }
QEMU=${QEMU:-qemu-system-sparc64}

./build.sh
"$QEMU" -M sun4u -m 256 -display none -monitor none -no-reboot \
    -serial telnet:127.0.0.1:4444,server=on,wait=off \
    -kernel build/kernel.elf -s -S </dev/null &
qemu=$!
trap 'kill $qemu 2>/dev/null' EXIT INT TERM
sleep 1
"$GDB" -q -iex "set auto-load local-gdbinit off" -x .gdbinit \
    -ex "file build/kernel.elf" -ex "target remote localhost:1234"
