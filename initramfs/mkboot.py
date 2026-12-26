#!/usr/bin/env python3
import os
import struct
import sys

def main():
    if len(sys.argv) != 5:
        sys.exit("usage: mkboot.py STOCK_BOOT RAMDISK OUT OUT16")
    stock, ramdisk, out, out16 = sys.argv[1:]
    data = open(stock, "rb").read()
    if len(data) < 64 or data[:8] != b"ANDROID!":
        sys.exit("stock image is not an Android boot image")
    page = struct.unpack_from("<I", data, 36)[0]
    kernel_size = struct.unpack_from("<I", data, 8)[0]
    if page not in (2048, 4096, 8192):
        sys.exit(f"unexpected page size {page}")
    if page + kernel_size > len(data):
        sys.exit(f"kernel_size {kernel_size} exceeds stock image ({len(data)} bytes)")
    header = bytearray(data[:page])
    kernel = data[page:page + kernel_size]
    rd = open(ramdisk, "rb").read()

    aligned = page + ((kernel_size + page - 1) // page) * page
    # MTK/stock boot images keep a small (512-byte) gap between the
    # page-aligned kernel end and the gzip ramdisk.  Preserve that gap;
    # putting the ramdisk directly at `aligned` makes LK boot the stock
    # kernel without loading the ramdisk (stuck at boot logo).
    stock_rd_off = None
    for i in range(aligned, min(len(data), aligned + 16 * page)):
        if data[i:i+3] == b"\x1f\x8b\x08":
            stock_rd_off = i
            break
    gap = bytearray(data[aligned:stock_rd_off]) if stock_rd_off is not None else bytearray()
    # MTK ROOTFS descriptor: magic(4), ramdisk_size(4), "ROOTFS", zeros.
    if len(gap) >= 8:
        struct.pack_into("<I", gap, 4, len(rd))

    blob = bytearray(header)
    blob += kernel
    blob += b"\0" * (aligned - (page + len(kernel)))
    blob += gap
    blob += rd
    blob += b"\0" * ((page - len(rd) % page) % page)
    struct.pack_into("<I", blob, 8, len(kernel))
    struct.pack_into("<I", blob, 16, len(gap) + len(rd))
    struct.pack_into("<I", blob, 24, 0)

    limit = 16 * 1024 * 1024
    if len(blob) > limit:
        sys.exit(f"boot image {len(blob)} bytes exceeds p8 16 MiB limit")
    if len(gap) + len(rd) >= 0xffffffff:
        sys.exit("ramdisk size does not fit the boot header")

    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    open(out, "wb").write(blob)
    with open(out16, "wb") as f:
        f.write(blob)
        f.write(b"\0" * (limit - len(blob)))
    print(f"image={len(blob)} ramdisk={len(rd)} page={page}")

if __name__ == "__main__":
    main()
