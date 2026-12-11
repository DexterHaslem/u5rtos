#!/usr/bin/env python3
"""raw bootable disk image for obp: sun label, boot block, kernel.

  mkdisk.py -b build/bootblk.elf -o build/disk.img build/kernel.elf

sector 0 is a sun label (partition a and c = whole disk), sectors 1-15 the
boot block as an a.out, and the kernel's load image starts at sector 16.
dd it to the disk's first sector, then at ok: boot disk ide=poll
"""
import argparse
import struct
import sys

SECTOR = 512
KERNEL_SECTOR = 16
BOOT_BASE = 0x4000
BOOT_MAX = 15 * SECTOR             # a.out header + text, sectors 1-15
NHEAD, NSECT = 16, 32              # 256 KB cylinders
BOOTINFO_MAGIC = struct.pack(">I", 0x75356231)


def die(msg):
    sys.exit("mkdisk: " + msg)


def load_elf(path):
    """flatten an elf64 big-endian sparcv9 executable's PT_LOAD segments.
    returns (vaddr, data, memsz, entry)."""
    with open(path, "rb") as f:
        elf = f.read()
    if elf[:4] != b"\x7fELF" or elf[4] != 2 or elf[5] != 2:
        die(f"{path}: not a 64-bit big-endian elf")
    machine, = struct.unpack_from(">H", elf, 18)
    if machine != 43:
        die(f"{path}: not sparcv9 (e_machine {machine})")
    entry, phoff = struct.unpack_from(">QQ", elf, 24)
    phentsize, phnum = struct.unpack_from(">HH", elf, 54)
    segs = []
    for i in range(phnum):
        p_type, _, off, vaddr, _, filesz, memsz, _ = struct.unpack_from(
            ">IIQQQQQQ", elf, phoff + i * phentsize)
        if p_type == 1 and memsz:
            segs.append((vaddr, elf[off:off + filesz], memsz))
    if not segs:
        die(f"{path}: no PT_LOAD segment")
    base = min(s[0] for s in segs)
    top = max(s[0] + s[2] for s in segs)
    data = bytearray(max(s[0] + len(s[1]) for s in segs) - base)
    for vaddr, chunk, _ in segs:
        data[vaddr - base:vaddr - base + len(chunk)] = chunk
    if not base <= entry < top:
        die(f"{path}: entry {entry:#x} outside the image")
    return base, bytes(data), top - base, entry


def sun_label(total, ncyl):
    lab = bytearray(SECTOR)
    text = f"u5 boot disk cyl {ncyl} alt 0 hd {NHEAD} sec {NSECT}"
    lab[0:len(text)] = text.encode()
    struct.pack_into(">I8sH", lab, 128, 1, b"u5", 8)
    struct.pack_into(">HH", lab, 142, 2, 0)            # a: root
    struct.pack_into(">HH", lab, 142 + 2 * 4, 5, 0)    # c: backup (whole disk)
    struct.pack_into(">I", lab, 188, 0x600DDEEE)        # vtoc sanity
    struct.pack_into(">HHHHHHHHHH", lab, 420,
                     5400, ncyl, 0, 0, 0, 1, ncyl, 0, NHEAD, NSECT)
    struct.pack_into(">II", lab, 444, 0, total)         # a
    struct.pack_into(">II", lab, 444 + 2 * 8, 0, total)  # c
    struct.pack_into(">H", lab, 508, 0xDABE)
    csum = 0
    for i in range(0, 510, 2):
        csum ^= struct.unpack_from(">H", lab, i)[0]
    struct.pack_into(">H", lab, 510, csum)
    return lab


def parse_size(s):
    mult = {"k": 1 << 10, "m": 1 << 20, "g": 1 << 30}.get(s[-1:].lower())
    return int(s[:-1]) * mult if mult else int(s)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("kernel", help="kernel elf (kernel.elf or kernel.net)")
    ap.add_argument("-b", "--bootblk", required=True, help="bootblk.elf")
    ap.add_argument("-o", "--output", default="disk.img")
    ap.add_argument("-s", "--size", type=parse_size, default=0,
                    help="minimum image size, e.g. 8M (default: just fits)")
    args = ap.parse_args()

    bvaddr, boot, bmemsz, bentry = load_elf(args.bootblk)
    if bvaddr != BOOT_BASE or bentry != BOOT_BASE:
        die(f"bootblk must be linked and enter at {BOOT_BASE:#x}")
    boot = bytearray(boot.ljust(bmemsz, b"\0"))
    aout = struct.pack(">8I", 0x01030107, len(boot), 0, 0, 0, BOOT_BASE, 0, 0)
    if len(aout) + len(boot) > BOOT_MAX:
        die(f"bootblk is {len(aout) + len(boot)} bytes, max {BOOT_MAX}")

    kvaddr, kdata, kmemsz, kentry = load_elf(args.kernel)
    at = boot.find(BOOTINFO_MAGIC)
    if at < 0 or boot.find(BOOTINFO_MAGIC, at + 1) >= 0:
        die("bootblk: bootinfo magic missing or not unique")
    struct.pack_into(">IIQQQQ", boot, at, 0x75356231, KERNEL_SECTOR,
                     kvaddr, len(kdata), kmemsz, kentry)

    ksectors = (len(kdata) + SECTOR - 1) // SECTOR
    cyl = NHEAD * NSECT
    total = max(KERNEL_SECTOR + ksectors, (args.size + SECTOR - 1) // SECTOR)
    ncyl = (total + cyl - 1) // cyl
    total = ncyl * cyl

    img = bytearray(total * SECTOR)
    img[0:SECTOR] = sun_label(total, ncyl)
    img[SECTOR:SECTOR + len(aout) + len(boot)] = aout + boot
    img[KERNEL_SECTOR * SECTOR:KERNEL_SECTOR * SECTOR + len(kdata)] = kdata
    with open(args.output, "wb") as f:
        f.write(img)
    print(f"mkdisk: {args.output}: {total * SECTOR // 1024} KB, kernel "
          f"{len(kdata) // 1024} KB at {kvaddr:#x} (sector {KERNEL_SECTOR}), "
          f"bootblk {len(aout) + len(boot)} bytes")


if __name__ == "__main__":
    main()
