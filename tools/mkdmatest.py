#!/usr/bin/env python3
"""1 MB raw disk image whose sector 0 holds dmatest's pattern
(byte i = i * 7 + 3), for: qemu ... -drive file=dmatest.img,format=raw,if=ide,index=0"""
import sys

out = sys.argv[1] if len(sys.argv) > 1 else "dmatest.img"
sector = bytes((i * 7 + 3) & 0xff for i in range(512))
with open(out, "wb") as f:
    f.write(sector + bytes(1024 * 1024 - 512))
print("wrote", out)
