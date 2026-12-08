#!/usr/bin/env bash
# Build a native-Windows sparc64-elf cross toolchain (binutils + gcc, C only,
# with libgcc) from the official GNU tarballs.
#
# Run from an msys2 MINGW64 shell (or use build-toolchain.bat). The result is
# plain Windows exes, statically linked, usable from cmd/PowerShell/CMake/CLion
# without msys2 on PATH.
#
# Usage: tools/build-toolchain.sh [fetch|binutils|gcc|strip|all]   (default: all)
# Re-runnable: finished stages are skipped via stamp files in $WORK.
set -euo pipefail

BINUTILS_VERSION=2.47
GCC_VERSION=14.4.0
TARGET=sparc64-elf
PREFIX=/c/cross/sparc64-elf
JOBS=$(nproc)
MIRROR=https://ftpmirror.gnu.org/gnu        # tarballs (any GNU mirror)
SIGSRC=https://ftp.gnu.org/gnu              # signatures + keyring (canonical)
WORK=${WORK:-$HOME/sparc64-elf-build}

# MAKEINFO=true below: skip docs so texinfo is not needed.
# msys2 packages this needs (gcc, gmp etc. come in-tree via download_prerequisites):
PACMAN_PKGS="mingw-w64-x86_64-gcc make diffutils tar xz curl gnupg"

if [ "${MSYSTEM:-}" != MINGW64 ] && [ "${MSYSTEM:-}" != UCRT64 ]; then
    echo "Run this from an msys2 MINGW64 or UCRT64 shell (MSYSTEM=$MSYSTEM)" >&2
    exit 1
fi
if [ -z "${SKIP_PACMAN:-}" ]; then
    pacman -S --needed --noconfirm $PACMAN_PKGS
fi
tools="tar xz curl gpgv"
[ "${1:-all}" = fetch ] || tools="$tools gcc make cmp"
for t in $tools; do
    command -v $t >/dev/null || { echo "missing tool: $t (pacman -S $PACMAN_PKGS)" >&2; exit 1; }
done

export LDFLAGS="-static -static-libgcc -static-libstdc++"
export PATH="$PREFIX/bin:$PATH"
mkdir -p "$WORK"
cd "$WORK"

stamp() { [ -f "$WORK/.done-$1" ]; }
mark()  { touch "$WORK/.done-$1"; }

fetch_one() {   # $1 = path under gnu/, e.g. gcc/gcc-14.4.0/gcc-14.4.0.tar.xz
    local f=${1##*/}
    if [ ! -f "$f" ]; then
        curl -fL --retry 4 -C - -o "$f.part" "$MIRROR/$1"
        mv -f "$f.part" "$f"
    fi
    [ -f "$f.sig" ] || curl -fsSL --retry 4 -o "$f.sig" "$SIGSRC/$1.sig"
    gpgv --keyring ./gnu-keyring.gpg "$f.sig" "$f"
}

do_fetch() {
    stamp fetch && return
    [ -f gnu-keyring.gpg ] || curl -fsSL --retry 4 -o gnu-keyring.gpg "$SIGSRC/gnu-keyring.gpg"
    fetch_one binutils/binutils-$BINUTILS_VERSION.tar.xz
    fetch_one gcc/gcc-$GCC_VERSION/gcc-$GCC_VERSION.tar.xz
    [ -d binutils-$BINUTILS_VERSION ] || tar xf binutils-$BINUTILS_VERSION.tar.xz
    [ -d gcc-$GCC_VERSION ]           || tar xf gcc-$GCC_VERSION.tar.xz
    # in-tree gmp/mpfr/mpc/isl so they link statically
    (cd gcc-$GCC_VERSION && ./contrib/download_prerequisites)
    mark fetch
}

do_binutils() {
    stamp binutils && return
    rm -rf build-binutils && mkdir build-binutils && cd build-binutils
    ../binutils-$BINUTILS_VERSION/configure --target=$TARGET --prefix="$PREFIX" \
        --disable-nls --disable-werror --disable-multilib --disable-gdb \
        --disable-gprofng --without-zstd --without-debuginfod
    make -j"$JOBS" MAKEINFO=true
    make install MAKEINFO=true
    cd "$WORK"; mark binutils
}

do_gcc() {
    stamp gcc && return
    rm -rf build-gcc && mkdir build-gcc && cd build-gcc
    ../gcc-$GCC_VERSION/configure --target=$TARGET --prefix="$PREFIX" \
        --enable-languages=c --without-headers --disable-nls --disable-threads \
        --disable-shared --disable-libssp --disable-multilib --disable-libquadmath \
        --disable-libgomp --disable-libatomic --without-zstd
    make -j"$JOBS" MAKEINFO=true all-gcc all-target-libgcc
    make MAKEINFO=true install-gcc install-target-libgcc
    cd "$WORK"; mark gcc
}

do_strip() {
    find "$PREFIX" -name '*.exe' -exec strip --strip-unneeded {} + 2>/dev/null || true
    # target libraries: strip debug info only, with the cross strip
    find "$PREFIX/lib/gcc" -name '*.a' -exec $TARGET-strip --strip-debug {} + 2>/dev/null || true
    rm -rf "$PREFIX/share/info" "$PREFIX/share/man"
}

case "${1:-all}" in
    fetch)    do_fetch ;;
    binutils) do_fetch; do_binutils ;;
    gcc)      do_fetch; do_binutils; do_gcc ;;
    strip)    do_strip ;;
    all)      do_fetch; do_binutils; do_gcc; do_strip
              "$PREFIX/bin/$TARGET-gcc" --version | head -1 ;;
    *) echo "usage: $0 [fetch|binutils|gcc|strip|all]" >&2; exit 2 ;;
esac
