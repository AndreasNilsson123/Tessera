#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""Checks modules/context/cmake/sources.json, the one list of Tessera's source files (ROADMAP 13.1).

A vendored or SDK copy that is missing one file builds without a backend (or fails far from the cause), so the manifest must be
exactly the contents of modules/context/src/ and modules/context/include/:

  * every file under modules/context/src/ and modules/context/include/ is listed once (except .gitkeep), nothing listed is missing on disk;
  * compile units (.c/.cpp) are listed as "sources", headers and data as "files";
  * every quoted #include in a listed file resolves to a listed file (relative to the including file, to modules/context/src/ or to modules/context/include/);
  * the schema is what modules/context/cmake/TesseraSources.cmake and the SDK generator expect.

  check-sources.py [--root DIR]     check a tree (default: this repository)
  check-sources.py --self-test      mutate a temporary copy and require each mutation to be reported
  check-sources.py --list [--when windows|unix|apple]
                                    print the compile units that apply to a platform (what a no-CMake build compiles)

Exit status 0 = clean, 1 = problems, 2 = usage.
"""
import json
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_ROOT = os.path.dirname(HERE)
MANIFEST = os.path.join("modules", "context", "cmake", "sources.json")
WHEN_VALUES = {"any", "windows", "unix", "apple"}
COMPILE_EXT = (".c", ".cpp", ".cc", ".cxx", ".mm", ".m")
IGNORED_NAMES = {".gitkeep"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)


def load(root):
    with open(os.path.join(root, MANIFEST), encoding="utf-8") as f:
        return json.load(f)


def listed_files(manifest):
    """Every (path, kind, owner) the manifest names; kind is 'public', 'source' or 'file'."""
    out = []
    for p in manifest.get("public_headers", []):
        out.append((p, "public", "public_headers"))
    for c in manifest.get("components", []):
        for p in c.get("sources", []):
            out.append((p, "source", c.get("name", "?")))
        for p in c.get("files", []):
            out.append((p, "file", c.get("name", "?")))
    return out


def files_on_disk(root):
    found = set()
    for top in ("modules/context/src", "modules/context/include"):
        for dirpath, _dirs, names in os.walk(os.path.join(root, top)):
            for n in names:
                if n in IGNORED_NAMES:
                    continue
                rel = os.path.relpath(os.path.join(dirpath, n), root).replace(os.sep, "/")
                found.add(rel)
    return found


def check(root):
    problems = []
    try:
        manifest = load(root)
    except (OSError, ValueError) as e:
        return [f"{MANIFEST}: cannot be read: {e}"]

    if manifest.get("manifest_version") != 1:
        problems.append(f"{MANIFEST}: manifest_version must be 1 (the CMake reader and the SDK generator understand only that)")

    names = set()
    for c in manifest.get("components", []):
        name = c.get("name")
        if not name or not re.fullmatch(r"[a-z][a-z0-9_]*", name):
            problems.append(f"{MANIFEST}: component name {name!r} must be lower-case letters, digits and underscores")
        if name in names:
            problems.append(f"{MANIFEST}: component '{name}' appears twice")
        names.add(name)
        whens = c.get("when")
        if not whens or not isinstance(whens, list) or not set(whens) <= WHEN_VALUES:
            problems.append(f"{MANIFEST}: component '{name}': 'when' must be a non-empty list of {sorted(WHEN_VALUES)}")
        if not c.get("sources"):
            problems.append(f"{MANIFEST}: component '{name}' has no sources")

    listed = listed_files(manifest)
    seen = {}
    for path, kind, owner in listed:
        if "\\" in path or path.startswith("/") or ".." in path.split("/"):
            problems.append(f"{MANIFEST}: '{path}' must be a relative path with forward slashes and no '..'")
        if path in seen:
            problems.append(f"{MANIFEST}: '{path}' is listed twice ({seen[path]} and {owner})")
        seen[path] = owner
        if not os.path.isfile(os.path.join(root, path)):
            problems.append(f"{MANIFEST}: '{path}' ({owner}) does not exist")
        if kind == "source" and not path.endswith(COMPILE_EXT):
            problems.append(f"{MANIFEST}: '{path}' is under 'sources' but is not a compile unit")
        if kind in ("file", "public") and path.endswith(COMPILE_EXT):
            problems.append(f"{MANIFEST}: '{path}' is a compile unit and must be under 'sources', not 'files'")
        if kind == "public" and not path.startswith("modules/context/include/"):
            problems.append(f"{MANIFEST}: public header '{path}' must be under modules/context/include/")
        if kind != "public" and not path.startswith("modules/context/src/"):
            problems.append(f"{MANIFEST}: '{path}' ({owner}) must be under modules/context/src/ (only public_headers live in include/)")

    disk = files_on_disk(root)
    for path in sorted(disk - set(seen)):
        problems.append(f"{path}: exists but is not listed in {MANIFEST} (a vendored copy would silently lack it)")

    # Every quoted include of a listed file must land on a listed file.
    for path in sorted(p for p in seen if p.endswith((".cpp", ".hpp", ".h", ".c", ".def"))):
        full = os.path.join(root, path)
        if not os.path.isfile(full):
            continue
        with open(full, encoding="utf-8", errors="replace") as f:
            text = f.read()
        for inc in INCLUDE_RE.findall(text):
            candidates = [
                os.path.normpath(os.path.join(os.path.dirname(path), inc)).replace(os.sep, "/"),
                "modules/context/src/" + inc,
                "modules/context/include/" + inc,
            ]
            if not any(c in seen for c in candidates):
                problems.append(f'{path}: #include "{inc}" does not resolve to a file listed in {MANIFEST}')
    return problems


def list_sources(root, when):
    manifest = load(root)
    out = []
    for c in manifest["components"]:
        if c.get("separate"):
            continue
        if "any" in c["when"] or when in c["when"]:
            out.extend(c["sources"])
    return out


def self_test():
    failures = []
    with tempfile.TemporaryDirectory() as tmp:
        base = os.path.join(tmp, "base")
        os.makedirs(base)
        for top in ("modules/context/src", "modules/context/include", "modules/context/cmake"):
            os.makedirs(os.path.dirname(os.path.join(base, top)), exist_ok=True)
            shutil.copytree(os.path.join(DEFAULT_ROOT, top), os.path.join(base, top))

        clean = check(base)
        if clean:
            failures.append("the unmodified tree reported problems: " + "; ".join(clean[:3]))

        def mutate(label, fn, expect):
            work = os.path.join(tmp, "work")
            shutil.rmtree(work, ignore_errors=True)
            shutil.copytree(base, work)
            fn(work)
            got = check(work)
            if not any(expect in p for p in got):
                failures.append(f"mutation '{label}' was not reported (looked for '{expect}'; got {got[:3]})")

        def edit_manifest(work, fn):
            path = os.path.join(work, MANIFEST)
            with open(path, encoding="utf-8") as f:
                data = json.load(f)
            fn(data)
            with open(path, "w", encoding="utf-8") as f:
                json.dump(data, f)

        def unlisted_file(work):
            with open(os.path.join(work, "modules", "context", "src", "core", "extra.cpp"), "w") as f:
                f.write("// new\n")

        def missing_file(work):
            os.remove(os.path.join(work, "modules", "context", "src", "core", "log.cpp"))

        def duplicate(work):
            edit_manifest(work, lambda d: d["components"][1]["sources"].append(d["components"][0]["sources"][0]))

        def bad_when(work):
            edit_manifest(work, lambda d: d["components"][0].update(when=["plan9"]))

        def source_as_file(work):
            def f(d):
                moved = d["components"][0]["sources"].pop()
                d["components"][0]["files"].append(moved)
            edit_manifest(work, f)

        def dangling_include(work):
            with open(os.path.join(work, "modules", "context", "src", "core", "log.cpp"), "a") as f:
                f.write('#include "core/does_not_exist.hpp"\n')

        def removed_listing(work):
            edit_manifest(work, lambda d: d["components"][0]["files"].remove("modules/context/src/core/trace.hpp"))

        def wrong_version(work):
            edit_manifest(work, lambda d: d.update(manifest_version=2))

        mutate("a new file under modules/context/src/ that is not listed", unlisted_file, "is not listed")
        mutate("a listed file removed from disk", missing_file, "does not exist")
        mutate("a file listed in two components", duplicate, "listed twice")
        mutate("an unknown platform token", bad_when, "'when' must be")
        mutate("a compile unit filed under 'files'", source_as_file, "must be under 'sources'")
        mutate("an include of a file that is not there", dangling_include, "does not resolve")
        mutate("a header dropped from the manifest", removed_listing, "is not listed")
        mutate("an unknown manifest version", wrong_version, "manifest_version")
    if failures:
        for f in failures:
            print("self-test FAILED:", f)
        return 1
    print("self-test passed: 8 mutations (and the clean tree) behave")
    return 0


def main(argv):
    root = DEFAULT_ROOT
    args = list(argv)
    if "--self-test" in args:
        return self_test()
    if "--root" in args:
        i = args.index("--root")
        try:
            root = os.path.abspath(args[i + 1])
        except IndexError:
            print(__doc__)
            return 2
        del args[i:i + 2]
    if "--list" in args:
        when = "windows" if sys.platform == "win32" else "apple" if sys.platform == "darwin" else "unix"
        if "--when" in args:
            when = args[args.index("--when") + 1]
        print("\n".join(list_sources(root, when)))
        return 0
    if args:
        print(__doc__)
        return 2
    problems = check(root)
    for p in problems:
        print("sources:", p)
    if problems:
        print(f"{len(problems)} problem(s)")
        return 1
    n = len(listed_files(load(root)))
    print(f"sources: {n} files, manifest matches modules/context/src/ and modules/context/include/")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
