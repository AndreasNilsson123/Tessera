#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
"""Checks the driver quirk table (modules/context/src/platform/common/quirks.def, ROADMAP 12.3, ADR 0020) and keeps docs/quirks.md equal to it.

  check-quirks.py                       validate the table, print it, say which entries are stale
  check-quirks.py --embed DOC           write the generated table into DOC between <!-- quirks:generated:begin --> and ...:end -->
  check-quirks.py --check-doc DOC       validate, and fail if the block in DOC is not exactly what the table generates

The rule of the table: no entry without a reproducible symptom, evidence, a test and the version it was last seen on. An entry
whose "last verified" Tessera version is more than WARN_MINORS minor versions behind the current one is reported as stale; more than
FAIL_MINORS fails the check, so a workaround for a driver nobody has seen for several releases is re-verified or removed instead of
accumulating.
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEF = ROOT / "modules" / "context" / "src" / "platform" / "common" / "quirks.def"
HEADER = ROOT / "modules" / "context" / "include" / "tessera" / "tessera.h"
HPP = ROOT / "modules" / "context" / "src" / "platform" / "common" / "quirks.hpp"
WARN_MINORS = 2
FAIL_MINORS = 4
FIELDS = ["id", "backend", "vendor", "renderer", "os", "driverMin", "driverMax", "action", "symptom", "evidence", "test",
          "lastVerified"]
BEGIN, END = "<!-- quirks:generated:begin -->", "<!-- quirks:generated:end -->"


def load_table(path=DEF):
    rows = []

    def QUIRK(*args):  # the C++ X-macro, read as Python: adjacent string literals concatenate in both languages
        rows.append(dict(zip(FIELDS, args)) if len(args) == len(FIELDS) else {"_bad": args})

    text = "\n".join("#" + l[2:] if l.lstrip().startswith("//") else l for l in path.read_text(encoding="utf-8").splitlines())
    exec(compile(text, str(path), "exec"), {"QUIRK": QUIRK})
    return rows


def current_version():
    h = HEADER.read_text(encoding="utf-8")
    return tuple(int(re.search(r"#define TESSERA_VERSION_%s (\d+)" % k, h).group(1)) for k in ("MAJOR", "MINOR", "PATCH"))


def known_actions():
    m = re.search(r"enum class QuirkAction \{(.*?)\};", HPP.read_text(encoding="utf-8"), re.S)
    return {w for w in re.findall(r"\b([A-Z][A-Za-z]+)\b\s*,", m.group(1))} if m else set()


def validate(rows):
    problems, warnings = [], []
    seen = set()
    cur = current_version()
    actions = known_actions()
    for r in rows:
        if "_bad" in r:
            problems.append("an entry has %d columns, expected %d" % (len(r["_bad"]), len(FIELDS)))
            continue
        q = r["id"]
        if not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", q):
            problems.append("%s: the id is not lower-case words joined by hyphens" % q)
        if q in seen:
            problems.append("%s: duplicate id" % q)
        seen.add(q)
        for f in ("symptom", "evidence", "test", "lastVerified", "action"):
            if not r[f].strip():
                problems.append("%s: no %s (no entry without a symptom, evidence and a test)" % (q, f))
        if not (r["backend"] or r["vendor"] or r["renderer"]):
            problems.append("%s: matches every driver" % q)
        if r["action"] not in actions:
            problems.append("%s: action '%s' is not one of %s" % (q, r["action"], sorted(actions)))
        m = re.match(r"(\d+)\.(\d+)\.(\d+)\b", r["lastVerified"])
        if not m:
            problems.append("%s: 'last verified' must start with a Tessera version (x.y.z)" % q)
            continue
        age = (cur[1] - int(m.group(2))) if int(m.group(1)) == cur[0] else 99
        if age > FAIL_MINORS:
            problems.append("%s: last verified %s, %d minor versions ago: re-verify the symptom or remove the entry" % (q, m.group(0), age))
        elif age > WARN_MINORS:
            warnings.append("%s: last verified %s, %d minor versions ago (stale at %d)" % (q, m.group(0), age, FAIL_MINORS + 1))
    return problems, warnings


def cell(s):
    return s.replace("|", "\\|") if s else "any"


def render(rows):
    out = ["| id | matches | action | symptom | evidence | test | last verified |", "|---|---|---|---|---|---|---|"]
    for r in rows:
        match = ", ".join(x for x in (
            "backend " + r["backend"] if r["backend"] else "", "vendor contains '%s'" % r["vendor"] if r["vendor"] else "",
            "renderer contains '%s'" % r["renderer"] if r["renderer"] else "", "os " + r["os"] if r["os"] else "",
            "driver >= " + r["driverMin"] if r["driverMin"] else "", "driver <= " + r["driverMax"] if r["driverMax"] else "") if x)
        out.append("| `%s` | %s | %s | %s | %s | %s | %s |" % (
            r["id"], cell(match), r["action"], cell(r["symptom"]), cell(r["evidence"]), cell(r["test"]), cell(r["lastVerified"])))
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--embed", metavar="DOC")
    ap.add_argument("--check-doc", metavar="DOC")
    args = ap.parse_args()
    rows = load_table()
    problems, warnings = validate(rows)
    for w in warnings:
        print("WARN:", w)
    for p in problems:
        print("FAIL:", p)
    block = "\n\n" + render(rows) + "\n\n"
    for path, writing in ((args.embed, True), (args.check_doc, False)):
        if not path:
            continue
        doc = Path(path).read_text(encoding="utf-8").replace("\r\n", "\n")
        if BEGIN not in doc or END not in doc:
            print("FAIL: %s has no %s ... %s block" % (path, BEGIN, END))
            return 1
        a, b = doc.index(BEGIN) + len(BEGIN), doc.index(END)
        if writing:
            Path(path).write_text(doc[:a] + block + doc[b:], encoding="utf-8", newline="")
            print("wrote the generated table of", path)
        elif doc[a:b] != block:
            print("FAIL: the table in %s is not what quirks.def generates (run: python scripts/check-quirks.py --embed %s)" % (path, path))
            return 1
    if problems:
        return 1
    if not (args.embed or args.check_doc):
        print(render(rows))
    print("ok: %d quirk(s), %d stale warning(s)" % (len(rows), len(warnings)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
