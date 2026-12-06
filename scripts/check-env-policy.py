#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""Checks that every TESSERA_* environment variable is read through readEnv()/envIsSet() (ROADMAP 13.3, TESSERA_NO_ENV).

A product that compiles Tessera with TESSERA_NO_ENV promises its users that no environment variable of theirs can choose which
driver or library gets loaded. That promise holds only if there is exactly one place that reads the environment for Tessera's own
names: modules/context/src/core/env.cpp. This check fails on

  * a call of getenv / std::getenv / _dupenv_s / secure_getenv / GetEnvironmentVariable anywhere under src/ outside env.cpp whose
    argument names a TESSERA_ variable (or is not a string literal, so that it cannot be shown to be harmless);
  * a TESSERA_* name used with readEnv()/envIsSet() that docs/environment.md does not describe (a variable nobody documented
    cannot be turned off knowingly).

System variables read with a literal name that does not start with TESSERA_ (DISPLAY, WAYLAND_DISPLAY, ...) are not Tessera's and
are allowed.

  check-env-policy.py [--root DIR]     check a tree
  check-env-policy.py --self-test      mutate a temporary copy and require each mutation to be reported
"""
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_ROOT = os.path.dirname(HERE)

RAW_READ = re.compile(r"\b(?:std::)?(getenv|secure_getenv|_dupenv_s|_wgetenv|GetEnvironmentVariable[AW]?)\s*\(([^;]*)")
NAME_ARG = {"_dupenv_s": 2}  # which argument names the variable (the others take it first)
WRAPPED = re.compile(r"\b(?:readEnv|envIsSet)\s*\(\s*\"(TESSERA_[A-Z0-9_]+)\"")


def source_files(root):
    for dirpath, _dirs, names in os.walk(os.path.join(root, "modules", "context", "src")):
        for n in names:
            if n.endswith((".cpp", ".hpp", ".h", ".c")):
                yield os.path.join(dirpath, n)


def documented(root):
    path = os.path.join(root, "docs", "environment.md")
    try:
        with open(path, encoding="utf-8") as f:
            return set(re.findall(r"TESSERA_[A-Z0-9_]+", f.read()))
    except OSError:
        return set()


def check(root):
    problems = []
    docs = documented(root)
    for path in sorted(source_files(root)):
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        with open(path, encoding="utf-8", errors="replace") as f:
            text = f.read()
        in_env_cpp = rel == "modules/context/src/core/env.cpp"
        for m in RAW_READ.finditer(text):
            if in_env_cpp:
                continue
            args = m.group(2).split(",")
            index = NAME_ARG.get(m.group(1), 0)
            arg = (args[index] if index < len(args) else "").strip().rstrip(")").strip()
            line = text.count("\n", 0, m.start()) + 1
            literal = re.fullmatch(r'"([^"]*)"', arg)
            if literal and not literal.group(1).startswith("TESSERA_"):
                continue  # a system variable
            what = f"the TESSERA variable {literal.group(1)}" if literal else f"'{arg}' (not a string literal)"
            problems.append(f"{rel}:{line}: {m.group(1)}() reads {what} directly: use readEnv()/envIsSet() (core/env.hpp)")
        for m in WRAPPED.finditer(text):
            name = m.group(1)
            if name not in docs and name != "TESSERA_NO_ENV":
                line = text.count("\n", 0, m.start()) + 1
                problems.append(f"{rel}:{line}: {name} is read but not described in docs/environment.md")
    return problems


def self_test():
    failures = []
    with tempfile.TemporaryDirectory() as tmp:
        base = os.path.join(tmp, "base")
        os.makedirs(os.path.join(base, "docs"))
        shutil.copytree(os.path.join(DEFAULT_ROOT, "modules", "context", "src"), os.path.join(base, "modules", "context", "src"))
        shutil.copy(os.path.join(DEFAULT_ROOT, "docs", "environment.md"), os.path.join(base, "docs"))
        if check(base):
            failures.append("the unmodified tree reported problems: " + "; ".join(check(base)[:3]))

        def mutate(label, fn, expect):
            work = os.path.join(tmp, "work")
            shutil.rmtree(work, ignore_errors=True)
            shutil.copytree(base, work)
            fn(work)
            got = check(work)
            if not any(expect in p for p in got):
                failures.append(f"mutation '{label}' was not reported (looked for '{expect}', got {got[:2]})")

        def append(rel, text):
            def f(work):
                with open(os.path.join(work, rel), "a", encoding="utf-8") as fh:
                    fh.write(text)
            return f

        mutate("getenv of a TESSERA variable", append("modules/context/src/core/log.cpp", '\nstatic const char* leak = std::getenv("TESSERA_BACKEND");\n'),
               "reads the TESSERA variable TESSERA_BACKEND directly")
        mutate("getenv of a name that is not a literal", append("modules/context/src/core/log.cpp", "\nstatic const char* leak2 = getenv(name);\n"),
               "not a string literal")
        mutate("_dupenv_s of a TESSERA variable", append("modules/context/src/core/log.cpp", '\nstatic int leak3 = _dupenv_s(&p, &n, "TESSERA_X");\n'),
               "reads the TESSERA variable TESSERA_X")
        mutate("an undocumented variable", append("modules/context/src/core/log.cpp", '\nstatic bool b = readEnv("TESSERA_NOT_DOCUMENTED", s);\n'),
               "not described in docs/environment.md")
        # A system variable and the wrapper itself are fine.
        work = os.path.join(tmp, "ok")
        shutil.copytree(base, work)
        with open(os.path.join(work, "modules", "context", "src", "core", "log.cpp"), "a", encoding="utf-8") as fh:
            fh.write('\nstatic const char* d = std::getenv("DISPLAY");\n')
        if check(work):
            failures.append("a system variable (DISPLAY) was reported")
    if failures:
        for f in failures:
            print("self-test FAILED:", f)
        return 1
    print("self-test passed: 4 mutations reported, system variables and the wrapper accepted")
    return 0


def main(argv):
    root = DEFAULT_ROOT
    args = list(argv)
    if "--self-test" in args:
        return self_test()
    if "--root" in args:
        i = args.index("--root")
        root = os.path.abspath(args[i + 1])
    problems = check(root)
    for p in problems:
        print("env-policy:", p)
    if problems:
        print(f"{len(problems)} problem(s)")
        return 1
    print("env-policy: every TESSERA_* variable is read through readEnv()/envIsSet() and documented")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
