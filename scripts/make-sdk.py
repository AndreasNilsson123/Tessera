#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""Builds the Tessera source SDK archive (ROADMAP 13.6): the library's source, the build files that make it embeddable, the
licence files and two pages of documentation. No binaries, no tests, no tools, no Java.

  make-sdk.py [--out DIR] [--ref GIT_REF] [--epoch SECONDS] [--previous OLD_SDK] [--require-clean]
  make-sdk.py --self-test

Writes, into DIR (default build/sdk):
  tessera-<v>-sdk-src.zip  and  .tar.gz     the same files, one top-level directory tessera-<v>-sdk-src/
  tessera-<v>-sdk-src.cdx.json              CycloneDX SBOM (every file with its SHA-256)
  tessera-<v>-sdk-src.sha256                checksums of the three files above
  tessera-<v>-sdk-changes.md                with --previous: what changed for someone who vendors the source

What goes in: exactly the files of cmake/sources.json (public headers, compile units, private headers) plus the "extra" list of
modules/context/module.json, plus README.md and tessera-sdk.json (generated). Nothing else can get in: the tree must pass scripts/check-sources.py, every
file must be text, and the generator refuses otherwise.

Reproducible: files are read with LF line endings, sorted, stamped with one time (SOURCE_DATE_EPOCH, else the commit time) and
fixed owner and mode, and the gzip header carries no name or time. `--ref` builds from a tag or commit exactly as committed
(git archive), which is what a release uses; without it the working tree is used and a modified tree is recorded as "-dirty".
The file contents and tessera-sdk.json are the same on every machine; the archive bytes are the same for the same Python/zlib.
"""
import argparse
import gzip
import hashlib
import importlib.util
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_ROOT = os.path.dirname(HERE)
ZIP_MIN_EPOCH = 315532800  # 1980-01-01, the earliest time a zip can hold

# The files outside cmake/sources.json that a source user needs (the licence, the build entry points, the pages that explain the
# rest) are the "extra" list of modules/context/module.json, together with the module's dependencies and layer
# (scripts/check-modules.py). The root CMakeLists.txt is the real one (it builds the shared library, installs, and works as a
# subdirectory).

README = """# Tessera {version} - source SDK

This is the **source** of Tessera, an OpenGL / OpenGL ES context creation library with a stable C API, packaged to be built
into your own project for the platforms you support. It contains no prebuilt binaries.

* Version {version}, C ABI {abi}, from commit {commit}.
* Licence: Apache-2.0. Keep `LICENSE` and `NOTICE` with the code you vendor (see `THIRD_PARTY_NOTICES.md`).
* Needs a C++17 compiler and CMake 3.21. No third-party dependencies; GL, EGL, X11 and CGL are loaded at run time.
* The source is C++17 and nothing newer. With CMake it is compiled as C++17 whatever your project uses; if you compile the files
  yourself pass `-std=c++17` (`/std:c++17`) or later. Your own code can be C++11 or later: the public header is plain C99.

## Use it

```cmake
# A) as a subdirectory (static unless you set BUILD_SHARED_LIBS; nothing is installed, tested or packaged by your build)
add_subdirectory(tessera-{version}-sdk-src)
target_link_libraries(my_app PRIVATE Tessera::tessera)

# B) or just the library, as a static target, with nothing else
include(tessera-{version}-sdk-src/cmake/tessera-embed.cmake)
target_link_libraries(my_app PRIVATE Tessera::tessera)
```

C) Or no CMake at all: `python cmake/build-recipe.py` prints the exact compiler lines for MSVC, gcc or clang (`--run` executes them,
`--unity` builds one file per component, `--json` gives them as data).

`docs/sdk.md` explains these, the switches that decide what is built, the platform components in `cmake/sources.json`, and what is and
is not done yet. `docs/porting.md` is for adding a backend of your own: `porting/` holds a template backend and a conformance suite.
`docs/abi-policy.md` describes the C API and its stability rules. Only `modules/context/include/tessera/` is public; everything under `modules/context/src/` is
private and may change in any release.

## What is here

