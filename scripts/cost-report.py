#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""What each switch of docs/sdk.md buys: the size of the static library and the time of a clean build, per configuration (ROADMAP 13.4).

Builds the library with modules/context/cmake/build-recipe.py (the same compiler lines an embedder without CMake would use, one translation unit after
the other, so the time is "one core, clean build") for a list of configurations, and prints a table; --json prints it as data, --markdown
as a table for docs. Sizes are of the archive file (libtessera.a / tessera.lib), which includes debug-free object code at -O2 / /O2.

  cost-report.py [--compiler msvc|gcc|clang] [--out DIR] [--json | --markdown] [--keep]

The numbers belong to the machine and compiler that produced them (the report says which): compare configurations with each other, not
with someone else's table. CI runs this on every target it builds and uploads the result.
"""
import argparse
import importlib.util
import json
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RECIPE = os.path.join(ROOT, "modules", "context", "cmake", "build-recipe.py")


def configurations(target):
    egl_off = ["TESSERA_WITH_EGL=0"]
    native_off = {"windows": ["TESSERA_WITH_WGL=0"], "linux": ["TESSERA_WITH_GLX=0"], "macos": ["TESSERA_WITH_CGL=0"]}[target]
    features_off = ["TESSERA_WITH_POOL=0", "TESSERA_WITH_WINDOW_ATTACH=0", "TESSERA_WITH_TRACE=0", "TESSERA_WITH_QUIRKS=0"]
    if target == "windows":
        features_off.append("TESSERA_WITH_DXGI=0")
    rows = [("default", [])]
    if target != "macos":  # macOS has one backend
        rows += [("without EGL (the native backend only)", egl_off), ("EGL only (no native backend)", native_off)]
    rows += [("no optional features", features_off)]
    everything_off = (native_off + egl_off if target != "macos" else native_off)
    rows += [("no backends (the core alone)", everything_off)]
    return rows


def measure(compiler, defines, out_dir, env):
    shutil.rmtree(out_dir, ignore_errors=True)
    cmd = [sys.executable, "-I", RECIPE, "--compiler", compiler, "--out", out_dir, "--run"]
    for d in defines:
        cmd += ["--define", d]
    start = time.perf_counter()
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, errors="replace")
    elapsed = time.perf_counter() - start
    if p.returncode != 0:
        raise SystemExit("the build failed:\n" + (p.stdout + p.stderr)[-3000:])
    lib = None
    for name in ("tessera.lib", "libtessera.a"):
        if os.path.exists(os.path.join(out_dir, name)):
            lib = os.path.join(out_dir, name)
    objects = [f for f in os.listdir(os.path.join(out_dir, "obj"))]
    return {"seconds": round(elapsed, 1), "bytes": os.path.getsize(lib), "objects": len(objects)}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", choices=("msvc", "gcc", "clang"), default=None)
    ap.add_argument("--out", default=None)
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--markdown", action="store_true")
    ap.add_argument("--keep", action="store_true")
    args = ap.parse_args()

    target = {"win32": "windows", "darwin": "macos"}.get(sys.platform, "linux")
    compiler = args.compiler or ("msvc" if target == "windows" else "clang" if target == "macos" else "gcc")
    env = dict(os.environ)
    if compiler == "msvc":
        spec = importlib.util.spec_from_file_location("recipe_run", os.path.join(ROOT, "modules", "context", "tests", "recipe", "run.py"))
        run = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(run)
        env = run.msvc_environment("x64")
    work = args.out or tempfile.mkdtemp(prefix="tessera-cost-")
    rows = []
    for name, defines in configurations(target):
        r = measure(compiler, defines, os.path.join(work, "build"), env)
        r.update(name=name, defines=defines)
        rows.append(r)
    info = {"target": target, "compiler": compiler, "machine": platform.machine(), "python": platform.python_version(), "rows": rows}
    if not args.keep and not args.out:
        shutil.rmtree(work, ignore_errors=True)
    if args.json:
        json.dump(info, sys.stdout, indent=1)
        print()
    elif args.markdown:
        print("| Configuration | Static library | Clean build, one core | Translation units |")
        print("|---|---|---|---|")
        for r in rows:
            print("| %s | %.0f KiB | %.0f s | %d |" % (r["name"], r["bytes"] / 1024.0, r["seconds"], r["objects"]))
        print()
        print("Measured with %s on %s (%s)." % (compiler, target, platform.machine()))
    else:
        for r in rows:
            print("%-42s %8.0f KiB  %6.1f s  %2d units  %s" % (r["name"], r["bytes"] / 1024.0, r["seconds"], r["objects"],
                                                                 " ".join(r["defines"])))
    return 0


if __name__ == "__main__":
    sys.exit(main())
