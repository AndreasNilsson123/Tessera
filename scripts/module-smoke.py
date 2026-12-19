#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""Proves an exported subset of modules stands alone (docs/engine-plan.md, "Export mechanics"): builds the archive for the named
modules with make-sdk.py, unpacks it into an EMPTY directory, configures, builds and runs the tests it carries, and requires that
the tests of every named module were found and passed. A dependency the module.json files do not declare shows up here as a
missing file.

  module-smoke.py --modules math[,context]     (the names to export; their dependencies come along)

Exit status 0 = passed, 1 = failed.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
# the ctest names each module's tests register; a module with no entry carries no tests of its own
TESTS = {"math": ["math_c", "math_cpp"], "culling": ["culling", "culling_nobvh", "culling_noocc", "culling_occlusion"],
         "draw": ["draw_fake", "draw_gl"]}


def run(cmd, cwd, label):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if r.returncode != 0:
        print(f"module-smoke: {label} failed ({r.returncode}):\n{(r.stdout + r.stderr)[-3000:]}")
        sys.exit(1)
    return r.stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--modules", required=True)
    ap.add_argument("--root", default=ROOT)
    args = ap.parse_args()
    wanted = args.modules.split(",")
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "out")
        run([sys.executable, os.path.join(args.root, "scripts", "make-sdk.py"), "--root", args.root, "--out", out,
             "--modules", args.modules], args.root, "make-sdk")
        archive = next(os.path.join(out, f) for f in sorted(os.listdir(out)) if f.endswith(".zip"))
        work = os.path.join(tmp, "empty")
        os.makedirs(work)  # nothing but the archive's own files may be on the include path or in the tree
        with zipfile.ZipFile(archive) as zf:
            zf.extractall(work)
        src = os.path.join(work, os.listdir(work)[0])
        build = os.path.join(tmp, "build")
        run(["cmake", "-S", src, "-B", build, "-DCMAKE_BUILD_TYPE=Debug", "-DTESSERA_WARNINGS_AS_ERRORS=ON"], tmp, "cmake configure")
        run(["cmake", "--build", build, "--config", "Debug", "--parallel"], tmp, "cmake build")
        listed = run(["ctest", "--test-dir", build, "-N"], tmp, "ctest -N")
        names = set(re.findall(r"Test\s+#\d+:\s+(\S+)", listed))
        expect = [t for n in wanted for t in TESTS.get(n, [])]
        missing = [t for t in expect if t not in names]
        if missing:
            print(f"module-smoke: the archive for {args.modules} does not carry the tests {missing} (it has {sorted(names)})")
            return 1
        out_t = run(["ctest", "--test-dir", build, "-C", "Debug", "--output-on-failure"], tmp, "ctest")
        # ctest exits non-zero on a failure (run() stopped us then); its summary reads "100% tests passed, 0 tests failed out of N" or,
        # on some versions, "100% tests passed out of N"
        total = re.search(r"tests passed.*? out of (\d+)", out_t)
        if not total or int(total.group(1)) < len(expect):
            print(f"module-smoke: fewer tests ran than expected:\n{out_t[-2000:]}")
            return 1
        print(f"module-smoke: {args.modules} built and tested from an empty directory ({total.group(1)} tests)")
    shutil.rmtree(tmp, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
