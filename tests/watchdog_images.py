#!/usr/bin/env python3
"""Offline regression tests for the board-specific optional watchdog artifacts."""
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))

from verify import verify, check_tree

BOARD = "msm8996pro-leeco-zl1-dvt1"
WDT = "/soc@0/watchdog@9830000"
CLK = "/clocks/sleep-clk"

def fdtput(dtb, node, prop, kind, *values):
    cmd = ["fdtput", "-t", kind, str(dtb), node, prop, *map(str, values)]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        detail = proc.stderr.strip() or proc.stdout.strip() or "no output"
        raise RuntimeError(f"fdtput failed ({proc.returncode}): {' '.join(cmd)}: {detail}")

def dtb_variant(base, tmp, name, node, prop, kind, *values):
    dst = tmp / name
    dst.write_bytes(base.read_bytes())
    fdtput(dst, node, prop, kind, *values)
    return dst

def config_variant(base, tmp, name, key, value):
    dst = tmp / name
    lines = base.read_text().splitlines()
    kept = [line for line in lines if not (line.startswith(key + "=") or line == f"# {key} is not set")]
    kept.append(f"{key}={value}")
    dst.write_text("\n".join(kept) + "\n")
    return dst

def rejects(label, call):
    try:
        call()
    except ValueError as exc:
        if not str(exc).strip():
            raise AssertionError(f"{label}: empty validation error") from exc
        print(f"rejected: {label}: {exc}")
        return
    raise AssertionError(f"{label}: expected ValueError rejection")

def main():
    if len(sys.argv) != 2:
        raise SystemExit(f"usage: {Path(sys.argv[0]).name} BUILD_DIR")
    build = Path(sys.argv[1]).resolve()
    guard = build / "boot-guard.img"
    expiry = build / "boot-expiry.img"
    config = build / ".config"
    dtb = build / "arch/arm64/boot/dts/qcom" / f"{BOARD}.dtb"
    for path in (guard, expiry, config, dtb):
        if not path.is_file():
            raise SystemExit(f"missing artifact: {path}")
    with tempfile.TemporaryDirectory(dir=str(build), prefix=".watchdog-test-") as tmp:
        tmp = Path(tmp)
        verify(guard, dtb, config, isolated=False, watchdog="guard")
        verify(expiry, dtb, config, isolated=False, watchdog="expiry")
        check_tree(dtb, isolated=False, watchdog="guard")
        print("accepted: guard image, expiry image, guard tree")
        bad = [
            ("guard image with expiry mode", lambda: verify(guard, dtb, config, isolated=False, watchdog="expiry")),
            ("expiry image with guard mode", lambda: verify(expiry, dtb, config, isolated=False, watchdog="guard")),
            ("guard image with default mode", lambda: verify(guard, dtb, config, isolated=False)),
            ("expiry image with default mode", lambda: verify(expiry, dtb, config, isolated=False)),
            ("guard image marked isolated", lambda: verify(guard, dtb, config, isolated=True, watchdog="guard")),
            ("tree marked isolated", lambda: check_tree(dtb, isolated=True, watchdog="guard")),
        ]
        wdt_m = config_variant(config, tmp, "qcom-wdt-m.config", "CONFIG_QCOM_WDT", "m")
        feed_y = config_variant(config, tmp, "feed-y.config", "CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED", "y")
        bad += [
            ("CONFIG_QCOM_WDT=m", lambda: verify(guard, dtb, wdt_m, isolated=False, watchdog="guard")),
            ("CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y", lambda: verify(guard, dtb, feed_y, isolated=False, watchdog="guard")),
        ]
        mutations = [
            ("reg", WDT, "reg", "x", ("0x9831000", "0x1000")),
            ("cpu-offset", WDT, "cpu-offset", "x", ("0xdeadbeef",)),
            ("clocks", WDT, "clocks", "x", ("0xdeadbeef",)),
            ("interrupts", WDT, "interrupts", "x", ("0", "0x155", "4")),
            ("timeout-sec", WDT, "timeout-sec", "x", ("0x1234",)),
            ("status", WDT, "status", "s", ("disabled",)),
            ("clock-frequency", CLK, "clock-frequency", "x", ("0x1234",)),
        ]
        for i, (name, node, prop, kind, values) in enumerate(mutations):
            copy = dtb_variant(dtb, tmp, f"bad-{i}.dtb", node, prop, kind, *values)
            bad.append((f"dtb {name}", lambda copy=copy: check_tree(copy, isolated=False, watchdog="guard")))
        for label, call in bad:
            rejects(label, call)
        print(f"ok: 3 positive checks; {len(bad)} negative checks rejected")

if __name__ == "__main__":
    main()