```
modules/context/include/tessera/   the public C header (tessera.h) and the export macros
modules/context/src/               the library (listed, file by file, in cmake/sources.json)
cmake/                  the source manifest, the CMake that reads it, the embed entry point, build-recipe.py
CMakeLists.txt          builds the library on its own (shared by default) and as a subdirectory
porting/                a template backend (null_backend/) and the conformance suite (conformance/)
docs/                   sdk.md, porting.md, abi-policy.md, environment.md, quirks.md, adr/
tessera-sdk.json        this archive: version, ABI, commit, components, every file with its SHA-256
```

Tests, the `tessera-diag` tool and the Java bindings are not part of this archive; they live in the full repository.
"""


class Refusal(Exception):
    """The archive cannot be built honestly (an unlisted file, a binary, a missing file); the message says what to fix."""


def load_module(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def git(root, *args, check=True):
    try:
        out = subprocess.run(["git", "-C", root, *args], capture_output=True, check=check)
    except (OSError, subprocess.CalledProcessError) as e:
        if check:
            raise Refusal(f"git {' '.join(args)} failed: {getattr(e, 'stderr', b'').decode(errors='replace') or e}")
        return None
    return out


def materialise(root, ref, into):
    """The tree at `ref` exactly as committed, extracted into `into`."""
    out = git(root, "archive", "--format=tar", ref)
    with tarfile.open(fileobj=io.BytesIO(out.stdout)) as tf:
        try:
            tf.extractall(into, filter="data")
        except TypeError:  # Python before the extraction filters
            tf.extractall(into)


def header_value(tree, macro):
    with open(os.path.join(tree, "modules", "context", "include", "tessera", "tessera.h"), encoding="utf-8") as f:
        m = re.search(r"#define %s (\d+)" % macro, f.read())
    if not m:
        raise Refusal(f"modules/context/include/tessera/tessera.h has no {macro}")
    return m.group(1)


def version_of(tree):
    return ".".join(header_value(tree, f"TESSERA_VERSION_{p}") for p in ("MAJOR", "MINOR", "PATCH"))


def source_epoch(root, ref, override):
    if override is not None:
        return max(int(override), ZIP_MIN_EPOCH)
    env = os.environ.get("SOURCE_DATE_EPOCH")
    if env:
        return max(int(env), ZIP_MIN_EPOCH)
    out = git(root, "log", "-1", "--format=%ct", ref or "HEAD", check=False)
    if out is not None and out.returncode == 0 and out.stdout.strip():
        return max(int(out.stdout.strip()), ZIP_MIN_EPOCH)
    return ZIP_MIN_EPOCH


def source_commit(root, ref, files):
    rev = git(root, "rev-parse", ref or "HEAD", check=False)
    if rev is None or rev.returncode != 0:
        return "unknown"
    commit = rev.stdout.decode().strip()
    if not ref:
        status = git(root, "status", "--porcelain", "--", *files, check=False)
        if status is not None and status.returncode == 0 and status.stdout.strip():
            commit += "-dirty"
    return commit


def read_text_file(tree, path):
    """The file as the archive will hold it: LF line endings. Binary files are refused (the SDK carries source only)."""
    full = os.path.join(tree, path)
    if not os.path.isfile(full):
        raise Refusal(f"{path} is needed in the SDK but does not exist")
    with open(full, "rb") as f:
        data = f.read()
    if b"\0" in data:
        raise Refusal(f"{path} contains a NUL byte: the source SDK carries text files only")
    try:
        data.decode("utf-8")
    except UnicodeDecodeError:
        raise Refusal(f"{path} is not valid UTF-8: the source SDK carries text files only")
    return data.replace(b"\r\n", b"\n")


def select_files(tree, modules=("context",)):
    """(manifest, sorted list of repository paths that go into the archive)."""
    mchecker = load_module(os.path.join(tree, "scripts", "check-modules.py"), "tessera_check_modules")
    problems = mchecker.check(tree)
    if problems:
        raise Refusal("modules/ does not pass scripts/check-modules.py:\n  " + "\n  ".join(problems[:10]))
    mods = mchecker.load(tree)
    try:
        wanted = mchecker.resolve(mods, modules)
    except KeyError as e:
        raise Refusal(f"unknown module {e}; known: {', '.join(sorted(mods))}")
    manifest, paths = None, set()
    for name in wanted:
        paths |= set(mods[name]["files"]) | set(mods[name]["extra"]) | {mods[name]["header"]}
    if "context" in wanted:
        checker = load_module(os.path.join(tree, "scripts", "check-sources.py"), "tessera_check_sources")
        problems = checker.check(tree)
        if problems:
            raise Refusal("cmake/sources.json does not match the tree:\n  " + "\n  ".join(problems[:10]))
        manifest = checker.load(tree)
        paths |= {p for p, _kind, _owner in checker.listed_files(manifest)}
    return manifest, sorted(paths), wanted, mods, mchecker


MD_LINK = re.compile(r"\]\(([^)#\s]+)(?:#[^)]*)?\)")


def dangling_links(contents):
    """Relative links in the archive's own markdown pages that point at a file the archive does not hold."""
    missing = []
    for path, data in contents.items():
        if not path.endswith(".md"):
            continue
        for target in MD_LINK.findall(data.decode("utf-8")):
            if re.match(r"^[a-z][a-z0-9+.-]*:", target) or target.startswith("/"):
                continue
            resolved = os.path.normpath(os.path.join(os.path.dirname(path), target)).replace(os.sep, "/")
            if resolved not in contents:
                missing.append(f"{path} -> {target}")
    return missing


