#!/bin/sh
set -e
cd "$(dirname "$0")"
./build.sh
if [ $# -eq 0 ]; then
    exec cmake --build --preset debug --target run
fi
[ $# -le 4 ] || { echo "run.sh: at most four disks" >&2; exit 1; }
QEMU=${QEMU:-qemu-system-sparc64}
n=0
for f in "$@"; do
    [ -e "$f" ] || { echo "run.sh: no such file: $f" >&2; exit 1; }
    abs=$(cd "$(dirname "$f")" && pwd)/$(basename "$f")
    set -- "$@" -drive "file=$abs,format=raw,if=ide,index=$n"
    n=$((n + 1))
done
shift $n
exec "$QEMU" -M sun4u -m 256 -nographic -no-reboot -kernel build/kernel.elf "$@"
