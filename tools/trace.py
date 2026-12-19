#!/usr/bin/env python3
"""Generate an instrumented copy of the X720 DVT1 probe for ACK 6.18.68."""
import argparse
import hashlib
from pathlib import Path


ACK_MAIN = "144ef9c1ada542c39118f6f99439d8d3ed70d3f883aa7bdd97425440944852d0"
BOARD = "msm8996pro-leeco-zl1-dvt1.dts"
RAM = """
/* The modem is disabled. Keep the whole 2 MiB MBA carveout reserved.
 * The 3.18 recovery kernel rounds 384 KiB down to 256 KiB for the
 * console, reserves 128 KiB for pmsg and does not parse ftrace-size.
 */
&mba_mem {
	reg = <0 0x91500000 0 0xa0000>;
};

/ {
	reserved-memory {
		ramoops@915a0000 {
			compatible = "ramoops";
			reg = <0 0x915a0000 0 0x40000>;
			console-size = <0x40000>;
			no-map;
		};

		memory@915e0000 {
			reg = <0 0x915e0000 0 0x120000>;
			no-map;
		};
	};
};
"""
EXTRA = """CONFIG_MISC_FILESYSTEMS=y
CONFIG_PSTORE=y
CONFIG_PSTORE_CONSOLE=y
CONFIG_PSTORE_RAM=y
CONFIG_PSTORE_COMPRESS=n
"""
RESTART_REASON = """
/ {
	restart-reason@66bf65c {
		compatible = "qcom,msm-imem-restart_reason";
		reg = <0 0x066bf65c 0 4>;
	};
};
"""
RETURN_FASTBOOT = """static void __init zl1_return_fastboot(void)
{
	struct device_node *np;
	struct resource res;
	void __iomem *base;

	if (!of_machine_is_compatible("leeco,zl1-dvt1"))
		return;
	np = of_find_node_by_path("/restart-reason@66bf65c");
	if (!np)
		return;
	if (!of_device_is_compatible(np, "qcom,msm-imem-restart_reason") ||
	    of_address_to_resource(np, 0, &res) ||
	    res.start != 0x066bf65c || resource_size(&res) != 4) {
		of_node_put(np);
		return;
	}
	base = of_iomap(np, 0);
	of_node_put(np);
	if (!base)
		return;
	writel(0x77665500U, base);
	if (readl(base) == 0x77665500U)
		pr_warn("ZL1V4-FASTBOOT\\n");
	iounmap(base);
}

"""


def instrument(main, steps=False, return_fastboot=False):
    if return_fastboot and not steps:
        raise ValueError("--return-fastboot requires --steps")
    if hashlib.sha256(main).hexdigest() != ACK_MAIN:
        raise ValueError("Use the pristine init/main.c from the pinned ACK tree")
    code = main.decode()
    for line, name in (("setup_arch(&command_line);", "DT"), ("init_IRQ();", "IRQ"),
                       ("time_init();", "TIME"), ("do_initcalls();", "INITCALL")):
        anchor = "\n\t" + line + "\n"
        if code.count(anchor) != 1:
            raise ValueError("Ambiguous kernel stage " + name)
        block = anchor + f'\tpr_warn("ZL1V4-{name}\\n");\n'
        if name == "DT":
            block = '\n\tpr_warn("ZL1V4-BEGIN\\n");' + block
        code = code.replace(anchor, block)
    if steps:
        old = ("\tfor (fn = initcall_levels[level]; "
               "fn < initcall_levels[level+1]; fn++)\n"
               "\t\tdo_one_initcall(initcall_from_entry(fn));\n")
        if code.count(old) != 1:
            raise ValueError("Ambiguous initcall loop")
        warn = 'pr_warn("ZL1STEP-%03u-%03u!\\n", tag, 511U - tag);'
        new = ("\tfor (fn = initcall_levels[level]; "
               "fn < initcall_levels[level+1]; fn++) {\n"
               "\t\tunsigned int tag = "
               "(unsigned int)(fn - __initcall0_start) * 2 + 1;\n"
               "\t\tif (tag <= 510U) {\n"
               f"\t\t\t{warn}\n\t\t\t{warn}\n"
               "\t\t}\n"
               "\t\tdo_one_initcall(initcall_from_entry(fn));\n"
               "\t\ttag++;\n"
               "\t\tif (tag <= 510U) {\n"
               f"\t\t\t{warn}\n\t\t\t{warn}\n"
               "\t\t}\n"
               "\t}\n")
        code = code.replace(old, new)
    if return_fastboot:
        include = "#include <linux/io.h>\n"
        if code.count(include) != 1:
            raise ValueError("Ambiguous io.h include")
        code = code.replace(
            include,
            include + "#include <linux/of.h>\n#include <linux/of_address.h>\n")
        initcalls = "static void __init do_initcalls(void)\n{"
        if code.count(initcalls) != 1:
            raise ValueError("Ambiguous do_initcalls definition")
        code = code.replace(initcalls, RETURN_FASTBOOT + initcalls)
        start = code.index(initcalls)
        brace = code.index("{", start)
        depth, end = 0, brace
        while end < len(code):
            if code[end] == "{":
                depth += 1
            elif code[end] == "}":
                depth -= 1
                if depth == 0:
                    end += 1
                    break
            end += 1
        body = code[start:end]
        call = "\tcommand_line = kzalloc(len, GFP_KERNEL);\n"
        if body.count(call) != 1:
            raise ValueError("Ambiguous fastboot call site")
        body = body.replace(call, "\tzl1_return_fastboot();\n" + call)
        code = code[:start] + body + code[end:]
    return code


def generate(main, board, config, out, steps=False, return_fastboot=False):
    code = instrument(main.read_bytes(), steps=steps,
                      return_fastboot=return_fastboot)
    base, options = board.read_text(), config.read_text()
    if (board.name != BOARD or '#include "msm8996pro.dtsi"' not in base or
            'model = "LeEco Le Pro3 X720 (DVT1)";' not in base or
            "&mba_mem" in base or "ramoops@" in base):
        raise ValueError("Expected the unmodified DVT1 probe board")
    if ("CONFIG_RELOCATABLE=y" not in options.splitlines() or
            "CONFIG_PSTORE" in options or "CONFIG_MISC_FILESYSTEMS" in options):
        raise ValueError("Expected the original relocatable probe configuration")
    out.mkdir(mode=0o700)
    (out / "main.c").write_text(code)
    (out / BOARD).write_text(
        base.rstrip() + "\n" + RAM +
        (RESTART_REASON if return_fastboot else ""))
    (out / "probe.config").write_text(options.rstrip() + "\n" + EXTRA)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("main", "board", "config", "out"):
        parser.add_argument("--" + arg, type=Path, required=True)
    parser.add_argument("--steps", action="store_true")
    parser.add_argument("--return-fastboot", dest="return_fastboot",
                        action="store_true")
    args = parser.parse_args()
    if args.return_fastboot and not args.steps:
        parser.error("--return-fastboot requires --steps")
    generate(**vars(args))
