#!/usr/bin/env python3
"""Prepare an opt-in KPSS watchdog build for the RAM-only X720 DVT1 probe."""
import argparse
import hashlib
import re
from pathlib import Path

BOARD = "msm8996pro-leeco-zl1-dvt1.dts"
DRIVER_SHA256 = "3443561e5e70186efd6b81b1ab80a1c9f704c0ab09cec34f1e31e3c250a1ab08"
RATE = 32764  # msm8996.dtsi sleep_clk
TIMEOUT = 16
OPTIONS = """CONFIG_WATCHDOG=y
CONFIG_WATCHDOG_CORE=y
CONFIG_WATCHDOG_NOWAYOUT=y
CONFIG_WATCHDOG_SYSFS=y
CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=n
CONFIG_QCOM_WDT=y
"""
NODE = """
&soc {
	/* Stock ZL1 APSS watchdog. The driver only requests the bark IRQ. */
	watchdog@9830000 {
		compatible = "qcom,kpss-wdt";
		reg = <0x09830000 0x1000>;
		clocks = <&sleep_clk>;
		interrupts = <GIC_SPI 28 IRQ_TYPE_EDGE_RISING>;
		timeout-sec = <@TIMEOUT@>;
	};
};
"""

# Arm in probe so a stall between device initialization and PID 1 is covered.
# Reuse the driver's own register layout, start sequence and restart handler.
ANCHOR = "\tif (qcom_wdt_is_running(&wdt->wdd)) {"
ARM = r"""	if (of_machine_is_compatible("leeco,zl1-dvt1") &&
	    of_device_is_compatible(np, "qcom,kpss-wdt")) {
		/* Only the X720 RAM probe has a bounded userspace handoff. */
		if (res->start != 0x09830000 || resource_size(res) != 0x1000 ||
		    wdt->rate != @RATE@ || wdt->wdd.timeout != @TIMEOUT@)
			return -EINVAL;

		watchdog_set_nowayout(&wdt->wdd, true);
		qcom_wdt_start(&wdt->wdd);
		if (!qcom_wdt_is_running(&wdt->wdd))
			return -EIO;
		set_bit(WDOG_HW_RUNNING, &wdt->wdd.status);
		dev_info(dev, "ZL1WDT-ARMED timeout=%u rate=%lu\n",
			 wdt->wdd.timeout, wdt->rate);
	} else if (qcom_wdt_is_running(&wdt->wdd)) {"""

X720_GUARD = re.compile(
    r'if\s*\(\s*of_machine_is_compatible\("leeco,zl1-dvt1"\)\s*&&\s*'
    r'of_device_is_compatible\(np,\s*"qcom,kpss-wdt"\)\s*\)\s*\{')
NOWAYOUT_CALL = "watchdog_set_nowayout(&wdt->wdd, true);"
RESTART_CALL = "watchdog_set_restart_priority(&wdt->wdd, 130);"


def _guard_close(source, open_brace):
    depth = 0
    i = open_brace
    while i < len(source):
        char = source[i]
        if char in ('"', "'"):
            quote = char
            i += 1
            while i < len(source):
                if source[i] == "\\":
                    i += 2
                elif source[i] == quote:
                    i += 1
                    break
                else:
                    i += 1
            continue
        if source.startswith("//", i):
            newline = source.find("\n", i + 2)
            i = len(source) if newline < 0 else newline + 1
            continue
        if source.startswith("/*", i):
            comment = source.find("*/", i + 2)
            i = len(source) if comment < 0 else comment + 2
            continue
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def restart_first(source):
    """Put the X720 restart handler ahead of PSCI without changing generate()."""
    if not isinstance(source, str) or "restart_priority" in source:
        return ""
    guards = list(X720_GUARD.finditer(source))
    if len(guards) != 1 or source.count(NOWAYOUT_CALL) != 1:
        return ""
    guard = guards[0]
    close = _guard_close(source, guard.end() - 1)
    anchor = source.find(NOWAYOUT_CALL)
    if close < 0 or not guard.end() <= anchor < close:
        return ""
    line_start = source.rfind("\n", 0, anchor) + 1
    prefix = source[line_start:anchor]
    indent = prefix if prefix and not prefix.strip() else "\t\t"
    return (source[:anchor + len(NOWAYOUT_CALL)] + "\n" + indent + RESTART_CALL +
            source[anchor + len(NOWAYOUT_CALL):])


def ticks(seconds, rate):
    if type(seconds) is not int or type(rate) is not int or min(seconds, rate) < 1:
        raise ValueError("Expected positive integer seconds and rate")
    if seconds * rate > 0xfffff:
        raise ValueError("KPSS watchdog counter exceeds 20 bits")
    return seconds * rate


def generate(driver, board, config, out):
    raw = driver.read_bytes()
    if hashlib.sha256(raw).hexdigest() != DRIVER_SHA256:
        raise ValueError("Use pristine ACK 6.18.68 drivers/watchdog/qcom-wdt.c")
    source, tree, options = raw.decode(), board.read_text(), config.read_text()
    if source.count(ANCHOR) != 1:
        raise ValueError("Unexpected qcom_wdt_probe")
    if (board.name != BOARD or '"leeco,zl1-dvt1"' not in tree or
            "qcom,board-id = <8 0xa2>;" not in tree or
            "gpio-reserved-ranges = <81 4>;" not in tree or
            "watchdog@" in tree or "qcom,kpss-wdt" in tree):
        raise ValueError("Expected the GPIO-reserved DVT1 board without a watchdog")
    if ("CONFIG_RELOCATABLE=y" not in options.splitlines() or
            "CONFIG_WATCHDOG" in options or "CONFIG_QCOM_WDT" in options):
        raise ValueError("Expected the probe configuration without a watchdog")

    count = ticks(TIMEOUT, RATE)
    arm = ARM.replace("@TIMEOUT@", str(TIMEOUT)).replace("@RATE@", str(RATE))
    node = NODE.replace("@TIMEOUT@", str(TIMEOUT))
    out.mkdir(mode=0o700)
    (out / "qcom-wdt.c").write_text(source.replace(ANCHOR, arm))
    (out / BOARD).write_text(tree.rstrip() + "\n" + node)
    (out / "probe.config").write_text(options.rstrip() + "\n" + OPTIONS)
    print(f"KPSS watchdog: {TIMEOUT}s * {RATE} Hz = {count} ticks")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("driver", "board", "config", "out"):
        parser.add_argument("--" + field, type=Path, required=True)
    generate(**vars(parser.parse_args()))
