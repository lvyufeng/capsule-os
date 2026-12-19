#!/usr/bin/env python3
"""Build the RAM-only ZL1 USB probe. Does not access any device."""
import argparse
import gzip
import hashlib
from pathlib import Path
import struct

PAGE = 4096
CMDLINE = (b"rdinit=/init panic=12 maxcpus=1 mem=768M loglevel=7 "
           b"clk_ignore_unused pd_ignore_unused regulator_ignore_unused "
           b"fw_devlink=permissive")


def pad(data, alignment):
    return data + bytes(-len(data) % alignment)


def initrd(binary):
    if binary[:6] != b"\x7fELF\x02\x01" or binary[18:20] != b"\xb7\0":
        raise ValueError("Expected a little-endian ELF64 AArch64 executable")
    records = []
    for ino, (name, mode, body, major, minor) in enumerate([
        ("dev", 0o40755, b"", 0, 0),
        ("proc", 0o40555, b"", 0, 0),
        ("sys", 0o40555, b"", 0, 0),
        ("dev/console", 0o20600, b"", 5, 1),
        ("init", 0o100755, binary, 0, 0),
        ("TRAILER!!!", 0, b"", 0, 0),
    ], 1):
        fields = (ino, mode, 0, 0, 2 if mode >> 12 == 4 else 1, 0,
                  len(body), 0, 0, major, minor, len(name) + 1, 0)
        head = "070701" + "".join(f"{field:08x}" for field in fields)
        records.append(pad((head + name).encode("ascii") + b"\0", 4) + pad(body, 4))
    return gzip.compress(pad(b"".join(records), 512), mtime=0)


def pack(kernel, dtb, init, out):
    image, tree = kernel.read_bytes(), dtb.read_bytes()
    if image[56:60] != b"ARM\x64" or struct.unpack_from(">II", tree) != (0xd00dfeed, len(tree)):
        raise ValueError("Expected raw arm64 Image and one flattened device tree")
    footprint, = struct.unpack_from("<Q", image, 16)
    # Even if LK uses its traditional 512 KiB offset, leave the ramdisk intact.
    if not footprint or max(len(image), footprint) > 0x1000000 - 0x80000:
        raise ValueError("Insufficient space below ramdisk")
    payload = gzip.compress(image, mtime=0) + tree
    ramdisk = initrd(init.read_bytes())
    if 0x80008000 + len(payload) > 0x81000000:
        raise ValueError("Kernel payload overlaps ramdisk")
    h = hashlib.sha1()
    for section in (payload, ramdisk, b""):
        h.update(section)
        h.update(struct.pack("<I", len(section)))
    header = struct.pack("<8s10I16s512s32s1024s", b"ANDROID!", len(payload), 0x80008000,
                         len(ramdisk), 0x81000000, 0, 0x80f00000, 0x80000100,
                         PAGE, 0, 0, b"zl1", CMDLINE, h.digest(), b"")
    boot = pad(header, PAGE) + pad(payload, PAGE) + pad(ramdisk, PAGE)
    if len(boot) > 64 << 20:
        raise ValueError("Boot image too large")
    out.write_bytes(boot)
    print(f"{out}   {len(boot)} bytes   sha256={hashlib.sha256(boot).hexdigest()}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for key in ("kernel", "dtb", "init", "out"):
        parser.add_argument("--" + key, type=Path, required=True)
    pack(**vars(parser.parse_args()))
