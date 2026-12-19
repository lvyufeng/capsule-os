#!/usr/bin/env python3
"""Create an isolated peripheral-disabled copy of the probe DTB."""
import argparse
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import verify

ROOT_REQUIRED = frozenset({
    "chosen", "clocks", "cpus", "opp-table-cluster0", "opp-table-cluster1",
    "firmware", "memory@80000000", "etm", "psci", "remoteproc",
    "reserved-memory", "smem", "smp2p-adsp", "smp2p-mpss", "smp2p-slpi",
    "soc@0", "sound", "thermal-zones", "timer",
})
ROOT_KEEP = frozenset({
    "chosen", "cpus", "memory@80000000", "psci", "reserved-memory",
    "soc@0", "timer",
})
SOC_KEEP = frozenset({"interrupt-controller@9bc0000"})


def children(dtb, node):
    output = subprocess.check_output(["fdtget", "-l", os.fspath(dtb), node], text=True)
    names = [line.strip() for line in output.splitlines() if line.strip()]
    for name in names:
        if name in (".", "..") or "/" in name or "\0" in name:
            raise ValueError(f"unsafe node name {name!r} under {node}")
    if len(names) != len(set(names)):
        raise ValueError(f"duplicate node name under {node}")
    return names


def isolate(original, isolated):
    original = Path(original)
    isolated = Path(isolated)
    if not original.is_file():
        raise ValueError(f"original DTB is not a file: {original}")
    if isolated.exists() or isolated.is_symlink():
        raise ValueError(f"refusing to overwrite existing target: {isolated}")
    if not isolated.parent.is_dir():
        raise ValueError(f"target directory does not exist: {isolated.parent}")
    source = original.resolve(strict=True)
    destination = isolated.resolve(strict=False)
    if destination == source:
        raise ValueError("refusing to overwrite original DTB in place")

    verify.check_tree(source)

    fd, temp_name = tempfile.mkstemp(prefix=".isolate-", suffix=".dtb",
                                     dir=destination.parent)
    os.close(fd)
    temp = Path(temp_name)
    try:
        shutil.copyfile(source, temp)
        root = children(temp, "/")
        missing = ROOT_REQUIRED - set(root)
        if missing:
            raise ValueError("missing required root nodes: " + ", ".join(sorted(missing)))
        soc = children(temp, "/soc@0")
        missing = SOC_KEEP - set(soc)
        if missing:
            raise ValueError("missing required /soc@0 nodes: " + ", ".join(sorted(missing)))

        disable = [f"/{name}" for name in root if name not in ROOT_KEEP]
        disable += [f"/soc@0/{name}" for name in soc if name not in SOC_KEEP]
        for node in disable:
            subprocess.run(["fdtput", "-t", "s", os.fspath(temp), node,
                            "status", "disabled"], check=True)

        verify.check_tree(temp, isolated=True)
        with open(temp, "r+b") as handle:
            os.fsync(handle.fileno())
        os.chmod(temp, stat.S_IMODE(source.stat().st_mode))
        try:
            os.link(temp, destination)
        except FileExistsError:
            raise ValueError(f"refusing to overwrite existing target: {isolated}") from None
        dir_fd = os.open(destination.parent, os.O_RDONLY | getattr(os, "O_DIRECTORY", 0))
        try:
            os.fsync(dir_fd)
        finally:
            os.close(dir_fd)
    finally:
        temp.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("original", type=Path)
    parser.add_argument("isolated", type=Path)
    args = parser.parse_args()
    try:
        isolate(args.original, args.isolated)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"isolate.py: {exc}\n")


if __name__ == "__main__":
    main()