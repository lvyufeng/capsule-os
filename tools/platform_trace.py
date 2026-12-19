#!/usr/bin/env python3
"""Instrument device registration inside ACK 6.18.68 initcall 107.

Use --pinctrl ONLY with the plain trace.py build, never with --steps.
The GPIO markers reuse the space for initcalls 1 through 304.
"""
import argparse
from hashlib import sha256
from pathlib import Path
import re

PLATFORM_SHA256 = "67557f81563a13b6347e449a3c7aa8acfac4cd3da67c55d433f0163df3d92100"
PINCTRL_SHA256 = "69ed7cbb71cc523470c63e8283105f6e78207f941759801e80a98888773f65ff"
FIRST = 347
HELPERS = r"""
static unsigned int zl1_node_tag(const struct device_node *np)
{
	static const char *const paths[] = {
@PATHS@
	};
	char path[96];
	unsigned int i;
	int n;

	if (!of_machine_is_compatible("leeco,zl1-dvt1"))
		return 0;
	n = snprintf(path, sizeof(path), "%pOF", np);
	if (n <= 0 || n >= (int)sizeof(path))
		return 0;
	for (i = 0; i < ARRAY_SIZE(paths); i++)
		if (!strcmp(paths[i], path))
			return @FIRST@U + 2 * i;
	return 0;
}

static void zl1_stamp_node(unsigned int tag)
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		pr_warn("ZL1STEP-%03u-%03u!\n", tag, 511U - tag);
}

"""


def labels(paths: list[str]) -> list[str]:
    if not 1 <= len(paths) <= (511 - FIRST) // 2 or len(set(paths)) != len(paths):
        raise ValueError("expected 1 to 82 unique node paths")
    for path in paths:
        if (len(path) >= 96 or not re.fullmatch(r"/[A-Za-z0-9_,.@+/-]+", path)
                or any(p in ("", ".", "..") for p in path[1:].split("/"))):
            raise ValueError(f"invalid device-tree path {path!r}")
    return [f"{FIRST + 2*i + j:03d} {name} {edge}"
            for i, name in enumerate(paths)
            for j, edge in enumerate(("enter", "exit"))]


def pinctrl_trace(path: Path):
    raw = path.read_bytes()
    if sha256(raw).hexdigest() != PINCTRL_SHA256:
        raise ValueError("expected the pristine ACK 6.18.68 pinctrl-msm.c")
    code = raw.decode()
    helper = r"""static void zl1_gpio_tag(unsigned int tag)
{
	unsigned int i;

	if (of_machine_is_compatible("leeco,zl1-dvt1"))
		for (i = 0; i < 4; i++)
			pr_warn("ZL1STEP-%03u-%03u!\n", tag, 511U - tag);
}

"""
    signature = "static int msm_gpio_get_direction(struct gpio_chip *chip, unsigned int offset)"
    if code.count(signature) != 1:
        raise ValueError("unexpected get_direction signature")
    start = code.index(signature)
    end = code.index("\n}", start)
    body = code[start:end]
    read = "\tval = msm_readl_ctl(pctrl, g);"
    if body.count(read) != 1:
        raise ValueError("unexpected get_direction implementation")
    body = body.replace(read, "\tif (offset < 150)\n\t\tzl1_gpio_tag(2U * offset + 1);\n"
                        + read + "\n\tif (offset < 150)\n\t\tzl1_gpio_tag(2U * offset + 2);")
    code = code[:start] + helper + body + code[end:]
    names = [f"gpio{i}" for i in range(150)]
    for name, args in (("devm_gpiochip_add_data", "pctrl->dev, &pctrl->chip, pctrl"),
                       ("msm_gpio_init", "pctrl")):
        call = f"\tret = {name}({args});"
        if code.count(call) != 1:
            raise ValueError(f"unexpected {name} call")
        tag = len(names) * 2 + 1
        code = code.replace(call, f"\tzl1_gpio_tag({tag});\n{call}\n\tzl1_gpio_tag({tag+1});")
        names.append(name)
    table = [f"{2*i+j:03d} {name} {edge}" for i, name in enumerate(names)
             for j, edge in enumerate(("enter", "exit"), 1)]
    return code, table


def generate(source: Path, paths: Path, out: Path, pinctrl=None):
    raw = source.read_bytes()
    if sha256(raw).hexdigest() != PLATFORM_SHA256:
        raise ValueError("expected the pristine ACK 6.18.68 drivers/of/platform.c")
    nodes = paths.read_text().splitlines()
    table = labels(nodes)
    entries = "\n".join(f'\t\t"{p}",' for p in nodes)
    helpers = HELPERS.replace("@PATHS@", entries).replace("@FIRST@", str(FIRST))
    code = raw.decode()
    comment = "/**\n * of_platform_device_create_pdata -"
    debug = '\tpr_debug("create platform device: %pOF\\n", np);'
    alloc = "\tdev = of_device_alloc(np, bus_id, parent);"
    add = "\tif (of_device_add(dev) != 0) {"
    for anchor, new in (
        (comment, helpers + comment),
        (debug, "\tunsigned int tag;\n\tint result;\n\n" + debug),
        (alloc, "\ttag = zl1_node_tag(np);\n\tif (tag)\n\t\tzl1_stamp_node(tag);\n" + alloc),
        (add, "\tresult = of_device_add(dev);\n\tif (tag)\n\t\tzl1_stamp_node(tag + 1);\n"
              "\tif (result != 0) {"),
    ):
        if code.count(anchor) != 1:
            raise ValueError("ambiguous platform registration site")
        code = code.replace(anchor, new)
    if pinctrl is not None:
        pin_code, lines = pinctrl_trace(pinctrl)
    out.mkdir(mode=0o700)
    (out / "platform.c").write_text(code)
    (out / "nodes.txt").write_text("\n".join(table) + "\n")
    if pinctrl is not None:
        (out / "pinctrl-msm.c").write_text(pin_code)
        (out / "gpio.txt").write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for option in ("source", "paths", "out"):
        cli.add_argument("--" + option, type=Path, required=True)
    cli.add_argument("--pinctrl", type=Path)
    generate(**vars(cli.parse_args()))
