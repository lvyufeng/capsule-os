"""Offline QTest integration test for the emulated Kpss watchdog."""

import os
import select
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

QEMU = "qemu-system-aarch64"
WDT = 0x9830000
RESET = WDT + 0x04
EN = WDT + 0x08
BARK = WDT + 0x10
BITE = WDT + 0x14
BARK_VAL = 491460
BITE_VAL = 524224
SAMPLE = 0.15
TOL = 1.5
EARLY_MERGE = 1.5
FIRST_LIMIT = 20.0
LIMIT = 80.0
PSCI_EXIT = (35.0, 55.0)  # seconds after origin, expected ~40s
EXPECTED = {"guard": tuple(range(4, 37, 4)), "expiry": (4,)}


class TestError(Exception):
    pass


def run(args, timeout=10.0):
    proc = subprocess.run(
        args, stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout
    )
    if proc.returncode:
        err = proc.stderr.decode(errors="replace").strip()
        raise TestError(f"{args[0]} failed ({proc.returncode}): {err}")
    return proc.stdout


def load_image(path):
    data = path.read_bytes()
    if len(data) < 4096 or data[:8] != b"ANDROID!":
        raise TestError("not an Android boot image")
    k, _, r = struct.unpack_from("<III", data, 8)
    initrd_off = 4096 + ((k + 4095) // 4096) * 4096
    if k <= 0 or 4096 + k > len(data) or initrd_off + r > len(data):
        raise TestError("bad boot image sizes")
    try:
        kernel = zlib.decompress(data[4096:4096 + k], 31)
    except zlib.error as exc:
        raise TestError(f"kernel decompress failed: {exc}") from exc
    return kernel, data[initrd_off:initrd_off + r]


def prepare_dtb(dtb, kpath):
    run([
        QEMU, "-machine", f"xlnx-versal-virt,dumpdtb={dtb}", "-m", "768M",
        "-nic", "none", "-nodefaults", "-display", "none", "-serial", "none",
        "-monitor", "none", "-kernel", str(kpath), "-S",
    ])
    if not dtb.is_file() or dtb.stat().st_size == 0:
        raise TestError("dumpdtb produced no DTB")

    # Decimal cells: 159580160=0x9830000, 17664=0x4500, 4096=0x1000.
    def put(*args):
        run(["fdtput", *[str(a) for a in args]])

    def prop(node, name, *vals, typ="u"):
        put("-t", typ, dtb, node, name, *vals)

    def node(path):
        put("-c", dtb, path)

    rm = "/reserved-memory"
    reg = rm + "/regs@9830000"
    clk = "/wdt-clock"
    wdt = "/watchdog@9830000"
    prop("/", "compatible", "leeco,zl1-dvt1", "xlnx-versal-virt", typ="s")
    node(rm)
    prop(rm, "#address-cells", 2)
    prop(rm, "#size-cells", 2)
    prop(rm, "ranges", typ="s")
    node(reg)
    prop(reg, "no-map", typ="s")
    prop(reg, "reg", 0, 0x9830000, 0, 0x1000)
    node(clk)
    prop(clk, "compatible", "fixed-clock", typ="s")
    prop(clk, "#clock-cells", 0)
    prop(clk, "clock-frequency", 32764)
    prop(clk, "phandle", 0x4500)
    node(wdt)
    prop(wdt, "compatible", "qcom,kpss-wdt", typ="s")
    prop(wdt, "reg", 0, 0x9830000, 0, 0x1000)
    prop(wdt, "clocks", 0x4500)
    prop(wdt, "timeout-sec", 16)
    prop(wdt, "interrupts", 0, 28, 1)

    # Repack the modified DTB to remove the large fdtput padding.
    packed = dtb.with_name("temp.dtb")
    run(["dtc", "-q", "-I", "dtb", "-O", "dtb", "-o", str(packed), str(dtb)])
    packed.replace(dtb)


class QTest:
    def __init__(self, proc):
        self.proc = proc
        self.fd = proc.stdout.fileno()
        os.set_blocking(self.fd, False)
        self.buf = b""

    def line(self, deadline):
        while b"\n" not in self.buf:
            left = deadline - time.monotonic()
            if left <= 0:
                raise TestError("qtest reply timeout")
            ready, _, _ = select.select([self.fd], [], [], left)
            if not ready:
                raise TestError("qtest reply timeout")
            try:
                chunk = os.read(self.fd, 4096)
            except BlockingIOError:
                continue
            if not chunk:
                raise EOFError("qtest EOF")
            self.buf += chunk
        line, _, self.buf = self.buf.partition(b"\n")
        return line.decode("ascii", "replace").strip()

    def cmd(self, text, hard_deadline):
        deadline = min(time.monotonic() + 2.0, hard_deadline)
        try:
            self.proc.stdin.write((text + "\n").encode("ascii"))
            self.proc.stdin.flush()
        except (BrokenPipeError, OSError) as exc:
            raise EOFError("qtest write EOF") from exc
        while True:
            line = self.line(deadline)
            if line.startswith("OK"):
                return line[2:].strip()
            if line.startswith("FAIL"):
                raise TestError(f"qtest {text}: {line}")
            if line:
                raise TestError(f"qtest protocol error: {line!r}")

    def readl(self, addr, hard_deadline):
        value = self.cmd(f"readl 0x{addr:x}", hard_deadline)
        try:
            return int(value, 0)
        except ValueError as exc:
            raise TestError(f"bad readl reply {value!r}") from exc

    def writel(self, addr, value, hard_deadline):
        reply = self.cmd(f"writel 0x{addr:x} {value}", hard_deadline)
        if reply:
            raise TestError(f"bad writel reply {reply!r}")


def stop(proc):
    if proc is None:
        return
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=2.0)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=2.0)
    for stream in (proc.stdin, proc.stdout):
        if stream is not None:
            try:
                stream.close()
            except OSError:
                pass


