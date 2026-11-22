// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
package io.github.andreasnilsson123.tessera;

/**
 * A framebuffer format the driver offers for a request, from {@link Tessera#enumerateConfigs(ContextConfig)} (ABI 0.16.0).
 * {@link #index()} is what {@link ContextConfig.Builder#configIndex(int)} takes.
 */
public final class ConfigInfo {
    /** The driver says the format is slow. */
    public static final int CAVEAT_SLOW = 1;
    /** The format does not pass the conformance tests. */
    public static final int CAVEAT_NON_CONFORMANT = 2;
    /** A software format (WGL generic, no acceleration). */
    public static final int CAVEAT_SOFTWARE = 4;

    private final int index;
    private final long nativeId;
    private final int red;
    private final int green;
    private final int blue;
    private final int alpha;
    private final int depth;
    private final int stencil;
    private final int samples;
    private final int flags;
    private final int caveats;
    private final Acceleration acceleration;
    private final int relaxed;
    private final String backend;

    ConfigInfo(int[] v, int at, long nativeId, String backend) {
        index = v[at];
        red = v[at + 1];
        green = v[at + 2];
        blue = v[at + 3];
        alpha = v[at + 4];
        depth = v[at + 5];
        stencil = v[at + 6];
        samples = v[at + 7];
        flags = v[at + 8];
        caveats = v[at + 9];
        acceleration = Acceleration.of(v[at + 10]);
        relaxed = v[at + 11];
        this.nativeId = nativeId;
        this.backend = backend == null ? "" : backend;
    }

    /** 1-based position in the ranking (1 = the format a create takes). */
    public int index() {
        return index;
    }

    /** The backend's own number: WGL pixel format index, GLX FBConfig id, EGL config id; 0 where there is none (CGL). */
    public long nativeId() {
        return nativeId;
    }

    public int redBits() {
        return red;
    }

    public int greenBits() {
        return green;
    }

    public int blueBits() {
        return blue;
    }

    public int alphaBits() {
        return alpha;
    }

    public int depthBits() {
        return depth;
    }

    public int stencilBits() {
        return stencil;
    }

    public int samples() {
        return samples;
    }

    /** What the format has, as {@link ContextConfig.Flags} bits: SRGB, FLOAT_COLOR, DOUBLE_BUFFER, STEREO. */
    public int flags() {
        return flags;
    }

    /** {@code CAVEAT_*} bits. */
    public int caveats() {
        return caveats;
    }

    /** As far as the format alone says. */
    public Acceleration acceleration() {
        return acceleration;
    }

    /** {@link Relaxed} bits: what the request would NOT have with this format (0 = all of it). */
    public int relaxed() {
        return relaxed;
    }

    /** The backend that offers it ({@code "wgl"}, {@code "glx"}, {@code "egl"}, {@code "cgl"}, {@code "software"}). */
    public String backend() {
        return backend;
    }

    @Override
    public String toString() {
        return "ConfigInfo{#" + index + " " + backend + " id " + nativeId + " rgba " + red + green + blue + alpha + " d" + depth + " s"
                + stencil + " x" + samples + (relaxed != 0 ? " gives up " + Relaxed.describe(relaxed) : "") + "}";
    }
}
