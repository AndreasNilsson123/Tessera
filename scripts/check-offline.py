#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""The library build is offline and generates nothing (ROADMAP 13.2).

An embedder takes Tessera's source into a build that may have no network, may be audited, and compares build outputs. So the build of
the library itself must not fetch anything, run a program to produce a file, or put the date into the binary. This checks the
parts that can be checked by reading:

  * CMakeLists.txt, modules/context/CMakeLists.txt and modules/context/cmake/*.cmake use none of FetchContent, ExternalProject, file(DOWNLOAD|UPLOAD), execute_process,
    add_custom_command, add_custom_target, configure_file, file(WRITE|APPEND|GENERATE|COPY), try_compile, try_run;
    find_package is only for Threads (always) and Java/JNI (the optional Java bindings); find_program only for clang-tidy;
  * modules/context/src/ and modules/context/include/ do not use __DATE__, __TIME__ or __TIMESTAMP__.

(That two builds of the same source give the same object files is tested separately: modules/context/tests/recipe/run.py --deterministic.)

  check-offline.py [--root DIR]    exit 1 on a finding
  check-offline.py --self-test
"""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

FORBIDDEN_COMMANDS = [
    (r"FetchContent\w*\s*\(", "FetchContent fetches over the network"),
    (r"ExternalProject\w*\s*\(", "ExternalProject downloads and builds something else"),
    (r"file\s*\(\s*(DOWNLOAD|UPLOAD)\b", "file(DOWNLOAD/UPLOAD) uses the network"),
    (r"execute_process\s*\(", "execute_process runs a program during configuration"),
    (r"add_custom_command\s*\(", "add_custom_command generates files"),
    (r"add_custom_target\s*\(", "add_custom_target runs programs"),
    (r"configure_file\s*\(", "configure_file generates a file"),
    (r"file\s*\(\s*(WRITE|APPEND|GENERATE|COPY)\b", "file(WRITE/APPEND/GENERATE/COPY) generates files"),
    (r"try_compile\s*\(|try_run\s*\(", "try_compile/try_run build probes at configure time"),
]
FIND_PACKAGE_OK = {"Threads", "Java", "JNI"}
FIND_PROGRAM_OK = {"TESSERA_CLANG_TIDY_EXE"}
SOURCE_BANNED = re.compile(r"\b__(DATE|TIME|TIMESTAMP)__\b")


def strip_cmake_comments(text):
    out = []
    for line in text.splitlines():
        out.append(re.sub(r"(?<!\\)#.*", "", line))
    return "\n".join(out)


def check_cmake_text(name, text):
    problems = []
    text = strip_cmake_comments(text)
    for pattern, why in FORBIDDEN_COMMANDS:
        for m in re.finditer(pattern, text, flags=re.I):
            line = text.count("\n", 0, m.start()) + 1
            problems.append("%s:%d: %s" % (name, line, why))
    for m in re.finditer(r"find_package\s*\(\s*(\w+)", text, flags=re.I):
        if m.group(1) not in FIND_PACKAGE_OK:
            problems.append("%s:%d: find_package(%s): only %s are allowed in the library build" %
                            (name, text.count("\n", 0, m.start()) + 1, m.group(1), "/".join(sorted(FIND_PACKAGE_OK))))
    for m in re.finditer(r"find_program\s*\(\s*(\w+)", text, flags=re.I):
        if m.group(1) not in FIND_PROGRAM_OK:
            problems.append("%s:%d: find_program(%s): the library build runs no program" %
                            (name, text.count("\n", 0, m.start()) + 1, m.group(1)))
    return problems


def check_source_text(name, text):
    problems = []
    for i, line in enumerate(text.splitlines(), 1):
        code = re.sub(r"//.*", "", line)
        if SOURCE_BANNED.search(code):
            problems.append("%s:%d: %s puts the build time into the binary" % (name, i, SOURCE_BANNED.search(code).group(0)))
    return problems


def check(root):
    problems = []
    cmake_files = [os.path.join(root, "CMakeLists.txt"), os.path.join(root, "modules", "context", "CMakeLists.txt")]
    cmake_dir = os.path.join(root, "modules", "context", "cmake")
    cmake_files += [os.path.join(cmake_dir, f) for f in sorted(os.listdir(cmake_dir)) if f.endswith(".cmake")]
    for path in cmake_files:
        with open(path, encoding="utf-8") as f:
            problems += check_cmake_text(os.path.relpath(path, root).replace(os.sep, "/"), f.read())
    for top in ("modules/context/src", "modules/context/include"):
        for dirpath, _dirs, names in os.walk(os.path.join(root, top)):
            for n in sorted(names):
                if n.endswith((".c", ".cpp", ".h", ".hpp", ".def")):
                    path = os.path.join(dirpath, n)
                    with open(path, encoding="utf-8") as f:
                        problems += check_source_text(os.path.relpath(path, root).replace(os.sep, "/"), f.read())
    return problems


def self_test():
    assert not check_cmake_text("ok.cmake", "find_package(Threads REQUIRED)\n# FetchContent_Declare(x)\nproject(x)\n")
    for bad in ("FetchContent_Declare(x URL y)", "file(DOWNLOAD http://x y)", "execute_process(COMMAND git rev-parse HEAD)",
                "add_custom_command(OUTPUT x COMMAND y)", "configure_file(a b)", "file(GENERATE OUTPUT x CONTENT y)",
                "find_package(OpenGL REQUIRED)", "find_program(GIT git)", "ExternalProject_Add(x)", "try_compile(R a b)"):
        assert check_cmake_text("bad.cmake", bad + "\n"), bad
    assert not check_source_text("ok.cpp", "int x; // __DATE__ is not used\n")
    assert check_source_text("bad.cpp", 'const char* d = __DATE__;\n')
    assert check_source_text("bad.cpp", 'const char* d = __TIME__ ;\n')
    print("check-offline self-test: ok")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=ROOT)
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()
    if args.self_test:
        self_test()
        return 0
    problems = check(args.root)
    for p in problems:
        print("offline: " + p)
    if problems:
        return 1
    print("offline: the library build fetches nothing, generates nothing and embeds no date")
    return 0


if __name__ == "__main__":
    sys.exit(main())
