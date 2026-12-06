#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""Proves that the source SDK archive builds from an empty directory with nothing else around it (ROADMAP 13.6).

  sdk-smoke.py --archive tessera-<v>-sdk-src.zip|.tar.gz [--config Release] [--work DIR] [--keep] [--harness REPO]

1. Unpacks the archive into a fresh directory outside any checkout and checks it against its own tessera-sdk.json: every file is
   there with the recorded SHA-256, nothing is extra, nothing is binary, no tests/tools/Java are inside.
2. Builds it these ways, using only the unpacked copy as the source of Tessera:
     embed        a stand-in parent project include()s modules/context/cmake/tessera-embed.cmake       (static library, parent's settings intact)
     subdirectory the same parent add_subdirectory()s the unpacked root                (the root CMakeLists.txt as a subproject)
     top-level    `cmake -S <unpacked>` builds the shared library on its own, installs it, and a separate project consumes the
                  installed package with find_package(Tessera); the library's exports are checked against the ABI baseline
     prefix       four copies of Tessera, three static in one executable and one inside a plugin library, each with its own
                  TESSERA_SYMBOL_PREFIX, used side by side in one process (modules/context/tests/prefix); and the root CMakeLists.txt built as a
                  shared library with a prefix, whose exports must all carry it
     fetch        FetchContent_Declare(URL <the archive>) + FetchContent_MakeAvailable, as a release download is used
     extra        a port: the template backend of porting/ is added with TESSERA_EXTRA_BACKENDS_HEADER, every built-in backend left out,
                  and the conformance suite of the archive is run against it
     recipe       no CMake at all: modules/context/cmake/build-recipe.py prints the compiler lines, modules/context/tests/recipe/run.py runs exactly those (static, unity,
                  and twice to compare the object files) and links the embed test's consumer against the result
3. The embed and subdirectory builds link and run a C consumer; where the machine has an OpenGL driver, the consumer also creates a context from the
   library that was just built (without one it reports so, which is not a failure).

The harness, i.e. the stand-in parent project, the package consumer and the ABI checker, comes from a checkout of the repository
(--harness, default: the one this script is in). None of Tessera's own source is taken from there: the header is compared with
the archive's so that the ABI check means something.

Exit status 0 = everything passed, 1 = a check failed, 2 = usage.
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_HARNESS = os.path.dirname(HERE)


class Failure(Exception):
    pass


def say(msg):
    print(f"sdk-smoke: {msg}", flush=True)


def run(what, cmd, cwd=None, env=None, expect_in_output=None):
    say(what)
    proc = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True, errors="replace")
    out = (proc.stdout or "") + (proc.stderr or "")
    if proc.returncode != 0:
        raise Failure(f"{what} failed ({proc.returncode}):\n{out[-4000:]}")
    if expect_in_output and expect_in_output not in out:
        raise Failure(f"{what}: expected to see '{expect_in_output}' in its output:\n{out[-2000:]}")
    return out


def safe_members(names, dest):
    base = os.path.realpath(dest)
    for n in names:
        target = os.path.realpath(os.path.join(dest, n))
        if not (target == base or target.startswith(base + os.sep)):
            raise Failure(f"the archive holds a path that escapes the target directory: {n}")


def unpack(archive, dest):
    """Extracts and returns the single top-level directory."""
    if archive.endswith(".zip"):
        with zipfile.ZipFile(archive) as zf:
            safe_members(zf.namelist(), dest)
            zf.extractall(dest)
    else:
        with tarfile.open(archive) as tf:
            safe_members(tf.getnames(), dest)
            try:
                tf.extractall(dest, filter="data")
            except TypeError:
                tf.extractall(dest)
    tops = [d for d in os.listdir(dest) if os.path.isdir(os.path.join(dest, d))]
    loose = [f for f in os.listdir(dest) if os.path.isfile(os.path.join(dest, f))]
    if len(tops) != 1 or loose:
        raise Failure(f"the archive must have exactly one top-level directory (found {tops + loose})")
    return os.path.join(dest, tops[0])


