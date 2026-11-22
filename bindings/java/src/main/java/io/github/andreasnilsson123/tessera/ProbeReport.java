// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
package io.github.andreasnilsson123.tessera;

/**
 * The answer to "would this request work here, and what would I get?" (see {@link Tessera#probe(ContextConfig)}). A probe
 * really creates the context, reads it back and destroys it again, so the answer is what {@link Context#create} would do.
 */
public final class ProbeReport {
    private final Result result;
    private final ContextInfo info;
    private final String backend;
    private final String message;
    private final java.util.List<Attempt> attempts;

    ProbeReport(Result result, ContextInfo info, String backend, String message, java.util.List<Attempt> attempts) {
        this.result = result;
        this.info = info;
        this.backend = backend;
        this.message = message;
        this.attempts = attempts;
    }

    /** What the probe tried, in order (ABI 0.16.0): the formats, the version rungs, the surfaces. The answer to "why". */
    public java.util.List<Attempt> attempts() {
        return attempts;
    }

    /** What {@link Context#create} would fail with, or {@link Result#SUCCESS}. */
    public Result result() {
        return result;
    }

    public boolean succeeded() {
        return result == Result.SUCCESS;
    }

    /** What the driver would give; {@code null} unless {@link #succeeded()}. */
    public ContextInfo info() {
        return info;
    }

    /** The backend that answered ({@code "wgl"}, {@code "glx"}, {@code "egl"}, {@code "cgl"}) or the last one that was asked. */
    public String backend() {
        return backend;
    }

    /** Why it failed; empty on success. */
    public String message() {
        return message;
    }

    @Override
    public String toString() {
        return succeeded() ? "ProbeReport{" + backend + ": " + info + "}" : "ProbeReport{" + result + " via " + backend + ": " + message + "}";
    }
}