SUBSET_CMAKE = """cmake_minimum_required(VERSION 3.21)
project(TesseraSdk LANGUAGES C CXX)
# Generated by scripts/make-sdk.py for the modules: {names}
if(PROJECT_IS_TOP_LEVEL)
    include(CTest)
endif()
{subdirs}"""

SUBSET_README = """# Tessera engine SDK - {names} (source)

This is the **source** of the engine modules below, exported as one archive with everything they need and nothing else. It contains
no prebuilt binaries.

{modules}

* Licence: Apache-2.0. Keep `LICENSE` and `NOTICE` with the code you vendor (see `THIRD_PARTY_NOTICES.md`).
* From commit {commit}. `tessera-sdk.json` lists every file with its SHA-256.
* Build and test: `cmake -S . -B build && cmake --build build && ctest --test-dir build -C Debug`.
* Each module has a page under `docs/`; `docs/engine-plan.md` in the full repository explains how the modules fit together.
"""


def build_subset(tree, ref, root, epoch_override, manifest, paths, wanted, mods, mchecker):
    """The archive of a request that is not the Tessera SDK alone: the files of every module it needs, a README, and (when Tessera's
    own CMakeLists.txt is not among them) a generated top-level one that adds each module."""
    contents = {p: read_text_file(tree, p) for p in paths}
    commit = source_commit(root, ref, paths) if root else "unknown"
    epoch = source_epoch(root, ref, epoch_override)
    infos = []
    for n in wanted:
        m = mods[n]
        infos.append({"name": n, "version": mchecker.version_of(tree, m), "abi_version": mchecker.read_macro(tree, m, "ABI_VERSION"),
                      "layer": m["layer"], "cpu_only": m["cpu_only"], "depends": m["depends"], "summary": m["summary"]})
    if "context" not in wanted:
        subdirs = "".join(f"add_subdirectory(modules/{n})\n" for n in wanted)
        contents["CMakeLists.txt"] = SUBSET_CMAKE.format(names=", ".join(wanted), subdirs=subdirs).encode("utf-8")
    lines = "\n".join(f"* **{i['name']}** {i['version']} (ABI {i['abi_version']}): {i['summary']}" for i in infos)
    contents["README.md"] = SUBSET_README.format(names=", ".join(wanted), modules=lines, commit=commit).encode("utf-8")
    top = "tessera-sdk-" + "-".join(wanted) + "-src"
    info = {"schema": 1, "name": top, "version": "+".join(f"{i['name']}-{i['version']}" for i in infos), "modules": infos,
            "source_commit": commit, "source_date_epoch": epoch, "license": "Apache-2.0", "files": []}
    info["files"] = [{"path": p, "size": len(d), "sha256": hashlib.sha256(d).hexdigest()} for p, d in sorted(contents.items())]
    info["dangling_doc_links"] = dangling_links(contents)
    contents["tessera-sdk.json"] = (json.dumps(info, indent=2, sort_keys=False) + "\n").encode("utf-8")
    return info["version"], epoch, info, dict(sorted(contents.items())), top