def verify_contents(root):
    info_path = os.path.join(root, "tessera-sdk.json")
    if not os.path.isfile(info_path):
        raise Failure("tessera-sdk.json is missing from the archive")
    with open(info_path, encoding="utf-8") as f:
        info = json.load(f)
    listed = {f["path"]: f for f in info["files"]}
    on_disk = set()
    for dirpath, _dirs, names in os.walk(root):
        for n in names:
            on_disk.add(os.path.relpath(os.path.join(dirpath, n), root).replace(os.sep, "/"))
    on_disk.discard("tessera-sdk.json")
    if on_disk != set(listed):
        raise Failure(f"files differ from tessera-sdk.json: only on disk {sorted(on_disk - set(listed))[:5]}, "
                      f"only listed {sorted(set(listed) - on_disk)[:5]}")
    for path, f in listed.items():
        with open(os.path.join(root, path), "rb") as fh:
            data = fh.read()
        if hashlib.sha256(data).hexdigest() != f["sha256"] or len(data) != f["size"]:
            raise Failure(f"{path} does not match its recorded SHA-256")
        if b"\0" in data:
            raise Failure(f"{path} is a binary file: the source SDK must contain text only")
        if path.startswith(("tests/", "tools/", "bindings/", "scripts/", "build/")) and path != "bindings/java/src/jni/tessera_jni.cpp":
            raise Failure(f"{path}: the minimal SDK must not contain this")
    if info.get("dangling_doc_links"):
        raise Failure(f"the archive's own pages link to files it does not contain: {info['dangling_doc_links']}")
    say(f"archive verified: Tessera {info['version']}, ABI {info['abi_version']}, {len(listed)} files, "
        f"commit {info['source_commit'][:12]}")
    return info


