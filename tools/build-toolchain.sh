#!/usr/bin/env bash
set -euo pipefail

TARGET=sparc64-elf
BINUTILS_VERSION=2.47
GCC_VERSION=14.4.0
GDB_VERSION=18.1
BINUTILS_SHA256=154ab23b60070e8f27013c22977f1129425d67d1e8acd6e13010e617811e4cff
GCC_SHA256=752b6f567beac83159c77a7680b1316bdd784738bff9a9d070112c09da90f6d9
GDB_SHA256=cd9fc3fe2b47743840e42c1592d3d87f8302eb18639c0b8b4ba0898002e2348f
MIRROR=${MIRROR:-https://ftpmirror.gnu.org/gnu}

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TOP=$ROOT/toolchain
DL=$TOP/downloads
BUILD=$TOP/build
PREFIX=$TOP/$TARGET
STAGE=${1:-all}

die() { echo "build-toolchain: $*" >&2; exit 1; }

case "$ROOT" in
    *' '*) die "the project path has a space in it, which gcc's build cannot handle: $ROOT" ;;
esac

HOST_OS=$(uname -s)
case "$HOST_OS" in
    MINGW*|MSYS*)
        HOST=msys
        case "${MSYSTEM:-}" in
            MINGW64|UCRT64) ;;
            *) die "run this from an msys2 MINGW64 or UCRT64 shell, not MSYSTEM=${MSYSTEM:-unset}" ;;
        esac
        PKGS="$MINGW_PACKAGE_PREFIX-gcc $MINGW_PACKAGE_PREFIX-expat make diffutils tar xz bzip2 curl m4"
        [ -n "${SKIP_PKGS:-}" ] || pacman -S --needed --noconfirm $PKGS
        export LDFLAGS="-static -static-libgcc -static-libstdc++"
        ;;
    Darwin)
        HOST=mac
        command -v clang >/dev/null || die "no clang: run xcode-select --install"
        command -v brew >/dev/null || die "Homebrew is needed for gmp/mpfr/libmpc: https://brew.sh"
        # gcc's in-tree gmp 6.2.1 is broken on apple silicon (it uses x18),
        # so use homebrew's libraries on both kinds of mac.
        [ -n "${SKIP_PKGS:-}" ] || brew install gmp mpfr libmpc
        GMP=$(brew --prefix gmp); MPFR=$(brew --prefix mpfr); MPC=$(brew --prefix libmpc)
        ;;
    Linux)
        HOST=linux
        export LDFLAGS="-static-libgcc -static-libstdc++"
        ;;
    *) die "unsupported host: $HOST_OS" ;;
esac

if [ -z "${JOBS:-}" ]; then
    JOBS=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
fi

need="curl tar bzip2"
[ $HOST = mac ] || need="$need xz"   # (macos tar reads .xz itself)
if [ "$STAGE" != fetch ] && [ "$STAGE" != clean ]; then
    need="$need make cmp"
    [ $HOST = mac ] || need="$need gcc g++ m4"   # (m4 for gmp)
fi
for t in $need; do
    command -v $t >/dev/null || die "missing tool: $t"
done

if command -v sha256sum >/dev/null; then
    sha256() { sha256sum "$1" | cut -d' ' -f1; }
else
    sha256() { shasum -a 256 "$1" | cut -d' ' -f1; }
fi

export PATH="$PREFIX/bin:$PATH"
mkdir -p "$DL" "$BUILD"

stamp() { [ -f "$PREFIX/.stamp-$1" ]; }
mark()  { mkdir -p "$PREFIX"; touch "$PREFIX/.stamp-$1"; }

