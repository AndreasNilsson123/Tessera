#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""Checks modules/<name>/module.json, the one place a building block declares what it is and what it needs (docs/engine-plan.md).

  * every module.json has the fields below, and its name is its directory's name;
  * every dependency exists, there is no cycle, and a module only depends on a LOWER layer (math 1, culling 2, context 3,
    draw 4, post 5), so the stack stays a stack;
  * a cpu_only module (no GPU, no GL header) depends only on cpu_only modules, so it can be exported and tested anywhere;
  * the files a module names (its source manifest, its extra files) exist.

Not checked yet: that a cpu_only module's own sources include no GL or Tessera header. There is no such module until math (E1);
the check goes in with it, because it needs that module's file list.

  check-modules.py [--root DIR]     check a tree (default: this repository)
  check-modules.py --self-test      mutate copies and require each mutation to be reported
  check-modules.py --resolve a,b    print the modules a request needs, dependencies first

Exit status 0 = clean, 1 = problems, 2 = usage.
"""
import copy
import json
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_ROOT = os.path.dirname(HERE)
FIELDS = {"schema": int, "name": str, "layer": int, "cpu_only": bool, "depends": list, "sources": str, "extra": list}


def load(root):
    """{name: module dict} from modules/*/module.json; the directory name is kept as '_dir' for the name check."""
    found = {}
    base = os.path.join(root, "modules")
    for d in sorted(os.listdir(base)) if os.path.isdir(base) else []:
        path = os.path.join(base, d, "module.json")
        if os.path.isfile(path):
            with open(path, encoding="utf-8") as f:
                m = json.load(f)
            m["_dir"] = d
            found[m.get("name", d)] = m
    return found


def resolve(mods, wanted):
    """The wanted modules and everything they depend on, dependencies first. Raises KeyError for an unknown name."""
    order, seen = [], set()

    def visit(n):
        if n in seen:
            return
        seen.add(n)
        for d in mods[n]["depends"]:
            visit(d)
        order.append(n)

    for n in wanted:
        visit(n)
    return order


def check(root, mods=None):
    mods = load(root) if mods is None else mods
    problems = []
    if not mods:
        return ["modules/ holds no module.json"]
    for n, m in mods.items():
        for field, typ in FIELDS.items():
            if not isinstance(m.get(field), typ) or (typ is int and isinstance(m.get(field), bool)):
                problems.append(f"{n}: field '{field}' is missing or not a {typ.__name__}")
        if m.get("_dir") != n:
            problems.append(f"{n}: the name does not match its directory modules/{m.get('_dir')}")
    if problems:
        return problems  # the rest reads these fields
    for n, m in mods.items():
        for d in m["depends"]:
            if d not in mods:
                problems.append(f"{n}: depends on '{d}', which is not a module")
            elif mods[d]["layer"] >= m["layer"]:
                problems.append(f"{n} (layer {m['layer']}) depends on {d} (layer {mods[d]['layer']}): only lower layers may be used")
            elif m["cpu_only"] and not mods[d]["cpu_only"]:
                problems.append(f"{n} is cpu_only but depends on {d}, which is not")
        for p in [m["sources"]] + m["extra"]:
            if not os.path.isfile(os.path.join(root, p)):
                problems.append(f"{n}: names {p}, which does not exist")
    # With the layer rule a cycle cannot exist, but say so if it does (a layer typo cannot hide one).
    for n in mods:
        stack, seen = list(mods[n]["depends"]), set()
        while stack:
            d = stack.pop()
            if d == n:
                problems.append(f"{n}: depends on itself through a cycle")
                break
            if d in mods and d not in seen:
                seen.add(d)
                stack.extend(mods[d]["depends"])
    return problems


def self_test():
    failures = []
    real = load(DEFAULT_ROOT)
    if check(DEFAULT_ROOT, real):
        failures.append("the repository's own modules do not pass: " + "; ".join(check(DEFAULT_ROOT, real)))

    def fake(name, layer, cpu, deps):
        return {"schema": 1, "name": name, "layer": layer, "cpu_only": cpu, "depends": deps, "sources": "cmake/sources.json",
                "extra": [], "_dir": name}

    good = {"math": fake("math", 1, True, []), "culling": fake("culling", 2, True, ["math"]),
            "context": fake("context", 3, False, []), "draw": fake("draw", 4, False, ["math", "context"])}
    if check(DEFAULT_ROOT, good):
        failures.append(f"a valid four-module stack was refused: {check(DEFAULT_ROOT, good)}")
    if resolve(good, ["draw"]) != ["math", "context", "draw"] or resolve(good, ["culling"]) != ["math", "culling"]:
        failures.append("resolve does not return a module and its dependencies, dependencies first")

    def refuses(label, mutate, expect):
        mods = copy.deepcopy(good)
        mutate(mods)
        out = " | ".join(check(DEFAULT_ROOT, mods))
        if expect not in out:
            failures.append(f"'{label}': expected a problem containing {expect!r}, got {out!r}")

    refuses("unknown dependency", lambda m: m["draw"]["depends"].append("ghost"), "'ghost', which is not a module")
    refuses("depends upward", lambda m: m["math"]["depends"].append("draw"), "only lower layers")
    refuses("same layer", lambda m: m["culling"].update(layer=1), "only lower layers")
    refuses("cpu_only on a GPU module", lambda m: m["math"].update(cpu_only=False), "cpu_only but depends on math")
    refuses("a cycle through a wrong layer", lambda m: (m["math"].update(layer=9), m["math"]["depends"].append("culling")),
            "through a cycle")
    refuses("name differs from directory", lambda m: m["math"].update(_dir="maths"), "does not match its directory")
    refuses("missing field", lambda m: m["math"].pop("layer"), "'layer' is missing")
    refuses("layer is a bool", lambda m: m["math"].update(layer=True), "'layer' is missing")
    refuses("named file missing", lambda m: m["math"]["extra"].append("no/such/file"), "no/such/file")
    with tempfile.TemporaryDirectory() as tmp:
        if check(tmp) != ["modules/ holds no module.json"]:
            failures.append("an empty tree is not reported")
    try:
        resolve(good, ["ghost"])
        failures.append("resolve accepted an unknown module")
    except KeyError:
        pass
    if failures:
        for f in failures:
            print("self-test FAILED:", f)
        return 1
    print("self-test passed: a valid stack, resolve order, 9 mutations, an empty tree")
    return 0


def main(argv):
    root, resolve_arg = DEFAULT_ROOT, None
    args = list(argv)
    if "--self-test" in args:
        return self_test()
    if "--root" in args:
        i = args.index("--root")
        root = args[i + 1]
    if "--resolve" in args:
        resolve_arg = args[args.index("--resolve") + 1]
    elif any(a.startswith("--") and a != "--root" for a in args):
        print(__doc__)
        return 2
    problems = check(root)
    for p in problems:
        print("check-modules:", p)
    if problems:
        return 1
    if resolve_arg:
        print(",".join(resolve(load(root), resolve_arg.split(","))))
    else:
        print("modules ok:", ", ".join(sorted(load(root))))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
