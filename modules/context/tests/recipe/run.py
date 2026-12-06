#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""Builds Tessera with the command lines of modules/context/cmake/build-recipe.py (no CMake anywhere in this script), links the plain C consumer of
modules/context/tests/embed against the result, and runs it (ROADMAP 13.2: "a recipe with no CMake at all, tested by running it").

  run.py --root <checkout or unpacked SDK> --compiler msvc|gcc|clang --work DIR [--kind static|shared] [--unity]
         [--define NAME[=VALUE]]... [--expect-backends N] [--expect-features N] [--consumer-dir modules/context/tests/embed]
         [--arch x64|x86|arm64] [--machine-flag=-m32] [--cxx P --cc P --ar P] [--no-run]

Other targets (ROADMAP 13.4): --arch picks the MSVC target (x86 runs on a 64-bit Windows, arm64 does not); --machine-flag=-m32 and
the cross compilers --cxx/--cc/--ar (aarch64-linux-gnu-g++ ...) build for other Linux targets. --no-run builds and links the consumer
but does not start it: for a target this machine cannot run. Such a test proves that the code builds, nothing about how it behaves.

Exit status: 0 passed, 1 failed, 77 skipped (the compiler is not installed on this machine).
The consumer is the embed test's (consumer.c with parent.cpp): it reports the backends and features of the library it was linked
with, and fails if they are not the ones the configuration asked for.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


class Skip(Exception):
    pass


class Failure(Exception):
    pass


def env_key(env, name):
    """The key of `name` in an environment dict, whatever its case (Windows says `Path`, a Developer Command Prompt too)."""
    return next((k for k in env if k.upper() == name.upper()), name)


def run(what, argv, cwd, env=None, expect=None):
    print("recipe: " + what, flush=True)
    if env is not None:  # on Windows the program is looked up on OUR path, not on the PATH of the environment it is given
        found = shutil.which(argv[0], path=env.get(env_key(env, "PATH")))
        argv = [found or argv[0]] + argv[1:]
    p = subprocess.run(argv, cwd=cwd, env=env, capture_output=True, text=True, errors="replace")
    out = (p.stdout or "") + (p.stderr or "")
    if p.returncode != 0:
        raise Failure("%s failed (%d):\n%s\n%s" % (what, p.returncode, " ".join(argv), out[-4000:]))
    if expect and expect not in out:
        raise Failure("%s: expected to see %r in:\n%s" % (what, expect, out[-2000:]))
    return out