def find_library(build_dir):
    for dirpath, _dirs, names in os.walk(build_dir):
        for n in names:
            if n == "tessera.dll" or (n.startswith("libtessera.") and (".so" in n or n.endswith(".dylib"))):
                return os.path.join(dirpath, n)
    raise Failure("no shared library was produced by the top-level build")


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--archive", required=True)
    ap.add_argument("--config", default="Release")
    ap.add_argument("--work", default=None, help="working directory (default: a new temporary one)")
    ap.add_argument("--keep", action="store_true", help="do not delete the working directory")
    ap.add_argument("--harness", default=DEFAULT_HARNESS, help="a checkout supplying the parent project, consumer and ABI checker")
    ap.add_argument("--generator", default=None)
    args = ap.parse_args(argv)

    harness = os.path.abspath(args.harness)
    embed_src = os.path.join(harness, "modules", "context", "tests", "embed")
    prefix_src = os.path.join(harness, "modules", "context", "tests", "prefix")
    recipe_run = os.path.join(harness, "modules", "context", "tests", "recipe", "run.py")
    extra_src = os.path.join(harness, "modules", "context", "tests", "extra_backend")
    fetch_src = os.path.join(harness, "modules", "context", "tests", "fetchcontent")
    package_consumer = os.path.join(harness, "packaging", "conan", "test_package")
    abi_check = os.path.join(harness, "scripts", "abi-check.py")
    for p in (embed_src, prefix_src, recipe_run, extra_src, fetch_src, package_consumer, abi_check):
        if not os.path.exists(p):
            print(f"sdk-smoke: the harness checkout lacks {p}", file=sys.stderr)
            return 2

    work = os.path.abspath(args.work) if args.work else tempfile.mkdtemp(prefix="tessera-sdk-smoke-")
    os.makedirs(work, exist_ok=True)
    if os.listdir(work):
        print(f"sdk-smoke: the working directory {work} is not empty", file=sys.stderr)
        return 2
    results = []
    try:
        unpacked = os.path.join(work, "unpacked")
        os.makedirs(unpacked)
        root = unpack(os.path.abspath(args.archive), unpacked)
        info = verify_contents(root)
        results.append("archive contents")

        # The archive's header must be the harness's: the ABI check below reads the harness's copy.
        with open(os.path.join(root, "modules", "context", "include", "tessera", "tessera.h"), "rb") as a, \
                open(os.path.join(harness, "modules", "context", "include", "tessera", "tessera.h"), "rb") as b:
            if a.read().replace(b"\r\n", b"\n") != b.read().replace(b"\r\n", b"\n"):
                raise Failure("the archive's tessera.h differs from the harness checkout's: use the checkout the archive came from")

        env = dict(os.environ, TESSERA_SMOKE_CONTEXT="1")
        gen = ["-DGENERATOR=" + args.generator] if args.generator else []
        # What each configuration must contain (tesseraGetBuildInfo): the platform's backends by default.
        if sys.platform == "win32":
            default_mask, native_mask, native_off = 1 | 4 | 16, 1, ["-DTESSERA_WITH_WGL=OFF"]  # WGL, EGL, SOFTWARE
        elif sys.platform == "darwin":
            default_mask, native_mask, native_off = 8, 8, ["-DTESSERA_WITH_CGL=OFF"]  # CGL
        else:
            default_mask, native_mask, native_off = 2 | 4 | 16, 2, ["-DTESSERA_WITH_GLX=OFF"]  # GLX, EGL, SOFTWARE
        no_egl = [] if sys.platform == "darwin" else ["-DTESSERA_WITH_EGL=OFF"]
        legs = [
            # (name, mode, the parent's C++ level, extra configure arguments, expected backends, expected TESSERA_NO_ENV)
            ("embed", "embed", 17, [], default_mask, 0),
            ("subdirectory", "subdirectory", 20, [], default_mask, 0),
            ("embed-without-egl", "embed", 17, no_egl, native_mask, 0) if no_egl else None,
            ("subdirectory-no-backends-no-env", "subdirectory", 20,
             native_off + ([] if sys.platform == "darwin" else ["-DTESSERA_WITH_EGL=OFF"]) + ["-DTESSERA_NO_ENV=ON"], 0, 1),
        ]
        # The parent is a C++17 project when it include()s the embed file and a C++20 one when it add_subdirectory()s the root.
        for leg in [l for l in legs if l]:
            name, mode, parent_std, extra, expect_mask, expect_no_env = leg
            out = run(f"build and run: {name} (parent project on C++{parent_std})", [
                "cmake", f"-DMODE={mode}", f"-DPARENT_STD={parent_std}", f"-DTESSERA_ROOT={root}", f"-DSRC={embed_src}",
                f"-DBIN={os.path.join(work, 'build-' + name)}", f"-DCONFIG={args.config}",
                "-DCONFIGURE_ARGS=" + "|".join(extra), f"-DEXPECT_BACKENDS={expect_mask}", f"-DEXPECT_NO_ENV={expect_no_env}",
                *gen, "-P", os.path.join(embed_src, "run.cmake")], cwd=work, env=env)
            for line in out.splitlines():
                if "embedded Tessera" in line or "context" in line or line.strip().lstrip("-").strip().startswith("build:"):
                    say("  " + line.strip().lstrip("-").strip())
            results.append(f"build: {name}")

        # Symbol prefix (ROADMAP 13.3): four copies side by side, and the root build with a prefix.
        out = run("prefix: four copies of Tessera in one process", [
            "cmake", "-DMODE=embed", "-DPARENT_STD=17", f"-DTESSERA_ROOT={root}", f"-DSRC={prefix_src}",
            f"-DBIN={os.path.join(work, 'build-prefix')}", f"-DCONFIG={args.config}", "-DCONFIGURE_ARGS=",
            f"-DEXPECT_BACKENDS={default_mask}", "-DEXPECT_NO_ENV=0", *gen, "-P", os.path.join(embed_src, "run.cmake")],
            cwd=work, env=env)
        for line in out.splitlines():
            if "copies" in line or "context" in line:
                say("  " + line.strip().lstrip("-").strip())
        results.append("build: prefix (four copies)")
        run("prefix: shared library built from the unpacked root", [
            "cmake", f"-DTESSERA_ROOT={root}", f"-DBIN={os.path.join(work, 'build-prefix-shared')}", f"-DCONFIG={args.config}",
            f"-DPYTHON={sys.executable}", f"-DABI_CHECK={abi_check}"] + (["-DGENERATOR=" + args.generator] if args.generator else []) +
            ["-P", os.path.join(prefix_src, "shared.cmake")], cwd=work)
        results.append("build: prefix (shared exports)")

        # FetchContent with the archive itself as the URL: what a user of a release download does.
        run("FetchContent: the archive as the source of Tessera", [
            "cmake", "-DMODE=subdirectory", "-DPARENT_STD=20", f"-DTESSERA_ROOT={os.path.abspath(args.archive).replace(os.sep, '/')}", f"-DSRC={fetch_src}",
            f"-DBIN={os.path.join(work, 'build-fetch')}", f"-DCONFIG={args.config}", "-DCONFIGURE_ARGS=",
            f"-DEXPECT_BACKENDS={default_mask}", "-DEXPECT_NO_ENV=0", *gen, "-P", os.path.join(embed_src, "run.cmake")], cwd=work, env=env)
        results.append("FetchContent from the archive")

        # A port, end to end: the template backend and the conformance suite of the archive's own porting/ directory.
        no_native = {"win32": ["-DTESSERA_WITH_WGL=OFF", "-DTESSERA_WITH_EGL=OFF"], "darwin": ["-DTESSERA_WITH_CGL=OFF"]}.get(
            sys.platform, ["-DTESSERA_WITH_GLX=OFF", "-DTESSERA_WITH_EGL=OFF"])
        out = run("extra backend: the null backend added to the unpacked SDK, conformance suite run against it", [
            "cmake", "-DMODE=embed", "-DPARENT_STD=17", f"-DTESSERA_ROOT={root}", f"-DSRC={extra_src}",
            f"-DBIN={os.path.join(work, 'build-extra')}", f"-DCONFIG={args.config}", "-DCONFIGURE_ARGS=" + "|".join(no_native),
            "-DEXPECT_BACKENDS=0", "-DEXPECT_NO_ENV=0", *gen, "-P", os.path.join(embed_src, "run.cmake")], cwd=work, env=env)
        for line in out.splitlines():
            if "passed," in line:
                say("  " + line.strip().lstrip("-").strip())
        results.append("extra backend (conformance)")

        # No CMake at all: the compiler lines of the archive's own modules/context/cmake/build-recipe.py, run by the harness.
        recipe_compilers = ["msvc"] if sys.platform == "win32" else (["clang"] if sys.platform == "darwin" else ["gcc", "clang"])
        for compiler in recipe_compilers:
            for label, extra in (("static", []), ("unity", ["--unity"]), ("deterministic", ["--unity", "--deterministic"])):
                proc = subprocess.run([sys.executable, recipe_run, "--root", root, "--compiler", compiler, "--work",
                                       os.path.join(work, f"build-recipe-{compiler}-{label}"), "--expect-backends", str(default_mask),
                                       "--consumer-dir", embed_src] + extra, cwd=work, capture_output=True, text=True, errors="replace")
                say(f"recipe: {compiler} {label}: " + ("skipped, not installed" if proc.returncode == 77 else
                                                       "passed" if proc.returncode == 0 else "FAILED"))
                if proc.returncode not in (0, 77):
                    raise Failure(f"the no-CMake recipe ({compiler}, {label}) failed:\n" + (proc.stdout + proc.stderr)[-3000:])
                if proc.returncode == 0:
                    results.append(f"recipe: {compiler} {label}")

        # Top level: the SDK's own root CMakeLists.txt, shared library, install, consumed through find_package.
        top = os.path.join(work, "build-top")
        prefix = os.path.join(work, "prefix")
        configure = ["cmake", "-S", root, "-B", top, f"-DCMAKE_BUILD_TYPE={args.config}", "-DTESSERA_BUILD_SHARED=ON",
                     f"-DCMAKE_INSTALL_PREFIX={prefix}"]
        if args.generator:
            configure += ["-G", args.generator]
        out = run("top-level: configure the unpacked SDK", configure, cwd=work)
        for expected in ("tests are not part of this source distribution", "tessera-diag is not part of this source distribution"):
            if expected not in out:
                raise Failure(f"top-level configure did not report that the add-ons are absent ('{expected}')")
        run("top-level: build", ["cmake", "--build", top, "--config", args.config, "--parallel"], cwd=work)
        run("top-level: install", ["cmake", "--install", top, "--config", args.config], cwd=work)
        results.append("top-level build and install")

        consumer_build = os.path.join(work, "build-consumer")
        run("package consumer: configure (find_package(Tessera))", [
            "cmake", "-S", package_consumer, "-B", consumer_build, f"-DCMAKE_PREFIX_PATH={prefix}",
            f"-DCMAKE_BUILD_TYPE={args.config}"] + (["-G", args.generator] if args.generator else []), cwd=work)
        run("package consumer: build", ["cmake", "--build", consumer_build, "--config", args.config], cwd=work)
        exe = next((p for p in (os.path.join(consumer_build, "consumer"), os.path.join(consumer_build, args.config, "consumer.exe"),
                                os.path.join(consumer_build, "consumer.exe")) if os.path.isfile(p)), None)
        if not exe:
            raise Failure("the package consumer was not built")
        run_env = dict(os.environ)
        run_env["PATH"] = os.path.join(prefix, "bin") + os.pathsep + run_env.get("PATH", "")
        run_env["LD_LIBRARY_PATH"] = os.path.join(prefix, "lib") + os.pathsep + run_env.get("LD_LIBRARY_PATH", "")
        run_env["DYLD_LIBRARY_PATH"] = os.path.join(prefix, "lib") + os.pathsep + run_env.get("DYLD_LIBRARY_PATH", "")
        run("package consumer: run", [exe], cwd=work, env=run_env, expect_in_output=f"tessera {info['version']}")
        results.append("installed package consumed with find_package")

        run("ABI check of the built shared library", [sys.executable, abi_check, "--lib", find_library(top)], cwd=work)
        results.append("ABI check")
    except Failure as e:
        print(f"\nsdk-smoke: FAILED\n{e}", file=sys.stderr)
        if not args.keep:
            shutil.rmtree(work, ignore_errors=True)
        return 1
    if args.keep:
        say(f"kept {work}")
    else:
        shutil.rmtree(work, ignore_errors=True)
    print("\nsdk-smoke: passed: " + "; ".join(results))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
