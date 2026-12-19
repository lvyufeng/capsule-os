#!/usr/bin/env python3
"""Offline checks for the X720 DVT1 memory-only probe, before fastboot."""
import argparse
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import zlib


def require(value, message):
    if not value:
        raise ValueError(message)


def align(n, size):
    return (n + size - 1) // size * size


def decompress(data, limit):
    z = zlib.decompressobj(31)
    out = z.decompress(data, limit + 1)
    require(z.eof and len(out) <= limit, "Bad, truncated or oversized gzip stream")
    return out, z.unused_data


def check_initrd(data, watchdog=None):
    """Without a mode, check just the archive (also used by test_offsets)."""
    archive, remainder = decompress(data, 4 << 20)
    require(not remainder, "Unexpected initrd tail")
    offset = 0
    entries = {}
    while True:
        header = archive[offset:offset+110]
        require(len(header) == 110 and header[:6] == b"070701", "Bad newc header")
        fields = [int(header[i:i+8], 16) for i in range(6, 110, 8)]
        mode, size, nlen = fields[1], fields[6], fields[11]
        offset += 110
        name = archive[offset:offset+nlen]
        require(nlen > 1 and name.endswith(b"\0") and len(name) == nlen, "Bad name")
        name = name[:-1].decode("ascii").removeprefix("./")
        offset = align(offset+nlen, 4)
        content = archive[offset:offset+size]
        offset = align(offset+size, 4)
        require(len(content) == size and offset <= len(archive), "Incomplete file")
        if name == "TRAILER!!!":
            require(not size and not any(archive[offset:]), "Data after trailer")
            break
        require(name not in entries and fields[2:4] == [0, 0], "Duplicate or non-root object")
        entries[name] = mode
        if name == "init":
            require(mode == 0o100755 and content.startswith(b"\x7fELF\x02\x01"), "Invalid init")
            require(struct.unpack_from("<HH", content, 16) == (2, 183), "Need AArch64 ET_EXEC")
            phoff, = struct.unpack_from("<Q", content, 32)
            entsize, count = struct.unpack_from("<HH", content, 54)
            require(entsize == 56 and count and phoff + count * 56 <= size, "Invalid ELF table")
            kinds = {struct.unpack_from("<I", content, phoff + i * entsize)[0] for i in range(count)}
            require(1 in kinds and not ({2, 3} & kinds), "init must be fully static")
            require(b"ZL1PROBE618" in content, "Probe USB identifier missing")
            if watchdog is not None:
                for mode in ("guard", "expiry"):
                    tag = b"ZL1WDT-" + mode.upper().encode("ascii")
                    require((tag in content) == (watchdog == mode), "Wrong PID 1 watchdog mode")
                for token in (b"/dev/watchdog0", b"qcom_wdt"):
                    require((token in content) == bool(watchdog), "Wrong watchdog client")
        elif name == "dev/console":
            require(mode >> 12 == 2 and not size and fields[9:11] == [5, 1], "Bad console")
        else:
            require(name in ("dev", "proc", "sys") and mode >> 12 == 4 and not size,
                    "Unexpected object in probe initramfs")
    require(set(entries) == {"dev", "proc", "sys", "dev/console", "init"}, "Incomplete initramfs")