def msvc_environment(arch="x64"):
    """The environment of a Developer Command Prompt for `arch`: what `cl` needs (INCLUDE, LIB, PATH)."""
    if arch == "x64" and shutil.which("cl") and os.environ.get("INCLUDE") and \
            os.environ.get("VSCMD_ARG_TGT_ARCH", "x64") == "x64":
        return dict(os.environ)
    vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Microsoft Visual Studio", "Installer",
                           "vswhere.exe")
    if not os.path.exists(vswhere):
        raise Skip("no cl on PATH and no vswhere: not a Visual Studio machine")
    root = subprocess.run([vswhere, "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                           "-property", "installationPath"], capture_output=True, text=True).stdout.strip()
    vcvars = os.path.join(root, "VC", "Auxiliary", "Build", "vcvarsall.bat")
    if not root or not os.path.exists(vcvars):
        raise Skip("Visual Studio with the C++ tools was not found")
    bat = os.path.join(tempfile.mkdtemp(prefix="tessera-vcvars-"), "env.bat")
    with open(bat, "w", newline="") as f:
        f.write('@echo off\r\ncall "%s" %s >nul\r\nset\r\n' % (vcvars, {"x64": "x64", "x86": "x64_x86", "arm64": "x64_arm64"}[arch]))
    out = subprocess.run([bat], capture_output=True, text=True, errors="replace").stdout
    env = {}
    for line in out.splitlines():
        k, eq, v = line.partition("=")
        if eq:
            env[k] = v
    if "INCLUDE" not in env:
        raise Skip("vcvarsall.bat %s did not set up the compiler environment (is that target installed?)" % arch)
    return env


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--root", required=True)
    ap.add_argument("--compiler", required=True, choices=("msvc", "gcc", "clang"))
    ap.add_argument("--work", required=True)
    ap.add_argument("--kind", default="static", choices=("static", "shared"))
    ap.add_argument("--unity", action="store_true")
    ap.add_argument("--arch", default="x64", choices=("x64", "x86", "arm64"), help="MSVC target architecture")
    ap.add_argument("--machine-flag", action="append", default=[], help="a flag for the library AND the consumer, e.g. -m32")
    ap.add_argument("--cxx", default=None, help="C++ driver (a cross compiler)")
    ap.add_argument("--cc", default=None, help="C compiler (a cross compiler)")
    ap.add_argument("--ar", default=None, help="archiver (a cross archiver)")
    ap.add_argument("--no-run", action="store_true", help="build and link the consumer, do not run it (a target this machine cannot run)")
    ap.add_argument("--deterministic", action="store_true", help="build twice and require the same object files and library, byte for byte")
    ap.add_argument("--define", action="append", default=[])
    ap.add_argument("--cxxflag", action="append", default=[], help="an extra compiler flag for the library (-fno-rtti, /GR-)")
    ap.add_argument("--expect-backends", default=None)
    ap.add_argument("--expect-features", default=None)
    ap.add_argument("--consumer-dir", default=os.path.join(os.path.dirname(HERE), "embed"))
    ap.add_argument("--recipe", default=None, help="build-recipe.py (default: <root>/modules/context/cmake/build-recipe.py)")
    args = ap.parse_args(argv)

    root = os.path.abspath(args.root)
    recipe = args.recipe or os.path.join(root, "modules", "context", "cmake", "build-recipe.py")
    work = os.path.abspath(args.work)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    out_dir = os.path.join(work, "out")
    try:
        if args.compiler == "msvc":
            env = msvc_environment(args.arch)
            cc = cxx = args.cxx or "cl"  # --cxx clang-cl: the same command lines, the same Windows SDK and C++ library
            if not shutil.which(cxx, path=env.get(env_key(env, "PATH"))):
                # Visual Studio ships clang-cl but its Developer Command Prompt does not put it on PATH.
                llvm = os.path.join(env.get(env_key(env, "VCINSTALLDIR"), ""), "Tools", "Llvm", "x64", "bin")
                env[env_key(env, "PATH")] = env.get(env_key(env, "PATH"), "") + os.pathsep + llvm
            if not shutil.which(cxx, path=env[env_key(env, "PATH")]):
                raise Skip("%s is not installed" % cxx)
        else:
            cxx = args.cxx or {"gcc": "g++", "clang": "clang++"}[args.compiler]
            cc = args.cc or {"gcc": "gcc", "clang": "clang"}[args.compiler]
            if not shutil.which(cxx) or not shutil.which(cc) or not shutil.which(args.ar or "ar"):
                raise Skip("%s is not installed" % cxx)
            env = dict(os.environ)
            if args.machine_flag or args.cxx:
                # A cross or 32-bit build needs that target's C++ library and headers installed: if they are not, skip, do not fail.
                probe = os.path.join(work, "probe.cpp")
                with open(probe, "w") as f:
                    f.write("#include <string>" + chr(10) + "int main() { std::string s(1, 'x'); return static_cast<int>(s.size()) - 1; }" + chr(10))
                p = subprocess.run([cxx, "-std=c++17"] + args.machine_flag + [probe, "-o", os.path.join(work, "probe")],
                                   capture_output=True, text=True, errors="replace")
                if p.returncode != 0:
                    raise Skip("%s cannot build a C++ program for that target here: %s" % (cxx, (p.stderr or p.stdout).strip()[:200]))

        common = [sys.executable, "-I", recipe, "--root", root, "--compiler", args.compiler, "--kind", args.kind, "--out", out_dir]
        for d in args.define:
            common += ["--define", d]
        for f in args.cxxflag + args.machine_flag:
            common.append("--cxxflag=" + f)
        if args.cxx:
            common += ["--cxx", args.cxx]
        if args.ar:
            common += ["--ar", args.ar]  # the = form: a flag that starts with "-" is not taken for an option of ours
        if args.unity:
            common.append("--unity")
        run("build the library", common + ["--run"], work, env)
        if args.deterministic:
            first = os.path.join(work, "first")
            shutil.copytree(out_dir, first)
            shutil.rmtree(out_dir)
            run("build the library again", common + ["--run"], work, env)
            differ = []
            for dirpath, _dirs, names in os.walk(first):
                for n in sorted(names):
                    a = os.path.join(dirpath, n)
                    b = os.path.join(out_dir, os.path.relpath(a, first))
                    if not os.path.exists(b):
                        differ.append(n + " (missing the second time)")
                        continue
                    with open(a, "rb") as fa, open(b, "rb") as fb:
                        if fa.read() != fb.read():
                            differ.append(n)
            if differ:
                raise Failure("two builds of the same source differ: " + ", ".join(sorted(differ)[:12]))
            print("recipe: two builds are identical (%d files)" % sum(len(f) for _, _, f in os.walk(first)))
        plan = json.loads(run("print the plan", common + ["--json"], work, env))
        if args.unity and not all(os.path.exists(g["path"]) for g in plan["generated_files"]):
            raise Failure("the unity build did not write its translation units")
        if args.unity and len(plan["generated_files"]) != len(plan["components"]):
            raise Failure("the unity build must have one translation unit per component")

        # The consumer: the embed test's own files, compiled as the embedder would, against what was just built.
        inc = plan["consumer"]["include_dirs"]
        defs = plan["consumer"]["definitions"]
        consumer_c = os.path.join(args.consumer_dir, "consumer.c")
        parent_cpp = os.path.join(args.consumer_dir, "parent.cpp")
        exe = os.path.join(out_dir, "consumer.exe" if args.compiler == "msvc" else "consumer")
        if args.compiler == "msvc":
            flags = ["/nologo", "/MD"] + ["/D" + d for d in defs] + ["/I" + i for i in inc]
            run("compile the consumer (C)", [cc] + flags + ["/c", consumer_c, "/Fo" + os.path.join(out_dir, "consumer.obj")], out_dir, env)
            run("compile the parent (C++17)", [cxx] + flags + ["/std:c++17", "/EHsc", "/DPARENT_EXPECTED_CPLUSPLUS=201703L", "/c", parent_cpp,
                                                             "/Fo" + os.path.join(out_dir, "parent.obj")], out_dir, env)
            run("link the consumer", ["link", "/nologo", "/OUT:" + exe, os.path.join(out_dir, "consumer.obj"),
                                      os.path.join(out_dir, "parent.obj")] + plan["consumer"]["libraries"], out_dir, env)
        else:
            flags = ["-O1"] + args.machine_flag + ["-D" + d for d in defs] + ["-I" + i for i in inc]
            run("compile the consumer (C99)", [cc, "-std=c99"] + flags + ["-c", consumer_c, "-o", os.path.join(out_dir, "consumer.o")],
                out_dir, env)
            run("compile the parent (C++17)", [cxx, "-std=c++17", "-DPARENT_EXPECTED_CPLUSPLUS=201703L"] + flags +
                ["-c", parent_cpp, "-o", os.path.join(out_dir, "parent.o")], out_dir, env)
            # A C program linking the C++ library: the driver is the C++ one, as in plan["consumer"].
            run("link the consumer", [cxx] + args.machine_flag + [os.path.join(out_dir, "consumer.o"), os.path.join(out_dir, "parent.o")] +
                plan["consumer"]["libraries"] + ["-o", exe], out_dir, env)

        # The header as an embedder with exceptions and RTTI switched off, on an old C++ level, with warnings as errors, sees it.
        header_cpp = os.path.join(args.consumer_dir, "header_cxx11.cpp")
        if os.path.exists(header_cpp):
            if args.compiler == "msvc":
                run("compile the header with exceptions and RTTI off", [cxx, "/nologo", "/std:c++14", "/GR-", "/W4", "/WX", "/D_HAS_EXCEPTIONS=0"] +
                    ["/I" + i for i in inc] + ["/c", header_cpp, "/Fo" + os.path.join(out_dir, "header.obj")], out_dir, env)
            else:
                run("compile the header with exceptions and RTTI off", [cxx, "-std=c++11", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra",
                                                                        "-Wpedantic", "-Werror"] + ["-I" + i for i in inc] +
                    ["-c", header_cpp, "-o", os.path.join(out_dir, "header.o")], out_dir, env)

        if args.no_run:
            print("recipe: built and linked; not run (--no-run)")
            print("recipe: passed (%s, %s, build only)" % (args.compiler, args.kind))
            return 0
        run_env = dict(env)
        run_env["LD_LIBRARY_PATH"] = out_dir + os.pathsep + run_env.get("LD_LIBRARY_PATH", "")
        run_env["DYLD_LIBRARY_PATH"] = out_dir + os.pathsep + run_env.get("DYLD_LIBRARY_PATH", "")
        path_key = env_key(run_env, "PATH")
        run_env[path_key] = out_dir + os.pathsep + run_env.get(path_key, "")
        if args.expect_backends is not None:
            run_env["TESSERA_EXPECT_BACKENDS"] = args.expect_backends
            run_env["TESSERA_EXPECT_NO_ENV"] = "1" if any(d == "TESSERA_NO_ENV" for d in args.define) else "0"
        if args.expect_features is not None:
            run_env["TESSERA_EXPECT_FEATURES"] = args.expect_features
        out = run("run the consumer", [exe], out_dir, run_env, expect="embedded Tessera")
        print(out.strip())
    except Skip as e:
        print("recipe: SKIPPED: %s" % e)
        return 77
    except Failure as e:
        print("recipe: FAILED\n%s" % e, file=sys.stderr)
        return 1
    print("recipe: passed (%s, %s%s)" % (args.compiler, args.kind, ", unity" if args.unity else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
