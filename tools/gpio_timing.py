#!/usr/bin/env python3
"""Offline generator for the ZL1 gpiochip timing variant of gpiolib.c."""

import argparse
import hashlib
import re
from pathlib import Path

SOURCE_SHA256 = (
    "58e2fd1a0852405715149ca5a76a1b963023dd5ab8d82fe9917cf5435159dd2d"
)
FULL_RING = 150

# Single timing source: loop index -> milliseconds inserted at that point.
# The FULL_RING entry is emitted after the loop.
TIMING_POINTS = (
    (0, 1600),
    (1, 1200),
    (81, 1200),
    (82, 1200),
    (FULL_RING, 1200),
)

# Cumulative delay after the timing point at offset, including the
# post-loop sleep at the completed-ring sentinel.
EXPECTED_MS = tuple(
    sum(delay for point, delay in TIMING_POINTS if point <= offset)
    for offset in range(FULL_RING + 1)
)

SIGNATURE = (
    b"int gpiochip_add_data_with_key(struct gpio_chip *gc, void *data,"
)
LOOP_ANCHOR = (
    b"\tfor (desc_index = 0; desc_index < gc->ngpio; desc_index++) {\n"
    b"\t\tstruct gpio_desc *desc = &gdev->descs[desc_index];"
)
POST_LOOP_ANCHOR = b"\tret = of_gpiochip_add(gc);"
BASE_DECL_RE = re.compile(
    rb"(?m)^([ \t]*)int[ \t]+base[ \t]*=[ \t]*0;"
)
INCLUDES = b"#include <linux/delay.h>\n#include <linux/of.h>\n"
ZL1_CONDITION = (
    f"gc->ngpio == {FULL_RING} && gc->parent && "
    'of_machine_is_compatible("leeco,zl1-dvt1") && '
    'of_device_is_compatible(gc->parent->of_node, "qcom,msm8996-pinctrl")'
)
ASSIGNMENT = f"\tzl1_timing = {ZL1_CONDITION};\n".encode("ascii")


def expected_ms(offset: int) -> int:
    """Return cumulative added milliseconds on entry to ``offset``."""
    if (
        not isinstance(offset, int)
        or isinstance(offset, bool)
        or not 0 <= offset <= FULL_RING
    ):
        raise ValueError(f"offset must be an integer in 0..{FULL_RING}")
    return EXPECTED_MS[offset]


def _matching_brace(source: bytes, start: int) -> int:
    depth = 0
    pos = start
    while pos < len(source):
        if source.startswith(b"//", pos):
            newline = source.find(b"\n", pos + 2)
            if newline < 0:
                break
            pos = newline + 1
            continue
        if source.startswith(b"/*", pos):
            end = source.find(b"*/", pos + 2)
            if end < 0:
                raise ValueError("unterminated comment in gpiochip function")
            pos = end + 2
            continue
        char = source[pos]
        if char in (ord('"'), ord("'")):
            quote = char
            pos += 1
            while pos < len(source):
                if source[pos] == ord("\\"):
                    pos += 2
                elif source[pos] == quote:
                    pos += 1
                    break
                else:
                    pos += 1
            else:
                raise ValueError("unterminated literal in gpiochip function")
            continue
        if char == ord("{"):
            depth += 1
        elif char == ord("}"):
            depth -= 1
            if depth == 0:
                return pos
        pos += 1
    raise ValueError("unterminated gpiochip function body")


def _function_bounds(source: bytes):
    if source.count(SIGNATURE) != 1:
        raise ValueError("gpiochip_add_data_with_key signature is not unique")
    signature = source.index(SIGNATURE)
    open_brace = source.find(b"{", signature + len(SIGNATURE))
    if open_brace < 0:
        raise ValueError("missing gpiochip_add_data_with_key body")
    return signature, open_brace + 1, _matching_brace(source, open_brace)


