# ADR 0020: driver quirks as data, with evidence (ROADMAP 12.3)

Status: accepted (chunk 12). One new attempt kind (`TESSERA_ATTEMPT_QUIRK`, ABI 0.16.0 baseline updated); no struct changed.

## What the roadmap assumed, and what the code actually had

12.3 started from "the first entries already exist, scattered as one-off code" and listed five seeds. A search of `src/` for what is
conditional on *who the driver is* finds **one** behaviour: sharing on Microsoft's GDI Generic renderer. The other four are not vendor
quirks:

- `wglMakeCurrent(NULL, rc)` refused by NVIDIA: not in the code (a drawable-less make-current is *tried* on GLX and, when the driver
  refuses it, a hidden window is made; that is detected by the failure, for every driver).
- `ERROR_INVALID_DATA` for an unsupported request: one row of the error table (`create_errors.hpp`), keyed by the code, not the vendor,
  and tested per row. Making it NVIDIA-only would turn the same code from another driver into a platform error with no evidence that
  they do not use it.
- GLVND's stub for any `gl*` name: refused by prefix for every GLX/EGL driver (the stub is a loader behaviour, not a driver's).
- One current context per thread across GLX and EGL on Mesa: the other library's GLX context is released before EGL binds; harmless
  where it is not needed, and nobody has shown a driver where it is wrong.
- Mesa D3D12 `glXDestroyContext` crash with many live contexts: seen on one system only; the roadmap says "only if reproduced on a
  second system". It has not been.

Moving those into a table with a vendor match would be inventing evidence. They stay generic; `docs/quirks.md` says why.

## Decisions

1. **The table is data**: `src/platform/common/quirks.def`, read by C++ as an X-macro and by `scripts/check-quirks.py` as Python. Columns:
   id, backend, GL_VENDOR substring, GL_RENDERER substring, OS, driver-version range (taken from `GL_VERSION`: `NVIDIA 546.30`,
   `Mesa 23.2.1`), action, symptom, evidence, test, last-verified (Tessera version and machine). The actions are a closed enum
   (`QuirkAction`); only the one the seed needs exists (`ReuseParentFormat`). New actions (drop an attribute, skip an attempt, tolerate
   an error code, cap a resource count, warn) are added when an entry with evidence needs one, not before.
2. **Applying is observable and switchable**: logged once at INFO, a `TESSERA_ATTEMPT_QUIRK` step in the trace of the call that used it
   (so it is in `TesseraProbeReport.attempts`, `Tessera.attempts()`/`ProbeReport.attempts()` in Java and `tessera-diag`), and
   `TESSERA_QUIRKS=off | -id | +id` (`+id` forces a quirk on any driver: to find out whether it would help, and how the tests exercise
   an effect without the driver that needs it).
3. **Identity**: WGL reads `GL_VENDOR/RENDERER/VERSION` from its bootstrap context (`WglShared::identity`). GLX and EGL have no
   bootstrap context, so their identity is known only after the first context; no entry needs it yet, so it is **not built**.
4. **The seed** `wgl-gdi-generic-share-same-format`: on GDI Generic (the hosted Windows runner, measured in chunk 10) a context can share
   only with a parent of the *same* pixel format. Until now every WGL child reused the parent's format whenever it served the request
   (added for a rule that ADR 0019 retracted). It is now the quirk: on every other driver the child gets its own best-ranked format.
   Tested by forcing it on the NVIDIA driver (`test_wgl` "sharing quirk": forced, the child has the parent's format and the trace says
   why; off, it has another one) and, for the real renderer, by CI's hosted job where it applies by itself and, switched off, the
   create is refused with an explanation.
5. **Evidence intake**: `tessera-diag --report` writes the `--json` report plus, per backend, the OpenGL extension list and the quirks
   that apply (a sharing create is made and its trace read); display names are replaced by `(set)`; nothing is sent anywhere. A quirk
   pull request attaches one (`docs/quirks.md`).
6. **Expiry**: `scripts/check-quirks.py` (ctest `quirks_check`) validates the table (unique ids, every column, a known action, an
   entry that matches *some* driver), keeps `docs/quirks.md` equal to it, warns when the last-verified version is more than two minor
   versions old and fails past four. This replaces "docs/compat.md lists them": a failing check is harder to ignore than a list.

## Not done

- GLX and EGL identity; every action but one; quirks for a driver other than the seed's. The exit criterion "at least the seed entries"
  is met by the one seed there is; "no vendor-name `if` outside the table" holds (the remaining vendor strings in the WGL backend
  identify adapters by PCI id and are the feature, not a workaround).
- The seed's renderer has not been seen on this machine, only on the hosted runner.
