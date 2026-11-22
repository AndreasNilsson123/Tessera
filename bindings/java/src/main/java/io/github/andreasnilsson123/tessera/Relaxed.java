// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
package io.github.andreasnilsson123.tessera;

/**
 * What a request gave up (ABI 0.16.0): the bits of {@link ContextInfo#relaxed()} and {@link ConfigInfo#relaxed()}, and the
 * categories {@link ContextConfig.Builder#relaxFirst(int...)} takes. A strict request never gives anything up.
 */
public final class Relaxed {
    public static final int SAMPLES = 0x01;
    public static final int SRGB = 0x02;
    public static final int DEPTH = 0x04;
    public static final int STENCIL = 0x08;
    public static final int ALPHA = 0x10;
    public static final int COLOR = 0x20;
    /** An older OpenGL version than asked for (never happens for the minimum). */
    public static final int VERSION = 0x40;
    /** A context flag was dropped (robustness, no-error, debug, priority, ...). */
    public static final int FLAGS = 0x80;

    private Relaxed() {
    }

    /** The bits as words, e.g. {@code "samples,depth"}; empty for 0. */
    public static String describe(int bits) {
        final String[] names = {"samples", "srgb", "depth", "stencil", "alpha", "color", "version", "flags"};
        final StringBuilder sb = new StringBuilder();
        for (int i = 0; i < names.length; i++) {
            if ((bits & (1 << i)) != 0) {
                sb.append(sb.length() == 0 ? "" : ",").append(names[i]);
            }
        }
        return sb.toString();
    }
}
