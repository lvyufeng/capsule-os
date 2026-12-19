#!/usr/bin/env python3
"""Resolve ZL1STEP records with the matching ARM64 PREL32 System.map."""
import argparse
from pathlib import Path


def stages(text: str) -> list[str]:
    bounds = {}
    entries = []
    for line in text.splitlines():
        fields = line.split()
        if len(fields) != 3:
            continue
        addr, _, symbol = fields
        if symbol in ("__initcall0_start", "__initcall_end"):
            if symbol in bounds:
                raise ValueError(f"duplicate {symbol}")
            bounds[symbol] = int(addr, 16)
        elif symbol.startswith("__initcall__"):
            entries.append((int(addr, 16), symbol))
    if len(bounds) != 2:
        raise ValueError("missing initcall bounds")
    start, end = bounds["__initcall0_start"], bounds["__initcall_end"]
    if start < 0 or start % 4 or end % 4 or not 4 <= end - start <= 255 * 4:
        raise ValueError("invalid PREL32 initcall range")
    table = sorted((a, s) for a, s in entries if start <= a < end)
    if [a for a, _ in table] != list(range(start, end, 4)):
        raise ValueError("missing, unaligned or duplicate initcall entry")
    return [f"{2*i+j:03d} {name} {edge}"
            for i, (_, name) in enumerate(table)
            for j, edge in ((1, "enter"), (2, "exit"))]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("system_map", type=Path)
    parser.add_argument("step", nargs="?", help="last observed decimal step")
    args = parser.parse_args()
    try:
        lines = stages(args.system_map.read_text())
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    if args.step is None:
        print(*lines, sep="\n")
    else:
        s = args.step
        if not (s.isascii() and s.isdecimal() and len(s) <= 3
                and 1 <= int(s) <= len(lines)):
            parser.error(f"expected a decimal step between 1 and {len(lines)}")
        for i in range(max(1, int(s)-2), min(len(lines), int(s)+2)+1):
            print(">" if i == int(s) else " ", lines[i-1])