def check_tree(dtb, isolated=False, watchdog=None):
    def prop(path, field, kind="x"):
        return subprocess.check_output(["fdtget", "-t", kind, os.fspath(dtb), path, field],
                                       text=True).strip()

    def props(path):
        return subprocess.check_output(["fdtget", "-p", os.fspath(dtb), path], text=True).split()

    def state(path):
        return prop(path, "status", "s") if "status" in props(path) else None

    for key, value in (("qcom,board-id", "8 a2"), ("qcom,msm-id", "131 10000"),
                       ("qcom,pmic-id", "20009 10013 0 0")):
        require(prop("/", key) == value, "Device mismatch " + key)
    require(prop("/memory@80000000", "reg") == "0 80000000 0 80000000 1 0 0 7e550000",
            "Unexpected DRAM layout")
    pinctrl = "/soc@0/pinctrl@1010000"
    require("gpio-reserved-ranges" in props(pinctrl)
            and prop(pinctrl, "gpio-reserved-ranges", "u") == "81 4",
            "GPIO 81..84 reservation missing or changed")
    wdt = "/soc@0/watchdog@9830000"
    children = subprocess.check_output(["fdtget", "-l", os.fspath(dtb), "/soc@0"],
                                       text=True).split()
    timers = [n for n in children if n.startswith("watchdog@")]
    require(timers == (["watchdog@9830000"] if watchdog else []),
            "Unexpected watchdog topology")
    if watchdog:
        require(not isolated, "Cannot isolate a watchdog probe")
        clk = "/clocks/sleep-clk"
        require(state(wdt) in (None, "okay") and
                prop(wdt, "compatible", "s") == "qcom,kpss-wdt" and
                prop(wdt, "reg") == "9830000 1000" and
                prop(wdt, "interrupts") == "0 1c 1" and
                prop(wdt, "timeout-sec", "u") == "16" and
                not set(props(wdt)) - {"reg", "compatible", "clocks", "interrupts",
                                       "timeout-sec", "status", "phandle"},
                "Invalid KPSS watchdog resources")
        require(state(clk) in (None, "okay") and
                prop(clk, "compatible", "s") == "fixed-clock" and
                prop(clk, "#clock-cells") == "0" and
                prop(clk, "clock-frequency", "u") == "32764" and
                prop(wdt, "clocks") == prop(clk, "phandle"), "Invalid watchdog clock")
    usb = "/soc@0/usb@6af8800"
    live = "disabled" if isolated else "okay"
    require(prop(usb, "status", "s") == live, "USB wrapper " + ("not isolated" if isolated else "disabled"))
    require(prop(usb + "/usb@6a00000", "dr_mode", "s") == "peripheral", "Unsafe USB role")
    require(prop("/soc@0/phy@7411000", "status", "s") == live,
            "USB PHY " + ("not isolated" if isolated else "disabled"))
    require(prop("/soc@0/ufshc@624000", "status", "s") == "disabled", "UFS enabled")
    regions = []
    for child in subprocess.check_output(["fdtget", "-l", os.fspath(dtb), "/reserved-memory"],
                                         text=True).splitlines():
        path = "/reserved-memory/" + child
        names = subprocess.check_output(["fdtget", "-p", os.fspath(dtb), path], text=True).split()
        if "reg" in names:
            ah, addr, sh, length = (int(n, 16) for n in prop(path, "reg").split())
            require(not ah and not sh and length and "no-map" in names, "Bad reservation " + child)
            regions.append((addr, addr + length))
    merged = []
    for start, end in sorted(regions):
        if merged and merged[-1][1] == start:
            merged[-1] = (merged[-1][0], end)
        else:
            require(not merged or merged[-1][1] < start, "Reserved ranges overlap")
            merged.append((start, end))
    for start, end in [(0x83400000, 0x91700000), (0xb1c00000, 0xb3fff000)]:
        require(any(low <= start and high >= end for low, high in merged), "Missing reservation")
    if isolated:
        core = {"chosen", "cpus", "memory@80000000", "psci", "reserved-memory", "soc@0", "timer"}
        root = subprocess.check_output(["fdtget", "-l", os.fspath(dtb), "/"], text=True).split()
        require(set(root) == {"chosen", "clocks", "cpus", "opp-table-cluster0", "opp-table-cluster1",
                              "firmware", "memory@80000000", "etm", "psci", "remoteproc",
                              "reserved-memory", "smem", "smp2p-adsp", "smp2p-mpss", "smp2p-slpi",
                              "soc@0", "sound", "thermal-zones", "timer"}, "Root topology changed")
        for name in root:
            path = "/" + name
            if name in core:
                require(state(path) in (None, "okay"), "Core node unavailable " + path)
            else:
                require(state(path) == "disabled", "Peripheral not isolated " + path)
        gic = "/soc@0/interrupt-controller@9bc0000"
        require("interrupt-controller@9bc0000" in children, "GIC missing")
        for child in children:
            if child != "interrupt-controller@9bc0000":
                require(state("/soc@0/" + child) == "disabled", "Peripheral not isolated /soc@0/" + child)
        gic_props = props(gic)
        require(state(gic) in (None, "okay") and {"interrupt-controller", "#interrupt-cells"} <= set(gic_props),
                "GIC unavailable")
        require(any(v.startswith("arm,gic") for v in prop(gic, "compatible", "s").split()), "Unexpected GIC")
        for node in ("/", "/soc@0"):
            if "interrupt-parent" in props(node):
                require("phandle" in gic_props
                        and int(prop(node, "interrupt-parent"), 16) == int(prop(gic, "phandle"), 16),
                        "Interrupt parent not GIC " + node)
        require("arm,armv8-timer" in prop("/timer", "compatible", "s").split()
                and {"interrupts", "interrupts-extended"} & set(props("/timer")), "Unexpected arch timer")
        require(prop("/psci", "compatible", "s") == "arm,psci-1.0"
                and prop("/psci", "method", "s") == "smc", "Unexpected PSCI")
        cpus = subprocess.check_output(["fdtget", "-l", os.fspath(dtb), "/cpus"], text=True).split()
        require(any(c.startswith("cpu@") and state("/cpus/" + c) in (None, "okay") for c in cpus),
                "No usable CPU")


