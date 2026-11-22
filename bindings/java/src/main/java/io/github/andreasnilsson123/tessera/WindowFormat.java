// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
package io.github.andreasnilsson123.tessera;

/**
 * The window format a host must give its own window so that Tessera can attach to it without touching the window's format
 * (ABI 0.16.0): from {@link Tessera#chooseWindowFormat(ContextConfig, int)}.
 */
public final class WindowFormat {
    /** A Win32 window: {@link #nativeId()} is the pixel format index for {@code SetPixelFormat}. */
    public static final int WIN32 = 1;
    /** An X11 window: {@link #nativeId()} is the {@code VisualID} and {@link #depth()} its depth. */
    public static final int X11 = 2;

    private final int kind;
    private final long nativeId;
    private final int depth;
    private final int relaxed;
    private final long configId;
    private final String backend;

    WindowFormat(int kind, int[] ints2, long[] ids2, String backend) {
        this.kind = kind;
        depth = ints2[0];
        relaxed = ints2[1];
        nativeId = ids2[0];
        configId = ids2[1];
        this.backend = backend == null ? "" : backend;
    }

    public int kind() {
        return kind;
    }

    public long nativeId() {
        return nativeId;
    }

    /** X11: the visual's depth; 0 otherwise. */
    public int depth() {
        return depth;
    }

    /** {@link Relaxed} bits: what this format gives up against the request. */
    public int relaxed() {
        return relaxed;
    }

    /** The id {@link ContextInfo#configId()} reports for a context made with this format. */
    public long configId() {
        return configId;
    }

    public String backend() {
        return backend;
    }

    @Override
    public String toString() {
        return "WindowFormat{" + backend + " native id " + nativeId + (depth != 0 ? ", depth " + depth : "") + ", config " + configId + "}";
    }
}
