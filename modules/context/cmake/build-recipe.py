#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""Compiler command lines for Tessera without CMake (ROADMAP 13.2).

Reads modules/context/cmake/sources.json, the one list of Tessera's source files, and prints (or runs) the exact commands that build the
library for MSVC, gcc or clang. For build systems that are not CMake (Bazel, Meson, Gradle, Xcode, MSBuild, a Makefile): take the
printed lines, or `--json` for the same thing as data, and port them. Python 3.8 or newer; nothing else is needed.

  build-recipe.py [--compiler msvc|gcc|clang] [--target windows|linux|macos] [--kind static|shared] [--unity]
                  [--define NAME[=VALUE]]... [--cxxflag=FLAG]... [--cxx PROGRAM] [--ar PROGRAM] [--out DIR] [--json | --run | --self-test]

  --define     a compile definition for the library; use it for the switches of docs/sdk.md: TESSERA_WITH_EGL=0,
               TESSERA_WITH_POOL=0, TESSERA_NO_ENV, TESSERA_SYMBOL_PREFIX=acme_ (then also tessera=acme_tessera, see docs/sdk.md),
               TESSERA_DEFAULT_BACKENDS='"egl"' (a C string literal: keep the quotes). TESSERA_WITH_<BACKEND>=0|1 also decides
               which source files are built.
  --cxxflag    one more compiler flag for every translation unit (-fno-rtti, /GR-, -Wall, ...), written --cxxflag=-fno-rtti: the = is
               what keeps a flag that starts with "-" from being taken for an option of this script.
  --cxx, --ar  the C++ compiler driver and the archiver to use instead of g++/clang++ and ar: a cross compiler such as
               aarch64-linux-gnu-g++ with aarch64-linux-gnu-ar (the target is then the compiler's; pass --target linux), or
               clang-cl with --compiler msvc.
  --unity      one generated translation unit per component (core, wgl, glx, egl, cross_api, cgl) instead of one per file.
  --run        execute the commands (MSVC: from a Developer Command Prompt, or after vcvars64.bat) and leave the library in --out.
  --json       print the plan as JSON: every command as an argument list, plus what a program that uses the library needs.
  default      print the commands, one per line, quoted for the shell of the target.

Defaults: the compiler and target of this machine (cl on Windows, g++ elsewhere; clang++ with --compiler clang). The library is built
as C++17 with the settings CMake gives it: position independent code and hidden symbols, /utf-8 /permissive- /EHsc on MSVC.
"""
import argparse
import json
import os
import shlex
import subprocess
import subprocess as sp
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))  # modules/context/cmake/ -> the repository root

BACKEND_OPTIONS = ("TESSERA_WITH_WGL", "TESSERA_WITH_GLX", "TESSERA_WITH_EGL", "TESSERA_WITH_CGL", "TESSERA_WITH_SOFTWARE")


class RecipeError(Exception):
    pass


def host_target():
    if sys.platform == "win32":
        return "windows"
    if sys.platform == "darwin":
        return "macos"
    return "linux"


def when_matches(whens, target):
    """The manifest's platform words: any, windows, unix (Linux/BSD), apple."""
    for w in whens:
        if w == "any" or (w == "windows" and target == "windows") or (w == "unix" and target == "linux") \
                or (w == "apple" and target == "macos"):
            return True
        if w not in ("any", "windows", "unix", "apple"):
            raise RecipeError("modules/context/cmake/sources.json: unknown 'when' value %r" % w)
    return False


def parse_defines(defines):
    """['A=1', 'B'] -> {'A': '1', 'B': None}, in order."""
    out = {}
    for d in defines:
        name, eq, value = d.partition("=")
        if not name or not (name[0].isalpha() or name[0] == "_") or not all(c.isalnum() or c == "_" for c in name):
            raise RecipeError("--define %r is not NAME or NAME=VALUE" % d)
        out[name] = value if eq else None
    return out


def option_enabled(option, target, defines):
    """Whether the switch `option` (TESSERA_WITH_WGL, ...) is on: the definition if given, else the platform default."""
    if option in defines and defines[option] is not None:
        return defines[option] not in ("0", "OFF", "off", "FALSE", "false")
    egl = option_enabled("TESSERA_WITH_EGL", target, defines) if option == "TESSERA_WITH_SOFTWARE" else None
    defaults = {
        "TESSERA_WITH_WGL": target == "windows",
        "TESSERA_WITH_GLX": target == "linux",
        "TESSERA_WITH_EGL": target in ("windows", "linux"),
        "TESSERA_WITH_CGL": target == "macos",
        "TESSERA_WITH_SOFTWARE": egl,
    }
    return bool(defaults[option])


def load_manifest(root):
    path = os.path.join(root, "modules", "context", "cmake", "sources.json")
    with open(path, encoding="utf-8") as f:
        manifest = json.load(f)
    if manifest.get("manifest_version") != 1:
        raise RecipeError("modules/context/cmake/sources.json: manifest_version %r is not understood by this script (expects 1)" %
                          manifest.get("manifest_version"))
    return manifest


def components_for(manifest, target, defines):
    """[(name, [source files relative to the root])] of the components this configuration builds, in manifest order."""
    out = []
    for c in manifest["components"]:
        if not when_matches(c.get("when", []), target):
            continue
        option = c.get("option")
        if option and not option_enabled(option, target, defines):
            continue
        if c.get("sources"):
            out.append((c["name"], list(c["sources"])))
    return out


def plan(root, compiler, target, kind, unity, defines_list, out_dir, cxxflags=(), cxx_program=None, ar_program=None):
    root = os.path.abspath(root)
    out_dir = os.path.abspath(out_dir)
    if compiler == "msvc" and target != "windows":
        raise RecipeError("MSVC builds for Windows only")
    if target == "windows" and compiler != "msvc":
        raise RecipeError("on Windows this script supports MSVC's command lines only (--cxx clang-cl works with them); MinGW is listed in ROADMAP 13.4")
    defines = parse_defines(defines_list)
    manifest = load_manifest(root)
    comps = components_for(manifest, target, defines)
    if not comps:
        raise RecipeError("nothing to build: every component is switched off")

    # What every translation unit is compiled with.
    lib_defs = ["TESSERA_BUILDING"] + (["TESSERA_STATIC"] if kind == "static" else [])
    for name, value in defines.items():
        lib_defs.append(name if value is None else "%s=%s" % (name, value))
    includes = [os.path.join(root, "modules", "context", "include"), os.path.join(root, "modules", "context", "src")]

    objdir = os.path.join(out_dir, "obj")
    unitdir = os.path.join(out_dir, "unity")
    units = []  # (source path, object path)
    generated = {}  # path -> text
    if unity:
        for name, sources in comps:
            path = os.path.join(unitdir, "tessera_unity_%s.cpp" % name)
            generated[path] = "".join('#include "%s"\n' % os.path.normpath(os.path.join(root, s)).replace("\\", "/") for s in sources)
            units.append((path, None))
    else:
        for _name, sources in comps:
            for s in sources:
                units.append((os.path.normpath(os.path.join(root, s)), None))
    objext = ".obj" if compiler == "msvc" else ".o"
    seen = set()
    final_units = []
    for src, _ in units:
        stem = os.path.splitext(os.path.basename(src))[0]
        if stem in seen:
            raise RecipeError("two compile units are called %s: the object files would collide" % stem)
        seen.add(stem)
        final_units.append((src, os.path.join(objdir, stem + objext)))

    cxx = cxx_program or {"gcc": "g++", "clang": "clang++", "msvc": "cl"}[compiler]
    ar = ar_program or "ar"
    commands = []
    if compiler == "msvc":
        flags = ["/nologo", "/std:c++17", "/EHsc", "/utf-8", "/permissive-", "/O2", "/MD", "/Brepro"] + list(cxxflags)
        for src, obj in final_units:
            commands.append({"what": "compile " + os.path.basename(src), "output": obj, "argv":
                             [cxx] + flags + ["/D" + d for d in lib_defs] + ["/I" + i for i in includes] +
                             ["/c", src, "/Fo" + obj]})
        objs = [o for _, o in final_units]
        if kind == "static":
            lib = os.path.join(out_dir, "tessera.lib")
            commands.append({"what": "archive", "output": lib, "argv": ["lib", "/nologo", "/Brepro", "/OUT:" + lib] + objs})
            consumer_libs = [lib, "gdi32.lib", "user32.lib"]
        else:
            dll = os.path.join(out_dir, "tessera.dll")
            lib = os.path.join(out_dir, "tessera.lib")
            commands.append({"what": "link", "output": dll, "argv": ["link", "/nologo", "/Brepro", "/DLL", "/OUT:" + dll, "/IMPLIB:" + lib] +
                             objs + ["gdi32.lib", "user32.lib"]})
            consumer_libs = [lib]
        consumer_defs = ["TESSERA_STATIC"] if kind == "static" else []
        output = lib if kind == "static" else dll
    else:
        flags = ["-std=c++17", "-O2", "-fPIC", "-fvisibility=hidden", "-fvisibility-inlines-hidden"] + list(cxxflags)
        for src, obj in final_units:
            commands.append({"what": "compile " + os.path.basename(src), "output": obj, "argv":
                             [cxx] + flags + ["-D" + d for d in lib_defs] + ["-I" + i for i in includes] +
                             ["-c", src, "-o", obj]})
        objs = [o for _, o in final_units]
        if kind == "static":
            lib = os.path.join(out_dir, "libtessera.a")
            if target == "macos" and not ar_program:
                # Apple's ar stamps the members with the time; libtool -D does not (the same source then gives the same archive).
                commands.append({"what": "archive", "output": lib, "argv": ["libtool", "-static", "-D", "-o", lib] + objs})
            else:
                commands.append({"what": "archive", "output": lib, "argv": [ar, "rcsD", lib] + objs})  # D: no time, owner or mode
            consumer_libs = [lib] + (["-lc++"] if target == "macos" else ["-lstdc++", "-ldl", "-pthread"])
            output = lib
        else:
            ext = ".dylib" if target == "macos" else ".so"
            lib = os.path.join(out_dir, "libtessera" + ext)
            link = [cxx, "-shared" if target != "macos" else "-dynamiclib", "-o", lib] + objs
            link += [] if target == "macos" else ["-ldl", "-pthread"]
            commands.append({"what": "link", "output": lib, "argv": link})
            consumer_libs = [lib]
            output = lib
        consumer_defs = ["TESSERA_STATIC"] if kind == "static" else []

    return {
        "recipe_version": 1,
        "root": root,
        "compiler": compiler,
        "target": target,
        "kind": kind,
        "unity": unity,
        "cxx": cxx,
        "out_dir": out_dir,
        "definitions": lib_defs,
        "include_dirs": includes,
        "components": [name for name, _ in comps],
        "generated_files": [{"path": p, "text": t} for p, t in generated.items()],
        "commands": commands,
        "output": output,
        "consumer": {
            "include_dirs": [os.path.join(root, "modules", "context", "include")],
            "definitions": consumer_defs + [d for d in lib_defs if d.startswith("TESSERA_SYMBOL_PREFIX")],
            "libraries": consumer_libs,
            "note": "the library is C++ behind a C API: link a C program with the C++ runtime (already in `libraries` for GNU "
                    "and Apple; MSVC needs nothing); MSVC code must use /MD like the library",
        },
    }


def render(argv, target):
    if target == "windows":
        return subprocess.list2cmdline(argv)
    return " ".join(shlex.quote(a) for a in argv)


def write_generated(p):
    for g in p["generated_files"]:
        os.makedirs(os.path.dirname(g["path"]), exist_ok=True)
        with open(g["path"], "w", encoding="utf-8", newline="\n") as f:
            f.write(g["text"])


def run_plan(p):
    os.makedirs(os.path.join(p["out_dir"], "obj"), exist_ok=True)
    write_generated(p)
    for c in p["commands"]:
        print(c["what"], flush=True)
        proc = sp.run(c["argv"], cwd=p["out_dir"], capture_output=True, text=True, errors="replace")
        if proc.returncode != 0:
            raise RecipeError("%s failed (%d):\n%s\n%s\n%s" % (c["what"], proc.returncode, render(c["argv"], p["target"]),
                                                              proc.stdout[-3000:], proc.stderr[-3000:]))
    if not os.path.exists(p["output"]):
        raise RecipeError("the build produced no %s" % p["output"])
    print("built " + p["output"])


def self_test():
    import tempfile
    base = dict(root=ROOT, unity=False, defines_list=[], out_dir=os.path.join(tempfile.gettempdir(), "tessera-recipe-selftest"))

    def components(compiler, target, defines=(), unity=False, kind="static"):
        return plan(compiler=compiler, target=target, kind=kind, **dict(base, defines_list=list(defines), unity=unity))["components"]

    assert components("msvc", "windows") == ["core", "wgl", "egl"], components("msvc", "windows")
    assert components("gcc", "linux") == ["core", "glx", "egl", "cross_api"], components("gcc", "linux")
    assert components("clang", "macos") == ["core", "cgl"], components("clang", "macos")
    assert components("gcc", "linux", ["TESSERA_WITH_EGL=0"]) == ["core", "glx", "cross_api"]
    assert components("gcc", "linux", ["TESSERA_WITH_GLX=0"]) == ["core", "egl", "cross_api"]
    assert components("msvc", "windows", ["TESSERA_WITH_WGL=0", "TESSERA_WITH_EGL=0"]) == ["core"]
    try:
        components("msvc", "linux")
        raise AssertionError("msvc on linux was accepted")
    except RecipeError:
        pass
    try:
        components("gcc", "windows")
        raise AssertionError("gcc on windows was accepted")
    except RecipeError:
        pass
    try:
        plan(compiler="gcc", target="linux", kind="static", **dict(base, defines_list=["bad name"]))
        raise AssertionError("a bad --define was accepted")
    except RecipeError:
        pass

    p = plan(compiler="gcc", target="linux", kind="static", **dict(base, defines_list=["TESSERA_NO_ENV", "TESSERA_WITH_POOL=0"]))
    lines = [c["argv"] for c in p["commands"]]
    first = lines[0]
    assert first[0] == "g++" and "-std=c++17" in first and "-DTESSERA_BUILDING" in first and "-DTESSERA_STATIC" in first
    assert "-DTESSERA_NO_ENV" in first and "-DTESSERA_WITH_POOL=0" in first and "-fPIC" in first
    assert lines[-1][:2] == ["ar", "rcsD"] and p["output"].endswith("libtessera.a")
    assert "-pthread" in p["consumer"]["libraries"] and "TESSERA_STATIC" in p["consumer"]["definitions"]
    n_units = sum(1 for c in p["commands"] if c["what"].startswith("compile"))
    u = plan(compiler="gcc", target="linux", kind="static", **dict(base, unity=True))
    assert sum(1 for c in u["commands"] if c["what"].startswith("compile")) == 4 and len(u["generated_files"]) == 4
    assert n_units > 4
    s = plan(compiler="gcc", target="linux", kind="shared", **base)
    assert "-DTESSERA_STATIC" not in s["commands"][0]["argv"] and "-shared" in s["commands"][-1]["argv"]
    m = plan(compiler="msvc", target="windows", kind="static", **base)
    assert m["commands"][0]["argv"][0] == "cl" and "/std:c++17" in m["commands"][0]["argv"]
    assert "gdi32.lib" in m["consumer"]["libraries"]
    r = plan(compiler="gcc", target="linux", kind="static", **dict(base, cxxflags=["-fno-rtti", "-Wall"]))
    assert "-fno-rtti" in r["commands"][0]["argv"] and "-Wall" in r["commands"][0]["argv"]
    x = plan(compiler="gcc", target="linux", kind="static", **dict(base, cxx_program="aarch64-linux-gnu-g++", ar_program="aarch64-linux-gnu-ar"))
    assert x["commands"][0]["argv"][0] == "aarch64-linux-gnu-g++" and x["commands"][-1]["argv"][0] == "aarch64-linux-gnu-ar"
    # a string-literal definition keeps its quotes
    q = plan(compiler="gcc", target="linux", kind="static", **dict(base, defines_list=['TESSERA_DEFAULT_BACKENDS="egl"']))
    assert '-DTESSERA_DEFAULT_BACKENDS="egl"' in q["commands"][0]["argv"]
    assert "'-DTESSERA_DEFAULT_BACKENDS=\"egl\"'" in render(q["commands"][0]["argv"], "linux")
    print("build-recipe self-test: ok")


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=ROOT, help="the Tessera source tree (default: the one this script is in)")
    ap.add_argument("--compiler", choices=("msvc", "gcc", "clang"), default=None)
    ap.add_argument("--target", choices=("windows", "linux", "macos"), default=None)
    ap.add_argument("--kind", choices=("static", "shared"), default="static")
    ap.add_argument("--unity", action="store_true")
    ap.add_argument("--define", action="append", default=[], metavar="NAME[=VALUE]")
    ap.add_argument("--cxxflag", action="append", default=[], metavar="FLAG")
    ap.add_argument("--cxx", default=None)
    ap.add_argument("--ar", default=None)
    ap.add_argument("--out", default="build-tessera")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--run", action="store_true")
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args(argv)
    if args.self_test:
        self_test()
        return 0
    target = args.target or host_target()
    compiler = args.compiler or ("msvc" if target == "windows" else "gcc")
    try:
        p = plan(args.root, compiler, target, args.kind, args.unity, args.define, args.out, args.cxxflag, args.cxx, args.ar)
        if args.run:
            run_plan(p)
        elif args.json:
            json.dump(p, sys.stdout, indent=1)
            print()
        else:
            for g in p["generated_files"]:
                print("# %s:" % g["path"])
                print("".join("#   " + l + "\n" for l in g["text"].splitlines()), end="")
            for c in p["commands"]:
                print(render(c["argv"], target))
    except RecipeError as e:
        print("build-recipe: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
