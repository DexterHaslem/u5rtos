#!/usr/bin/env python3
"""ustar install payload linked into the kernel (src/payload.S).

  mkpayload.py -o build/payload.tar userland/data/motd.txt build/hello.elf ...

every file goes in at the top level under its upper-cased 8.3 name. names that
aren't 8.3 or that collide after upper-casing fail the build. the output is
reproducible (sorted, mtime 0, owner 0) so the kernel only relinks when a file
changes, and it stops at the two zero end blocks (no 10 KB record padding).
"""
import argparse
import io
import os
import re
import sys
import tarfile
import zlib

NAME_83 = re.compile(r"^[A-Z0-9_\-~!#$%&'()@^`{}]{1,8}(\.[A-Z0-9_\-~!#$%&'()@^`{}]{1,3})?$")


def die(msg):
    sys.exit("mkpayload: " + msg)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("files", nargs="*")
    ap.add_argument("-o", "--output", required=True)
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="list files with the crc32 the shell's payload -c shows")
    args = ap.parse_args()

    entries = {}
    for path in args.files:
        name = os.path.basename(path).upper()
        if not NAME_83.match(name):
            die(f"{path}: {name} is not an 8.3 name")
        if name in entries:
            die(f"{path}: {name} is already in the payload ({entries[name]})")
        entries[name] = path

    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for name in sorted(entries):
            with open(entries[name], "rb") as f:
                data = f.read()
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mode = 0o644
            info.mtime = 0
            info.uname = info.gname = ""
            tar.addfile(info, io.BytesIO(data))
        end = tar.offset
    out = buf.getvalue()[:end] + bytes(1024)

    try:
        with open(args.output, "rb") as f:
            if f.read() == out:
                return                  # unchanged: keep the timestamp
    except FileNotFoundError:
        pass
    with open(args.output, "wb") as f:
        f.write(out)
    print(f"mkpayload: {args.output}: {len(entries)} files, {len(out) // 1024} KB")
    if args.verbose:
        for name in sorted(entries):
            with open(entries[name], "rb") as f:
                data = f.read()
            print(f"  {name:12} {len(data):8}  crc {zlib.crc32(data):08x}")


if __name__ == "__main__":
    main()