def verify(boot, dtb, config, isolated=False, watchdog=None):
    require(watchdog in (None, "guard", "expiry"), "Unknown watchdog mode")
    require(not (isolated and watchdog), "Cannot isolate a watchdog probe")
    data = boot.read_bytes()
    require(data.startswith(b"ANDROID!") and len(data) <= 64 << 20, "Bad boot image")
    k, ka, r, ra, s, _, tags, page, dt_size, _ = struct.unpack_from("<10I", data, 8)
    require((ka, ra, tags, page, s, dt_size) == (0x80008000, 0x81000000, 0x80000100, 4096, 0, 0),
            "Not the validated ZL1 header layout")
    cmdline = data[64:576].partition(b"\0")[0].split()
    require({b"rdinit=/init", b"panic=12", b"mem=768M", b"maxcpus=1"} <= set(cmdline),
            "Missing probe boot parameters")
    rd = page + align(k, page)
    require(rd + align(r, page) == len(data) and k and r, "Invalid segment lengths")
    require(not any(data[page+k:rd]) and not any(data[rd+r:]), "Nonzero segment padding")
    kernel, ramdisk = data[page:page+k], data[rd:rd+r]
    digest = hashlib.sha1()
    for part in (kernel, ramdisk, b""):
        digest.update(part)
        digest.update(struct.pack("<I", len(part)))
    require(data[576:596] == digest.digest(), "Wrong boot ID")
    image, tree = decompress(kernel, ra - ka)
    require(image[56:60] == b"ARM\x64" and b"Linux version 6.18." in image, "Wrong kernel")
    footprint, = struct.unpack_from("<Q", image, 16)
    require(0 < footprint and max(footprint, len(image)) + 0x80080000 <= ra, "Kernel overlaps ramdisk")
    require(tree == dtb.read_bytes() and struct.unpack_from(">II", tree) == (0xd00dfeed, len(tree)),
            "Expected one exact, appended DTB")
    check_tree(dtb, isolated, watchdog)
    check_initrd(ramdisk, watchdog or "")
    lines = config.read_text().splitlines()
    enabled = {l.split("=")[0] for l in lines if l.endswith(("=y", "=m"))}
    require((b"ZL1WDT-ARMED" in image) == bool(watchdog), "Wrong watchdog kernel")
    if watchdog:
        for key in ("WATCHDOG", "WATCHDOG_CORE", "WATCHDOG_NOWAYOUT", "WATCHDOG_SYSFS", "QCOM_WDT"):
            require("CONFIG_" + key + "=y" in lines, "Watchdog must be built in: " + key)
        for key in ("WATCHDOG_HANDLE_BOOT_ENABLED", "WATCHDOG_HRTIMER_PRETIMEOUT",
                    "WATCHDOG_PRETIMEOUT_GOV", "SOFT_WATCHDOG"):
            require("CONFIG_" + key not in enabled, "Unexpected watchdog option: " + key)
        require(not any(token.startswith(b"watchdog.") for token in cmdline),
                "Unexpected watchdog command-line override")
    else:
        require("CONFIG_QCOM_WDT" not in enabled, "Select a watchdog mode for this kernel")
    for key in "RELOCATABLE USB_DWC3_QCOM USB_DWC3_GADGET USB_CONFIGFS_ACM PHY_QCOM_QUSB2 DEVTMPFS BINFMT_ELF RD_GZIP ARM_PSCI_FW".split():
        require("CONFIG_" + key in enabled, "Probe dependency missing " + key)
    for key in "MODULES BLOCK NET SCSI_UFSHCD MMC USB_CONFIGFS_MASS_STORAGE USB_CONFIGFS_F_FS".split():
        require("CONFIG_" + key not in enabled, "Unexpected probe feature " + key)
    print(f"PASS boot={len(data)} image={len(image)} footprint={footprint} dtb={len(tree)} ramdisk={r}")
    if isolated:
        print("PASS isolated peripherals")
    if watchdog:
        print(f"PASS KPSS watchdog mode={watchdog} timeout=16s")
    print(hashlib.sha256(data).hexdigest(), boot)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for arg in ("boot", "dtb", "config"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--isolated", action="store_true")
    parser.add_argument("--watchdog", choices=("guard", "expiry"))
    verify(**vars(parser.parse_args()))
