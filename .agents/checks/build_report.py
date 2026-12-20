#!/usr/bin/env python3
"""Compact memory report of a Zephyr build, parsed from the linker map.

Usage: build_report.py <app> [--top N] [--section NAME] [--lib NAME]
Default: internal SRAM by output section and by library, plus the largest input sections.
--section limits to one output section (e.g. .dram0.data); --lib to one library or object.
"""
import argparse
import collections
import pathlib
import re
import sys

SRAM = (0x2F000000, 0x2F080000)
OUT = re.compile(r'^(\.[\w.]+)(?:\s+0x([0-9a-f]+)\s+0x([0-9a-f]+))?')
IN = re.compile(r'^ (\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$')
NAME_ONLY = re.compile(r'^ (\.\S+|COMMON)$')
CONT = re.compile(r'^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$')
FILL = re.compile(r'^ \*fill\*\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)')


def origin(path):
    """Split 'dir/lib.a(obj.o)' into (library or object, object)."""
    m = re.match(r'(?:.*/)?([^/]+\.a)\((.+)\)$', path)
    if m:
        return m.group(1), m.group(2)
    base = path.rsplit('/', 1)[-1]
    return base, base


def parse(map_file):
    """Yield (output section, input section, address, size, lib, object) for SRAM."""
    out, pending, started = None, None, False
    for line in map_file.read_text(errors='replace').splitlines():
        if not started:
            started = line.startswith('Linker script and memory map')
            continue
        m = OUT.match(line)
        if m:
            out, pending = m.group(1), None
            continue
        m = FILL.match(line)
        if m:
            addr, size = int(m.group(1), 16), int(m.group(2), 16)
            if SRAM[0] <= addr < SRAM[1] and size:
                yield out, '*fill*', addr, size, '(padding)', ''
            continue
        m = IN.match(line)
        if m:
            name, addr, size, path = m.groups()
        elif pending and (m := CONT.match(line)):
            name = pending
            addr, size, path = m.groups()
        else:
            m = NAME_ONLY.match(line)
            pending = m.group(1) if m else None
            continue
        pending = None
        addr, size = int(addr, 16), int(size, 16)
        if SRAM[0] <= addr < SRAM[1] and size:
            yield (out, name, addr, size, *origin(path))


def table(title, rows, top):
    """Print the largest rows of a {key: bytes} mapping."""
    print(f'\n## {title}')
    ordered = sorted(rows.items(), key=lambda kv: -kv[1])
    for key, size in ordered[:top]:
        print(f'{size:>8}  {key}')
    rest = sum(size for _, size in ordered[top:])
    if rest:
        print(f'{rest:>8}  ({len(ordered) - top} more)')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('app')
    ap.add_argument('--top', type=int, default=20)
    ap.add_argument('--section')
    ap.add_argument('--lib')
    args = ap.parse_args()
    root = pathlib.Path(__file__).resolve().parents[2]
    maps = [p for p in (root / 'build' / args.app).glob('**/zephyr/zephyr.map')
            if 'mcuboot' not in p.parts and not any('lpcore' in x for x in p.parts[-3:])]
    if not maps:
        sys.exit(f'no zephyr.map under build/{args.app}: build it first')
    rows = [r for r in parse(maps[0])
            if (not args.section or r[0] == args.section)
            and (not args.lib or args.lib in (r[4], r[5]))]
    by_sec, by_lib, by_sym = (collections.Counter() for _ in range(3))
    for out, name, _, size, lib, obj in rows:
        by_sec[out] += size
        by_lib[lib] += size
        by_sym[f'{out:<14} {name}  [{lib}:{obj}]'] += size
    print(f'# {args.app}: internal SRAM {sum(by_sec.values())} B')
    table('Output sections', by_sec, 20)
    table('Libraries', by_lib, args.top)
    table('Largest input sections', by_sym, args.top)


if __name__ == '__main__':
    main()
