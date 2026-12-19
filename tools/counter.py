"""Generate counter-only telemetry for the phase11 expiry diagnostic."""
import sys
from pathlib import Path


def insert(src, anchor, before):
    if src.count(anchor) != 1 or "zl1_regs" in src:
        raise ValueError("expected phase11 source")
    return src.replace(anchor, before + anchor)


def driver(src):
    if "ZL1WDT-ARMED" not in src:
        raise ValueError("missing board watchdog guard")
    src = insert(src, "static int qcom_wdt_probe(", r"""
static ssize_t zl1_regs_show(struct device *dev,
			     struct device_attribute *attr, char *buf)
{
	struct qcom_wdt *wdt = dev_get_drvdata(dev);
	u32 en = readl(wdt_addr(wdt, WDT_EN));
	u32 sts = readl(wdt_addr(wdt, WDT_STS));
	u32 bark = readl(wdt_addr(wdt, WDT_BARK_TIME));
	u32 bite = readl(wdt_addr(wdt, WDT_BITE_TIME));

	return sysfs_emit(buf, "%08x %08x %08x %08x\n", en, sts, bark, bite);
}
static DEVICE_ATTR_RO(zl1_regs);

""")
    anchor = "platform_set_drvdata(pdev, wdt);"
    if src.count(anchor) != 1:
        raise ValueError("unexpected driver data setup")
    return src.replace(anchor, anchor + r"""
	if (of_machine_is_compatible("leeco,zl1-dvt1") &&
	    of_device_is_compatible(np, "qcom,kpss-wdt") &&
	    res->start == 0x09830000 &&
	    devm_device_add_group(dev, &zl1_group))
		dev_warn(dev, "ZL1REG unavailable\n");""").replace(
        "static DEVICE_ATTR_RO(zl1_regs);", """static DEVICE_ATTR_RO(zl1_regs);
static struct attribute *zl1_attrs[] = { &dev_attr_zl1_regs.attr, NULL };
static const struct attribute_group zl1_group = { .attrs = zl1_attrs };""")


def pid1(src):
    src = insert(src, "static void probe(", r"""
#ifndef ZL1_WDT_EXPIRY
#error "counter requires expiry mode"
#endif
static void sample_regs(int usb)
{
    char regs[64] = {0}, line[128];
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int fd = open("/sys/class/watchdog/watchdog0/device/zl1_regs",
                  O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : read(fd, regs, sizeof(regs) - 1);
    if (fd >= 0)
        close(fd);
    snprintf(line, sizeof(line), "ZL1REG %ld.%03ld %s",
             (long)ts.tv_sec, ts.tv_nsec / 1000000,
             n == 36 && regs[35] == '\n' ? regs : "missing\n");
    put("/dev/kmsg", line);
    if (usb)
        put("/dev/ttyGS0", line);
}

""")
    for anchor, call in [('    put("/dev/kmsg", "<5>ZL1-PROBE init', '    sample_regs(0);'),
                         ('        if (wdt_report)', '        sample_regs(1);')]:
        if src.count(anchor) != 1:
            raise ValueError("unexpected probe")
        src = src.replace(anchor, call + "\n" + anchor)
    return src


def audit_driver(src):
    src = driver(src)
    reset = "writel(1, wdt_addr(wdt, WDT_RST));"
    if src.count(reset) != 3 or src.count("struct qcom_wdt {") != 1:
        raise ValueError("unexpected reset sites")
    return (src.replace("struct qcom_wdt {", "struct qcom_wdt {\n\tatomic_t reset_count;")
            .replace(reset, reset + "\n\tatomic_inc(&wdt->reset_count);")
            .replace(r'%08x\n", en, sts, bark, bite);',
                     r'%08x %08x\n", en, sts, bark, bite, atomic_read(&wdt->reset_count));'))


def audit_pid1(src):
    src = pid1(src)
    old = "        sample_regs(1);\n"
    if src.count(old) != 1 or src.count("        sleep(1);") != 2:
        raise ValueError("unexpected sampling loop")
    return (src.replace(old, "").replace("n == 36 && regs[35]", "n == 45 && regs[44]")
            .replace("        sleep(1);", """        for (int i = 0; i < 10; i++) {
            sample_regs(1);
            usleep(100000);
        }""", 1))


if __name__ == "__main__":
    print({"driver": driver, "pid1": pid1, "audit-driver": audit_driver,
           "audit-pid1": audit_pid1}[sys.argv[1]](
        Path(sys.argv[2]).read_text()), end="")