fetch() {
    local f=$DL/${1##*/} sum
    if [ ! -f "$f" ]; then
        echo "downloading $MIRROR/$1"
        curl -fL --retry 4 -C - -o "$f.part" "$MIRROR/$1"
        mv -f "$f.part" "$f"
    fi
    sum=$(sha256 "$f")
    if [ "$sum" != "$2" ]; then
        mv -f "$f" "$f.bad"
        die "SHA-256 mismatch for ${f##*/} (moved to ${f##*/}.bad)
  expected $2
  got      $sum"
    fi
}

unpack() {
    [ -d "$BUILD/$1" ] || tar -C "$BUILD" -xf "$DL/$1.tar.xz"
}

src_binutils() {
    fetch binutils/binutils-$BINUTILS_VERSION.tar.xz $BINUTILS_SHA256
    [ "$STAGE" = fetch ] || unpack binutils-$BINUTILS_VERSION
}

src_gcc() {
    fetch gcc/gcc-$GCC_VERSION/gcc-$GCC_VERSION.tar.xz $GCC_SHA256
    [ "$STAGE" = fetch ] && [ $HOST = mac ] && return
    unpack gcc-$GCC_VERSION
    [ $HOST = mac ] && return
    (cd "$BUILD/gcc-$GCC_VERSION" && ./contrib/download_prerequisites --directory="$DL")
}

src_gdb() {
    fetch gdb/gdb-$GDB_VERSION.tar.xz $GDB_SHA256
    [ "$STAGE" = fetch ] || unpack gdb-$GDB_VERSION
}

fresh() { rm -rf "$BUILD/build-$1"; mkdir -p "$BUILD/build-$1"; cd "$BUILD/build-$1"; }

do_binutils() {
    stamp binutils-$BINUTILS_VERSION && return
    src_binutils
    fresh binutils
    ../binutils-$BINUTILS_VERSION/configure --target=$TARGET --prefix="$PREFIX" \
        --disable-nls --disable-werror --disable-multilib --disable-gdb \
        --disable-gprofng --disable-sim --without-zstd --without-debuginfod
    make -j"$JOBS" MAKEINFO=true
    make install MAKEINFO=true
    cd "$ROOT"; mark binutils-$BINUTILS_VERSION
}

do_gcc() {
    stamp gcc-$GCC_VERSION && return
    src_gcc
    local extra=
    [ $HOST = mac ] && extra="--with-gmp=$GMP --with-mpfr=$MPFR --with-mpc=$MPC --without-isl"
    fresh gcc
    ../gcc-$GCC_VERSION/configure --target=$TARGET --prefix="$PREFIX" \
        --enable-languages=c --without-headers --disable-nls --disable-threads \
        --disable-shared --disable-libssp --disable-multilib --disable-libquadmath \
        --disable-libgomp --disable-libatomic --without-zstd $extra
    make -j"$JOBS" MAKEINFO=true all-gcc all-target-libgcc
    make MAKEINFO=true install-gcc install-target-libgcc
    cd "$ROOT"; mark gcc-$GCC_VERSION
}

do_hostlibs() {
    [ -f "$BUILD/hostlibs/.done" ] && return
    [ -d "$BUILD/gcc-$GCC_VERSION" ] || STAGE=gcc src_gcc
    local gmp mpfr
    gmp=$(cd "$DL" && ls -d gmp-*/ | head -1); gmp=${gmp%/}
    mpfr=$(cd "$DL" && ls -d mpfr-*/ | head -1); mpfr=${mpfr%/}
    [ -n "$gmp" ] && [ -n "$mpfr" ] || die "gmp/mpfr sources missing from $DL"
    # these old configure scripts trip over c23, gcc 15's default.
    local cc="gcc -std=gnu17"
    fresh gmp
    # relative paths: mingw gcc cannot open the /c/... paths configure would
    # otherwise #include.
    "../../downloads/$gmp/configure" CC="$cc" --prefix="$BUILD/hostlibs" --disable-shared --enable-static
    make -j"$JOBS" MAKEINFO=true && make install MAKEINFO=true
    fresh mpfr
    "../../downloads/$mpfr/configure" CC="$cc" --prefix="$BUILD/hostlibs" --disable-shared --enable-static \
        --with-gmp="$BUILD/hostlibs"
    make -j"$JOBS" MAKEINFO=true && make install MAKEINFO=true
    cd "$ROOT"; touch "$BUILD/hostlibs/.done"
}

do_gdb() {
    stamp gdb-$GDB_VERSION && return
    src_gdb
    local libs extra=
    if [ $HOST = mac ]; then
        libs="--with-libgmp-prefix=$GMP --with-libmpfr-prefix=$MPFR"
    else
        do_hostlibs
        libs="--with-libgmp-prefix=$BUILD/hostlibs --with-libmpfr-prefix=$BUILD/hostlibs"
    fi
    [ $HOST = msys ] && extra=--disable-tui
    fresh gdb
    # the sparc*-linux targets are there for "set osabi gnu/linux" (.gdbinit):
    # gdb only uses its 64-bit sparc register layout through an os abi.
    # expat: qemu's gdb stub describes its registers in xml.
    ../gdb-$GDB_VERSION/configure --target=$TARGET --prefix="$PREFIX" \
        --enable-targets=sparc64-linux-gnu,sparc-linux-gnu \
        --disable-nls --disable-werror --disable-sim --disable-gprofng \
        --without-python --without-guile --with-expat --without-zstd \
        --without-lzma --without-debuginfod --without-babeltrace --without-intel-pt \
        --without-xxhash --disable-source-highlight $libs $extra
    make -j"$JOBS" MAKEINFO=true all-gdb
    make MAKEINFO=true install-gdb
    if [ $HOST = msys ]; then
        # gdb links through libtool, which drops -static, and a forced static
        # link clashes with msys2's termcap. ship the mingw dlls it uses
        # (gmp, mpfr, termcap, iconv, ...) next to it instead.
        ldd "$PREFIX/bin/$TARGET-gdb.exe" | awk -v p="$MINGW_PREFIX/" 'index($3, p) == 1 { print $3 }' |
        while read -r dll; do cp -f "$dll" "$PREFIX/bin/"; done
    fi
    cd "$ROOT"; mark gdb-$GDB_VERSION
}

do_strip() {
    # host programs. not on macos, where stripping breaks the code signature.
    if [ $HOST != mac ]; then
        find "$PREFIX/bin" "$PREFIX/libexec" "$PREFIX/$TARGET/bin" -type f 2>/dev/null |
        while read -r f; do strip --strip-unneeded "$f" 2>/dev/null || true; done
    fi
    find "$PREFIX/lib/gcc" -name '*.a' -exec $TARGET-strip --strip-debug {} + 2>/dev/null || true
    rm -rf "$PREFIX/share/info" "$PREFIX/share/man"
}

do_clean() {
    rm -rf "$BUILD"
    find "$DL" -mindepth 1 -maxdepth 1 -type d -exec rm -rf {} +
}

case "$STAGE" in
    fetch)    src_binutils; src_gcc; src_gdb ;;
    binutils) do_binutils ;;
    gcc)      do_binutils; do_gcc ;;
    gdb)      do_gdb ;;
    strip)    do_strip ;;
    clean)    do_clean ;;
    all)      do_binutils; do_gcc
              [ -n "${SKIP_GDB:-}" ] || do_gdb
              do_strip
              [ -n "${KEEP_BUILD:-}" ] || do_clean
              "$TARGET-gcc" --version | head -1
              [ -n "${SKIP_GDB:-}" ] || "$TARGET-gdb" --version | head -1
              echo "toolchain in $PREFIX" ;;
    *) die "usage: $0 [fetch|binutils|gcc|gdb|strip|clean|all]" ;;
esac