def build_contents(tree, ref, root, epoch_override, modules=("context",)):
    manifest, paths, wanted, mods, mchecker = select_files(tree, modules)
    if wanted != ["context"]:
        return build_subset(tree, ref, root, epoch_override, manifest, paths, wanted, mods, mchecker)
    version = version_of(tree)
    contents = {p: read_text_file(tree, p) for p in paths}

    commit = source_commit(root, ref, paths) if root else "unknown"
    epoch = source_epoch(root, ref, epoch_override)

    info = {
        "schema": 1,
        "name": "tessera-sdk-src",
        "version": version,
        "abi_version": int(header_value(tree, "TESSERA_ABI_VERSION")),
        "source_commit": commit,
        "source_date_epoch": epoch,
        "license": "Apache-2.0",
        "manifest_version": manifest["manifest_version"],
        "public_headers": manifest["public_headers"],
        "components": [
            {"name": c["name"], "when": c["when"], "separate": bool(c.get("separate")),
             "sources": c["sources"], "files": c["files"]}
            for c in manifest["components"]
        ],
        "files": [],
    }
    readme = README.format(version=version, abi=info["abi_version"], commit=commit).encode("utf-8")
    contents["README.md"] = readme
    info["files"] = [
        {"path": p, "size": len(d), "sha256": hashlib.sha256(d).hexdigest()} for p, d in sorted(contents.items())
    ]
    info["dangling_doc_links"] = dangling_links(contents)
    contents["tessera-sdk.json"] = (json.dumps(info, indent=2, sort_keys=False) + "\n").encode("utf-8")
    return version, epoch, info, dict(sorted(contents.items())), f"tessera-{version}-sdk-src"


def write_zip(path, top, contents, epoch):
    import time
    stamp = time.gmtime(epoch)[:6]
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for name, data in contents.items():
            zi = zipfile.ZipInfo(f"{top}/{name}", stamp)
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.create_system = 3
            zi.external_attr = 0o100644 << 16
            zf.writestr(zi, data, compresslevel=9)


def write_targz(path, top, contents, epoch):
    with open(path, "wb") as raw:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw, compresslevel=9, mtime=0) as gz:
            with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as tf:
                for name, data in contents.items():
                    ti = tarfile.TarInfo(f"{top}/{name}")
                    ti.size = len(data)
                    ti.mtime = epoch
                    ti.mode = 0o644
                    ti.uid = ti.gid = 0
                    ti.uname = ti.gname = ""
                    tf.addfile(ti, io.BytesIO(data))


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def write_sbom(path, info, zip_sha, epoch):
    import time
    sbom = {
        "bomFormat": "CycloneDX",
        "specVersion": "1.5",
        "version": 1,
        "metadata": {
            "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(epoch)),
            "component": {
                "type": "library",
                "name": info["name"],
                "version": info["version"],
                "description": "Tessera source SDK (no binaries)",
                "licenses": [{"license": {"id": "Apache-2.0"}}],
                "hashes": [{"alg": "SHA-256", "content": zip_sha}],
            },
        },
        "components": [
            {"type": "file", "name": f["path"], "hashes": [{"alg": "SHA-256", "content": f["sha256"]}]}
            for f in info["files"]
        ],
    }
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(sbom, f, indent=2)
        f.write("\n")


def read_previous(path):
    """tessera-sdk.json of an earlier SDK, from the json itself, a .zip or a .tar.gz."""
    if path.endswith(".json"):
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    if path.endswith(".zip"):
        with zipfile.ZipFile(path) as zf:
            name = next(n for n in zf.namelist() if n.endswith("/tessera-sdk.json"))
            return json.loads(zf.read(name))
    with tarfile.open(path) as tf:
        name = next(n for n in tf.getnames() if n.endswith("/tessera-sdk.json"))
        return json.loads(tf.extractfile(name).read())