def main():
    if len(sys.argv) != 3:
        raise TestError("usage: watchdog_qemu.py BUILD_DIR MODE")
    mode = sys.argv[2]
    if mode not in EXPECTED:
        raise TestError("MODE must be guard or expiry")
    build = Path(sys.argv[1]).resolve(strict=True)
    if not build.is_dir():
        raise TestError("BUILD_DIR is not a directory")
    image = build / f"boot-{mode}.img"
    if image.is_symlink() or not image.is_file():
        raise TestError(f"missing fixed image {image.name}")
    kernel, initrd = load_image(image)
    expected = EXPECTED[mode]

    with tempfile.TemporaryDirectory(prefix=f"wdt-{mode}-", dir=build) as tmpdir:
        tmp = Path(tmpdir)
        kpath = tmp / "Image"
        ipath = tmp / "initrd"
        dtb = tmp / "test.dtb"
        kpath.write_bytes(kernel)
        ipath.write_bytes(initrd)
        prepare_dtb(dtb, kpath)

        proc = None
        try:
            start = time.monotonic()
            hard = start + LIMIT
            proc = subprocess.Popen([
                QEMU, "-M", "xlnx-versal-virt", "-m", "768M", "-nic", "none",
                "-nodefaults", "-no-reboot", "-display", "none", "-serial", "none",
                "-monitor", "none", "-qtest", "stdio", "-qtest-log", "/dev/null",
                "-kernel", str(kpath), "-initrd", str(ipath), "-dtb", str(dtb),
                "-append", "rdinit=/init mem=768M maxcpus=1 panic=100",
            ], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL)
            qt = QTest(proc)
            origin = None
            feeds = []
            next_i = 0
            next_sample = start

            while True:
                if time.monotonic() > hard:
                    raise TestError("QEMU exceeded 80s limit")
                if proc.poll() is not None:
                    break
                now = time.monotonic()
                if now < next_sample:
                    time.sleep(min(next_sample - now, 0.05))
                    continue
                try:
                    reset = qt.readl(RESET, hard)
                    pulse_at = time.monotonic()
                    if reset:
                        en = qt.readl(EN, hard)
                        bark = qt.readl(BARK, hard)
                        bite = qt.readl(BITE, hard)
                        qt.writel(RESET, 0, hard)
                        if (reset != 1 or en != 1 or bark != BARK_VAL
                                or bite != BITE_VAL):
                            raise TestError(
                                f"bad watchdog regs RESET={reset} EN={en} "
                                f"BARK={bark} BITE={bite}")
                        if origin is None:
                            if pulse_at - start > FIRST_LIMIT:
                                raise TestError("first pulse after 20s")
                            origin = pulse_at
                            feeds.append(0.0)
                        else:
                            rel = pulse_at - origin
                            if rel <= EARLY_MERGE:
                                pass  # merge startup overlap
                            elif (next_i < len(expected)
                                  and abs(rel - expected[next_i]) <= TOL):
                                feeds.append(rel)
                                next_i += 1
                            else:
                                want = (expected[next_i]
                                        if next_i < len(expected) else "none")
                                raise TestError(
                                    f"unexpected pulse at {rel:.2f}s "
                                    f"after origin (want {want})")
                except EOFError:
                    break

                now = time.monotonic()
                if origin is None:
                    if now - start > FIRST_LIMIT:
                        raise TestError("no first pulse within 20s")
                elif (next_i < len(expected)
                      and now - origin > expected[next_i] + TOL):
                    raise TestError(
                        f"missing pulse at t={expected[next_i]}s after origin")

                next_sample += SAMPLE
                if next_sample < time.monotonic():
                    next_sample = time.monotonic() + SAMPLE

            left = hard - time.monotonic()
            if left <= 0:
                raise TestError("QEMU exceeded 80s limit")
            rc = proc.wait(timeout=left)
            exit_abs = time.monotonic()
            exit_elapsed = exit_abs - start
            if rc != 0:
                raise TestError(f"QEMU exit code {rc}")
            if origin is None:
                raise TestError("no first watchdog pulse seen")
            exit_after_origin = exit_abs - origin
            if not PSCI_EXIT[0] <= exit_after_origin <= PSCI_EXIT[1]:
                raise TestError(
                    f"PSCI exit at {exit_after_origin:.2f}s after origin, "
                    "expected ~40s")
            if next_i != len(expected):
                raise TestError(
                    f"only {next_i}/{len(expected)} expected pulses seen")
            if not feeds:
                raise TestError("no valid feed pulses")

            seq = ", ".join(f"{t:.2f}" for t in feeds)
            last = feeds[-1]
            origin_elapsed = origin - start
            timeout_after_origin = last + 16.0
            print(f"valid feed sequence (s after origin): [{seq}]")
            print(
                f"expected simulated timeout point: "
                f"{timeout_after_origin:.2f}s after origin "
                f"({origin_elapsed + timeout_after_origin:.2f}s after launch)")
            print(
                f"QEMU PSCI exit: {exit_elapsed:.2f}s after launch "
                f"({exit_after_origin:.2f}s after origin)")
            print("note: simulated registers do not trigger a hardware reset")
        finally:
            stop(proc)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        sys.exit(1)
