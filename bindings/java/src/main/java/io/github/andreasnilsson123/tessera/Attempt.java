// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
package io.github.andreasnilsson123.tessera;

/**
 * One step a create, probe or attach took, and how it ended (ABI 0.16.0): {@link Tessera#attempts()},
 * {@link ProbeReport#attempts()}. When a request fails these say why.
 */
public final class Attempt {
    /** What kind of step it was. */
    public enum Kind {
        /** Choosing a framebuffer format. */
        CONFIG,
        /** One OpenGL version rung. */
        VERSION,
        /** Making a window or pbuffer surface for a format. */
        SURFACE,
        /** A backend declined or failed as a whole. */
        BACKEND,
        /** A known driver behaviour was worked around: {@link Attempt#detail()} is the quirk's id (docs/quirks.md). */
        QUIRK,
        UNKNOWN;

        static Kind of(int nativeValue) {
            return nativeValue >= 1 && nativeValue <= 5 ? values()[nativeValue - 1] : UNKNOWN;
        }
    }

    private final Kind kind;
    private final Result result;
    private final int relaxed;
    private final int versionMajor;
    private final int versionMinor;
    private final long configId;
    private final String backend;
    private final String detail;

    Attempt(int[] v, int at, long configId, String backend, String detail) {
        kind = Kind.of(v[at]);
        result = Result.of(v[at + 1]);
        relaxed = v[at + 2];
        versionMajor = v[at + 3];
        versionMinor = v[at + 4];
        this.configId = configId;
        this.backend = backend == null ? "" : backend;
        this.detail = detail == null ? "" : detail;
    }

    public Kind kind() {
        return kind;
    }

    /** {@link Result#SUCCESS} or what the step ended with. */
    public Result result() {
        return result;
    }

    /** CONFIG: {@link Relaxed} bits of that format against the request. */
    public int relaxed() {
        return relaxed;
    }

    /** VERSION: the rung. */
    public int versionMajor() {
        return versionMajor;
    }

    public int versionMinor() {
        return versionMinor;
    }

    /** CONFIG, SURFACE: the native id of the format. */
    public long configId() {
        return configId;
    }

    public String backend() {
        return backend;
    }

    /** What the driver said, or what was missing. */
    public String detail() {
        return detail;
    }

    @Override
    public String toString() {
        return "[" + backend + "] " + kind + (kind == Kind.VERSION ? " " + versionMajor + "." + versionMinor : configId != 0 ? " #" + configId : "")
                + ": " + result + (detail.isEmpty() ? "" : " - " + detail);
    }
}
