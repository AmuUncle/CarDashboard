#!/usr/bin/env python3
"""HYC map static ledger.

Aggregates each .obj contribution per linker section, and by component (.a library).
CRITICAL: only the REAL linked region is counted. GNU ld maps contain a
"Discarded input sections" block (unreferenced sections, address 0x00000000);
counting those gives false positives (e.g. LVGL 64KiB that is NOT linked).

Usage:
    python tools/map_audit.py build/HYC.map
    python tools/map_audit.py build/HYC.map --components
"""
import re, sys, collections

MAP = sys.argv[1] if len(sys.argv) > 1 else "build/HYC.map"
MODE = sys.argv[2] if len(sys.argv) > 2 else ""

sec_re = re.compile(r'^\.([A-Za-z0-9_.]+)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)')
sym_re = re.compile(r'0x[0-9a-fA-F]+\s+0x([0-9a-fA-F]+)\s+(\S+\.a\([^)]+\)|\S+\.obj)\s*$')

# phase gate: discard everything until "Memory Configuration" (end of Discarded block)
in_real = False
cur = None
sections = {}
per_sec = collections.defaultdict(collections.Counter)

with open(MAP, encoding='utf-8', errors='replace') as f:
    for line in f:
        if line.startswith("Memory Configuration"):
            in_real = True
            continue
        if not in_real:
            continue
        m = sec_re.match(line)
        if m:
            name = m.group(1)
            if any(name.startswith(p) for p in ('iram0.', 'dram0.', 'flash.', 'rtc.', 'psram')):
                cur = name
                sections.setdefault(name, int(m.group(3), 16))
            else:
                cur = None
            continue
        m = sym_re.search(line)
        if m and cur:
            per_sec[cur][m.group(2)] += int(m.group(1), 16)

def kb(n):
    return f"{n/1024:,.1f}K"

def lib_of(obj):
    o = obj.replace('\\', '/').split('/')[-1]
    m = re.search(r'(lib[^\s()]+\.a)\(', o)
    return m.group(1) if m else o

print("=== SECTION TOTALS (map header, linked region only) ===")
for s, n in sections.items():
    print(f"  {s:28s} {n:10d}  {kb(n)}")

if MODE == "--components":
    CAT = {'dram0.data': 'DRAM', 'dram0.bss': 'DRAM', 'iram0.text': 'IRAM',
           'flash.text': 'FLASH', 'flash.rodata': 'FLASH', 'flash.appdesc': 'FLASH'}
    agg = collections.defaultdict(collections.Counter)
    for sec, objs in per_sec.items():
        cat = CAT.get(sec)
        if not cat:
            continue
        for obj, sz in objs.items():
            agg[cat][lib_of(obj)] += sz
    for cat in ('DRAM', 'IRAM', 'FLASH'):
        print(f"\n===== {cat} by component (sum={kb(sum(agg[cat].values()))}) =====")
        for lib, sz in agg[cat].most_common(30):
            print(f"  {kb(sz):>10s}  {sz:9d}  {lib}")
else:
    for sec in ('dram0.data', 'dram0.bss', 'iram0.text', 'flash.text', 'flash.rodata'):
        items = per_sec.get(sec)
        if not items:
            continue
        print(f"\n=== {sec} by object (sum={kb(sum(items.values()))}) ===")
        for obj, n in items.most_common(40):
            print(f"  {n:9d}  {kb(n):>10s}  {obj}")
