#!/usr/bin/env python3
"""Observe the probe's fallback reboot at three arm64 load addresses on QEMU."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from tempfile import TemporaryDirectory
import argparse
import re
import struct
import subprocess
import time

from verify import align, decompress, check_initrd


def test_offset(work, image, offset):
    # Change the header in this VM-only copy. Never repack it into a phone image.
    name = f"Image.{offset:x}"
    (work / name).write_bytes(image[:8] + struct.pack("<Q", offset) + image[16:])
    cmd = ["qemu-system-aarch64", "-accel", "tcg", "-machine", "virt,gic-version=3",
           "-cpu", "cortex-a72", "-m", "768", "-smp", "1", "-nodefaults",
           "-no-reboot", "-display", "none", "-serial", "none", "-nic", "none",
           "-kernel", name, "-initrd", "initramfs.gz", "-append",
           "rdinit=/init panic=12 maxcpus=1 mem=768M"]
    roms = subprocess.check_output(cmd + ["-S", "-monitor", "stdio"], cwd=work,
                                   input=b"info roms\nquit\n", timeout=15)
    match = re.search(rb'addr=([0-9a-f]+).*name="Image\.', roms)
    if not match:
        raise RuntimeError("QEMU did not report the kernel address")
    address = int(match[1], 16)
    if address % (2 << 20) != offset:
        raise RuntimeError("QEMU ignored the requested offset")
    start = time.monotonic()
    try:
        ret = subprocess.run(cmd + ["-monitor", "none"], cwd=work, timeout=78,
                             stdin=subprocess.DEVNULL).returncode
    except subprocess.TimeoutExpired:
        ret = "timeout"
    duration = time.monotonic() - start
    print(f"offset={offset:#x} load={address:#x} status={ret} elapsed={duration:.2f}s", flush=True)
    return ret == 0 and 39 <= duration <= 74


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("boot", type=Path, help="Previously verified ZL1 probe image")
    args = parser.parse_args()
    data = args.boot.read_bytes()
    if data[:8] != b"ANDROID!" or struct.unpack_from("<I", data, 36)[0] != 4096:
        raise ValueError("Expected v0 ZL1 probe image")
    ks, _, rs = struct.unpack_from("<III", data, 8)
    image, _ = decompress(data[4096:4096+ks], 16 << 20)
    rd_start = 4096 + align(ks, 4096)
    rd = data[rd_start:rd_start+rs]
    check_initrd(rd)
    if image[56:60] != b"ARM\x64" or any(image[8:16]):
        raise ValueError("Need an arm64 Image with text_offset=0")
    with TemporaryDirectory(dir=args.boot.parent) as directory:
        work = Path(directory).resolve()
        (work / "initramfs.gz").write_bytes(rd)
        with ThreadPoolExecutor(max_workers=3) as pool:
            cases = [pool.submit(test_offset, work, image, off) for off in (0, 0x8000, 0x80000)]
            return 0 if all(case.result() for case in cases) else 1


if __name__ == "__main__":
    raise SystemExit(main())
