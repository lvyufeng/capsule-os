#!/usr/bin/env python3
"""Package a diskless pstore witness or control with the tested X720 kernel."""
import argparse
import hashlib
from pathlib import Path
import struct

from pack import initrd, pad
from verify import decompress, require

RECOVERY_SHA256 = "0f559d3cc7121ee655dc3a465638ce4079e7c963c55bbf66dd20741eaabb6b67"
PAGE = 4096
ARGS = (b"rdinit=/init panic=8 androidboot.hardware=qcom ehci-hcd.park=3 "
        b"lpm_levels.sleep_disabled=1 cma=32M@0-0xffffffff loglevel=6")


def payload(recovery):
    require(hashlib.sha256(recovery).hexdigest() == RECOVERY_SHA256, "Unrecognized recovery")
    require(struct.unpack_from("<8s9I", recovery) == (
        b"ANDROID!", 13316415, 0x80008000, 18660183, 0x81000000, 0,
        0x80f00000, 0x80000100, PAGE, 0), "Unexpected recovery layout")
    kernel = recovery[PAGE:PAGE + 13316415]
    raw, dtbs = decompress(kernel, 32 << 20)
    require(raw[56:60] == b"ARM\x64" and b"Linux version 3.18.140" in raw and
            b"android,ramoops-buffer-start" in raw and dtbs.startswith(b"\xd0\x0d\xfe\xed"),
            "Missing 3.18.140 kernel or its appended device trees")
    return kernel


def check_init(elf, control):
    require(64 <= len(elf) < 2 << 20 and elf[:6] == b"\x7fELF\x02\x01" and
            struct.unpack_from("<HH", elf, 16) == (2, 183), "Expected AArch64 ELF64 ET_EXEC")
    offset, = struct.unpack_from("<Q", elf, 32)
    stride, count = struct.unpack_from("<HH", elf, 54)
    require(stride == 56 and count > 0 and offset + stride * count <= len(elf),
            "Incomplete program header table")
    types = {struct.unpack_from("<I", elf, offset + stride * i)[0] for i in range(count)}
    require(1 in types and not {2, 3} & types, "Expected a static executable")
    require((b"ZL1V4-CONTROL" in elf) == control and (b"ZL1READ618" in elf) != control,
            "Wrong program for this role")


def build(recovery, elf, control=False):
    kernel = payload(recovery)
    check_init(elf, control)
    ramdisk = initrd(elf)
    digest = hashlib.sha1()
    for blob in (kernel, ramdisk, b""):
        digest.update(blob)
        digest.update(struct.pack("<I", len(blob)))
    # Keep only the kernel and its original DTBs. Drop all recovery boot options.
    header = struct.pack("<8s10I16s512s32s1024s", b"ANDROID!", len(kernel), 0x80008000,
                         len(ramdisk), 0x81000000, 0, 0x80f00000, 0x80000100,
                         PAGE, 0, 0, b"", ARGS, digest.digest(), b"")
    image = pad(header, PAGE) + pad(kernel, PAGE) + pad(ramdisk, PAGE)
    start = PAGE + ((len(kernel) + PAGE - 1) // PAGE) * PAGE
    require(len(image) <= 16 << 20 and image[576:608] == digest.digest().ljust(32, b"\0")
            and image[PAGE:PAGE + len(kernel)] == kernel
            and not any(image[PAGE + len(kernel):start])
            and image[start:start + len(ramdisk)] == ramdisk
            and not any(image[start + len(ramdisk):]), "Boot image self-check failed")
    return image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("recovery", "init", "out"):
        parser.add_argument("--" + arg, type=Path, required=True)
    parser.add_argument("--control", action="store_true", help="build the calibration image")
    args = parser.parse_args()
    require(args.recovery.is_file() and args.init.is_file(), "Expected regular input files")
    image = build(args.recovery.read_bytes(), args.init.read_bytes(), args.control)
    with args.out.open("xb") as stream:
        stream.write(image)
    print(f"{args.out} {len(image)} bytes sha256={hashlib.sha256(image).hexdigest()}")


if __name__ == "__main__":
    main()