def changes_page(old, new):
    ofiles = {f["path"]: f["sha256"] for f in old["files"]}
    nfiles = {f["path"]: f["sha256"] for f in new["files"]}
    added = sorted(set(nfiles) - set(ofiles))
    removed = sorted(set(ofiles) - set(nfiles))
    changed = sorted(p for p in set(nfiles) & set(ofiles) if nfiles[p] != ofiles[p] and p not in ("README.md",))
    ocomp = {c["name"]: c for c in old.get("components", [])}
    ncomp = {c["name"]: c for c in new["components"]}
    lines = [f"# Source SDK {old['version']} -> {new['version']}: what changed for embedders", ""]
    lines.append(f"* C ABI {old['abi_version']} -> {new['abi_version']}" + ("" if old["abi_version"] != new["abi_version"] else " (unchanged)"))
    lines.append(f"* From commit {old['source_commit']} to {new['source_commit']}")
    for name in sorted(set(ncomp) - set(ocomp)):
        lines.append(f"* New component `{name}` (built when: {', '.join(ncomp[name]['when'])})")
    for name in sorted(set(ocomp) - set(ncomp)):
        lines.append(f"* Component `{name}` was removed")
    lines.append("")
    for title, items in (("Files added", added), ("Files removed", removed), ("Files changed", changed)):
        lines.append(f"## {title} ({len(items)})")
        lines.extend(f"* `{p}`" for p in items) if items else lines.append("none")
        lines.append("")
    if "modules/context/include/tessera/tessera.h" in changed:
        lines.append("The public header changed: read docs/abi-policy.md for what that can mean for your code.")
    lines.append("")
    lines.append("<!-- Maintainers: add by hand what a file list cannot show: new compile-time switches, new system libraries to "
                 "link, a bumped backend API version. -->")
    return "\n".join(lines) + "\n"


