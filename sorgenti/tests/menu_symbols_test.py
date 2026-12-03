#!/usr/bin/env python3
"""Every handler named by a menu JSON must resolve at run time (RG-MENU-SYMBOLS).

The game loads data_json/menus/*.json over the compiled menus (SWOS_MENU_JSON, default
on). A name missing from the symbol registry becomes a NULL callback without any
visible error: the entry is drawn empty and cannot be selected.
"""
import glob
import json
import os
import re
import sys

SRC = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(SRC)


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def funcs(node):
    if isinstance(node, dict):
        for key, value in node.items():
            if key == "func" and isinstance(value, str) and re.fullmatch(r"[A-Za-z_]\w*", value):
                yield value
            yield from funcs(value)
    elif isinstance(node, list):
        for value in node:
            yield from funcs(value)


def main():
    registry = re.findall(r'^\s*\{ "([^"]+)",', read(os.path.join(SRC, "src", "menu_symbols.c")), re.M)
    errors = []
    if registry != sorted(registry, key=str.encode):
        errors.append("menu_symbols.c is not sorted (it is searched with bsearch)")
    known = set(registry)
    # tables registered at run time by modules with JSON-only menus
    for path in glob.glob(os.path.join(SRC, "src", "*.c")):
        text = read(path)
        if "MenuJson_RegisterSymbols" in text:
            known.update(re.findall(r'\{\s*"([A-Za-z_]\w*)"\s*,', text))
    menus = glob.glob(os.path.join(ROOT, "data_json", "menus", "*.json"))
    if not menus:
        errors.append("no menu JSON found")
    for path in menus:
        for name in sorted(set(funcs(json.loads(read(path)))) - known):
            errors.append("%s: handler '%s' is not registered" % (os.path.basename(path), name))
    for error in errors:
        print("FAIL " + error)
    if not errors:
        print("menu symbols OK: %d menus" % len(menus))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
