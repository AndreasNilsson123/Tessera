// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
package io.github.andreasnilsson123.tessera;

/** Whether a GPU or the CPU renders (ABI 0.16.0): {@link ContextInfo#acceleration()}. */
public enum Acceleration {
    /** Not known. */
    UNKNOWN,
    /** The CPU renders: GDI Generic, llvmpipe, WARP, SwiftShader, Apple's software renderer. */
    SOFTWARE,
    /** A GPU renders (anything not recognised as a CPU renderer). */
    HARDWARE;

    static Acceleration of(int nativeValue) {
        return nativeValue == 1 ? SOFTWARE : nativeValue == 2 ? HARDWARE : UNKNOWN;
    }
}