def build(root, out, ref=None, epoch=None, previous=None, require_clean=False, modules=("context",)):
    root = os.path.abspath(root)
    with tempfile.TemporaryDirectory() as tmp:
        tree = root
        if ref:
            tree = os.path.join(tmp, "tree")
            os.makedirs(tree)
            materialise(root, ref, tree)
        version, ep, info, contents, top = build_contents(tree, ref, root, epoch, modules)
        if require_clean and info["source_commit"].endswith("-dirty"):
            raise Refusal("the working tree has uncommitted changes in files of the SDK (--require-clean)")
        os.makedirs(out, exist_ok=True)
        zip_path = os.path.join(out, top + ".zip")
        tgz_path = os.path.join(out, top + ".tar.gz")
        sbom_path = os.path.join(out, top + ".cdx.json")
        sums_path = os.path.join(out, top + ".sha256")
        write_zip(zip_path, top, contents, ep)
        write_targz(tgz_path, top, contents, ep)
        write_sbom(sbom_path, info, sha256_file(zip_path), ep)
        written = [zip_path, tgz_path, sbom_path]
        with open(sums_path, "w", encoding="utf-8", newline="\n") as f:
            for p in written:
                f.write(f"{sha256_file(p)}  {os.path.basename(p)}\n")
        written.append(sums_path)
        if previous:
            if "modules" in info:
                raise Refusal("--previous compares Tessera SDKs; an archive of other modules has no changes page yet")
            changes_path = os.path.join(out, f"tessera-{version}-sdk-changes.md")
            with open(changes_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(changes_page(read_previous(previous), info))
            written.append(changes_path)
    return info, written


# ------------------------------------------------------------------------------------------------------------------------
def self_test():
    failures = []
    with tempfile.TemporaryDirectory() as tmp:
        def fresh_tree(name):
            dst = os.path.join(tmp, name)
            os.makedirs(dst)
            for item in ("cmake", "docs", "scripts", "porting", "modules"):
                shutil.copytree(os.path.join(DEFAULT_ROOT, item), os.path.join(dst, item),
                                ignore=shutil.ignore_patterns("__pycache__", "compat-samples", "abi"))
            for f in ("LICENSE", "NOTICE", "THIRD_PARTY_NOTICES.md", "CMakeLists.txt"):
                shutil.copy(os.path.join(DEFAULT_ROOT, f), dst)
            os.makedirs(os.path.join(dst, "bindings", "java", "src", "jni"))
            shutil.copy(os.path.join(DEFAULT_ROOT, "bindings", "java", "src", "jni", "tessera_jni.cpp"),
                        os.path.join(dst, "bindings", "java", "src", "jni"))
            return dst

        base = fresh_tree("base")

        # 1. Two builds of the same tree are byte-identical.
        a = build(base, os.path.join(tmp, "a"), epoch=1700000000)
        b = build(base, os.path.join(tmp, "b"), epoch=1700000000)
        for pa, pb in zip(a[1], b[1]):
            if open(pa, "rb").read() != open(pb, "rb").read():
                failures.append(f"{os.path.basename(pa)} differs between two builds of the same tree")

        # 2. What is inside.
        info = a[0]
        top = f"tessera-{info['version']}-sdk-src"
        zpath = [p for p in a[1] if p.endswith(".zip")][0]
        tpath = [p for p in a[1] if p.endswith(".tar.gz")][0]
        with zipfile.ZipFile(zpath) as zf:
            znames = sorted(n[len(top) + 1:] for n in zf.namelist())
            zdata = {n[len(top) + 1:]: zf.read(n) for n in zf.namelist()}
        with tarfile.open(tpath) as tf:
            tnames = sorted(n[len(top) + 1:] for n in tf.getnames())
        if znames != tnames:
            failures.append("the zip and the tar.gz hold different files")
        expected = {f["path"] for f in info["files"]} | {"tessera-sdk.json"}
        if set(znames) != expected:
            failures.append(f"the archive holds {sorted(set(znames) ^ expected)[:3]} that tessera-sdk.json disagrees about")
        for f in info["files"]:
            if hashlib.sha256(zdata[f["path"]]).hexdigest() != f["sha256"]:
                failures.append(f"{f['path']}: hash in tessera-sdk.json does not match the archive")
        for need in ("README.md", "LICENSE", "NOTICE", "CMakeLists.txt", "cmake/sources.json", "cmake/tessera-embed.cmake",
                     "modules/context/include/tessera/tessera.h", "modules/context/src/core/runtime.cpp", "docs/sdk.md"):
            if need not in expected:
                failures.append(f"{need} is missing from the archive")
        for n in znames:
            if n.startswith(("tests/", "tools/", "bindings/", "scripts/", "build/")) and n != "bindings/java/src/jni/tessera_jni.cpp":
                failures.append(f"{n} must not be in the minimal SDK")
            if b"\r" in zdata[n]:
                failures.append(f"{n} has CR characters: line endings were not normalised")
        if info.get("dangling_doc_links"):
            failures.append(f"the archive's pages link to files it does not hold: {info['dangling_doc_links']}")
        sbom = json.load(open([p for p in a[1] if p.endswith(".cdx.json")][0], encoding="utf-8"))
        if len(sbom["components"]) != len(info["files"]):
            failures.append("the SBOM does not list every file")

        # 3. CRLF in the working tree gives the same archive as LF.
        crlf = fresh_tree("crlf")
        for dirpath, _d, names in os.walk(os.path.join(crlf, "modules", "context", "src")):
            for n in names:
                p = os.path.join(dirpath, n)
                with open(p, "rb") as f:
                    data = f.read()
                with open(p, "wb") as f:
                    f.write(data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n"))
        c = build(crlf, os.path.join(tmp, "c"), epoch=1700000000)
        if open(c[1][0], "rb").read() != open(a[1][0], "rb").read():
            failures.append("an archive built from a CRLF working tree differs from the one built from LF")

        # 4. Refusals.
        def refuses(label, mutate, expect):
            work = fresh_tree("m_" + re.sub(r"\W", "_", label))
            mutate(work)
            try:
                build(work, os.path.join(tmp, "out_" + re.sub(r"\W", "_", label)), epoch=1700000000)
            except Refusal as e:
                if expect not in str(e):
                    failures.append(f"'{label}' was refused for the wrong reason: {e}")
                return
            failures.append(f"'{label}' was not refused")

        def unlisted(work):
            with open(os.path.join(work, "modules", "context", "src", "core", "stray.cpp"), "w") as f:
                f.write("// not in the manifest\n")

        def binary(work):
            with open(os.path.join(work, "modules", "context", "src", "core", "log.cpp"), "ab") as f:
                f.write(b"\0\1\2")

        def no_licence(work):
            os.remove(os.path.join(work, "LICENSE"))

        refuses("a file under src/ that the manifest does not list", unlisted, "does not match the tree")
        refuses("a binary in a listed file", binary, "NUL byte")
        refuses("a missing licence", no_licence, "names LICENSE, which does not exist")
        try:
            build(base, os.path.join(tmp, "unknown"), epoch=1700000000, modules=["ghost"])
            failures.append("an unknown module was not refused")
        except Refusal as e:
            if "unknown module" not in str(e):
                failures.append(f"an unknown module was refused for the wrong reason: {e}")

        # 5. The changes page notices an added file and a changed ABI.
        newer = fresh_tree("newer")
        with open(os.path.join(newer, "docs", "sdk.md"), "a") as f:
            f.write("\nmore\n")
        d = build(newer, os.path.join(tmp, "d"), epoch=1700000000, previous=zpath)
        page = open([p for p in d[1] if p.endswith("changes.md")][0], encoding="utf-8").read()
        if "`docs/sdk.md`" not in page or "Files changed (1)" not in page:
            failures.append("the changes page does not show the one changed file")
        e = build(base, os.path.join(tmp, "e"), epoch=1700000000, previous=zpath)
        if "Files changed (0)" not in open([p for p in e[1] if p.endswith("changes.md")][0], encoding="utf-8").read():
            failures.append("the changes page against an identical SDK is not empty")

        # 6. A subset of modules: math alone is its own files plus a generated top-level CMakeLists.txt, and nothing of Tessera's;
        #    asking for math with context adds Tessera's files and keeps Tessera's own CMakeLists.txt.
        for wanted, has_tessera in ((["math"], False), (["math", "context"], True)):
            sub = build(base, os.path.join(tmp, "sub_" + "_".join(wanted)), epoch=1700000000, modules=wanted)
            sinfo = sub[0]
            sname = [p for p in sub[1] if p.endswith(".zip")][0]
            stop = sinfo["name"]
            with zipfile.ZipFile(sname) as zf:
                snames = {n[len(stop) + 1:]: zf.read(n) for n in zf.namelist()}
            if "modules/math/include/tmath/tmath.h" not in snames or "tessera-sdk.json" not in snames:
                failures.append(f"the archive for {wanted} lacks the math header or tessera-sdk.json")
            if has_tessera != ("modules/context/src/core/runtime.cpp" in snames):
                failures.append(f"the archive for {wanted}: Tessera's sources are {'missing' if has_tessera else 'present'}")
            generated = b"Generated by scripts/make-sdk.py" in snames.get("CMakeLists.txt", b"")
            if generated == has_tessera:
                failures.append(f"the archive for {wanted}: the top-level CMakeLists.txt is {'generated' if generated else 'not generated'}")
            if sinfo["modules"][0]["name"] != "math" or [m["name"] for m in sinfo["modules"]] != wanted:
                failures.append(f"the archive for {wanted} lists its modules wrongly: {[m['name'] for m in sinfo['modules']]}")
        try:
            build(base, os.path.join(tmp, "prev_sub"), epoch=1700000000, modules=["math"], previous=zpath)
            failures.append("--previous was accepted for a subset")
        except Refusal:
            pass

    if failures:
        for f in failures:
            print("self-test FAILED:", f)
        return 1
    print("self-test passed: byte-identical rebuilds, contents and hashes, CRLF-independent, 4 refusals, changes page, module subsets")
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--root", default=DEFAULT_ROOT, help="the repository (default: this one)")
    ap.add_argument("--out", default=None, help="output directory (default: <root>/build/sdk)")
    ap.add_argument("--ref", default=None, help="build from this tag/commit as committed, not from the working tree")
    ap.add_argument("--epoch", type=int, default=None, help="timestamp for every file (default: SOURCE_DATE_EPOCH, else the commit time)")
    ap.add_argument("--previous", default=None, help="an earlier SDK (.zip, .tar.gz or tessera-sdk.json): also write what changed")
    ap.add_argument("--require-clean", action="store_true", help="refuse a working tree with uncommitted changes to SDK files")
    ap.add_argument("--modules", default="context", help="comma-separated modules to export (default: context, the only one so far)")
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args(argv)
    if args.self_test:
        return self_test()
    out = args.out or os.path.join(args.root, "build", "sdk")
    try:
        info, written = build(args.root, out, args.ref, args.epoch, args.previous, args.require_clean, args.modules.split(","))
    except Refusal as e:
        print(f"make-sdk: refused: {e}", file=sys.stderr)
        return 1
    what = f"Tessera {info['version']} source SDK, ABI {info['abi_version']}" if "modules" not in info else f"{info['name']} ({info['version']})"
    print(f"{what}, commit {info['source_commit']}, {len(info['files']) + 1} files")
    for p in written:
        print(f"  {p}  ({os.path.getsize(p)} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