def _unique(body: bytes, anchor: bytes, label: str) -> int:
    count = body.count(anchor)
    if count != 1:
        raise ValueError(
            f"{label} anchor must occur once in the function body (found {count})"
        )
    return body.index(anchor)


def _render_delays():
    loop_lines = []
    final_lines = []
    for index, delay in TIMING_POINTS:
        if index == FULL_RING:
            final_lines.append(f"\tif (zl1_timing)\n\t\tmsleep({delay});\n")
        else:
            loop_lines.append(
                f"\t\tif (zl1_timing && desc_index == {index})\n"
                f"\t\t\tmsleep({delay});"
            )
    if len(final_lines) != 1:
        raise ValueError("timing table needs exactly one post-loop entry")
    loop_block = b"\n" + b"\n".join(
        line.encode("ascii") for line in loop_lines
    )
    return loop_block, final_lines[0].encode("ascii")


def generate(source: bytes) -> bytes:
    """Validate ``source`` and return the instrumented gpiolib.c bytes."""
    digest = hashlib.sha256(source).hexdigest()
    if digest != SOURCE_SHA256:
        raise ValueError(
            f"source SHA256 mismatch: expected {SOURCE_SHA256}, got {digest}"
        )

    signature_pos, body_start, close_brace = _function_bounds(source)
    body = source[body_start:close_brace]

    base_matches = list(BASE_DECL_RE.finditer(body))
    if len(base_matches) != 1:
        raise ValueError(
            "int base = 0 anchor must occur once in the function body "
            f"(found {len(base_matches)})"
        )
    base_match = base_matches[0]
    loop_rel = _unique(body, LOOP_ANCHOR, "gpiochip loop")
    post_rel = _unique(body, POST_LOOP_ANCHOR, "of_gpiochip_add")

    base_pos = body_start + base_match.start()
    loop_pos = body_start + loop_rel
    desc_end = loop_pos + len(LOOP_ANCHOR)
    post_pos = body_start + post_rel
    loop_open = loop_pos + LOOP_ANCHOR.index(b"{")
    loop_close = _matching_brace(source, loop_open)

    if not (base_pos < loop_pos < desc_end < post_pos):
        raise ValueError("timing anchors are out of order")
    if post_pos <= loop_close:
        raise ValueError("of_gpiochip_add anchor is not after the loop")
    if source[loop_close + 1:post_pos].strip():
        raise ValueError(
            "of_gpiochip_add anchor does not immediately follow the loop"
        )

    loop_delays, final_delay = _render_delays()
    declaration = base_match.group(1) + b"bool zl1_timing;\n"
    edits = (
        (signature_pos, INCLUDES),
        (base_pos, declaration),
        (loop_pos, ASSIGNMENT),
        (desc_end, loop_delays),
        (post_pos, final_delay),
    )

    output = bytearray()
    cursor = 0
    for position, insertion in sorted(edits, key=lambda edit: edit[0]):
        if position < cursor:
            raise ValueError("overlapping timing insertions")
        output.extend(source[cursor:position])
        output.extend(insertion)
        cursor = position
    output.extend(source[cursor:])
    return bytes(output)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(
        description="Generate the bounded ZL1 gpiochip timing gpiolib.c."
    )
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args(argv)

    try:
        source = args.source.read_bytes()
    except OSError as exc:
        parser.exit(1, f"error: cannot read {args.source}: {exc}\n")
    try:
        generated = generate(source)
    except ValueError as exc:
        parser.exit(1, f"error: {exc}\n")

    if args.out.resolve() == args.source.resolve():
        parser.exit(1, "error: --out must not be the source file\n")
    try:
        with args.out.open("xb") as stream:
            stream.write(generated)
    except FileExistsError:
        parser.exit(1, f"error: refusing to overwrite existing {args.out}\n")
    except OSError as exc:
        parser.exit(1, f"error: cannot write {args.out}: {exc}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
