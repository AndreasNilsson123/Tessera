// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
package io.github.andreasnilsson123.tessera;

/** What a context actually is, as reported by the driver (not what was requested). */
public final class ContextInfo {
    private final ContextConfig.Api api;
    private final int versionMajor;
    private final int versionMinor;
    private final ContextConfig.Profile profile;
    private final int flags;
    private final ContextConfig.Surface surface;
    private final int samples;
    private final int red;
    private final int green;
    private final int blue;
    private final int alpha;
    private final int depth;
    private final int stencil;
    private final ContextConfig.Priority priority;
    private final String vendor;
    private final String renderer;
    private final String version;

    private final int adapterClass;
    private final String adapter;
    private final int relaxed;
    private final Acceleration acceleration;
    private final long configId;

    ContextInfo(int[] v, String[] s) {
        adapterClass = v.length > 14 ? v[14] : 0;
        relaxed = v.length > 15 ? v[15] : 0;
        acceleration = Acceleration.of(v.length > 16 ? v[16] : 0);
        configId = v.length > 17 ? v[17] & 0xFFFFFFFFL : 0;
        adapter = s.length > 3 && s[3] != null ? s[3] : "";
        api = v[0] == 2 ? ContextConfig.Api.OPENGL_ES : ContextConfig.Api.OPENGL;
        versionMajor = v[1];
        versionMinor = v[2];
        profile = ContextConfig.Profile.of(v[3]);
        flags = v[4];
        surface = ContextConfig.Surface.of(v[5]);
        samples = v[6];
        red = v[7];
        green = v[8];
        blue = v[9];
        alpha = v[10];
        depth = v[11];
        stencil = v[12];
        priority = ContextConfig.Priority.of(v[13]);
        vendor = s[0];
        renderer = s[1];
        version = s[2];
    }

    public ContextConfig.Api api() {
        return api;
    }

    public int versionMajor() {
        return versionMajor;
    }

    public int versionMinor() {
        return versionMinor;
    }

    public ContextConfig.Profile profile() {
        return profile;
    }

    /** {@link ContextConfig.Flags} bits that are actually in effect. */
    public int flags() {
        return flags;
    }

    public boolean hasFlag(int flag) {
        return (flags & flag) == flag;
    }

    public ContextConfig.Surface surface() {
        return surface;
    }

    public int samples() {
        return samples;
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

    /**
     * {@link AdapterInfo#SOFTWARE} / {@link AdapterInfo#INTEGRATED} / {@link AdapterInfo#DISCRETE} bits of the GPU that served the
     * context; 0 = not known.
     */
    public int adapterClass() {
        return adapterClass;
    }

    /**
     * What the context does not have of what was asked, as {@link Relaxed} bits (0 = all of it). Computed from the request and what
     * the driver reports, so it also catches a driver that grants less than the format it advertised (ABI 0.16.0).
     */
    public int relaxed() {
        return relaxed;
    }

    /** Whether a GPU or the CPU renders (ABI 0.16.0). */
    public Acceleration acceleration() {
        return acceleration;
    }

    /** The backend's own id of the framebuffer format in use (WGL pixel format, GLX FBConfig id, EGL config id); 0 where there is none. */
    public long configId() {
        return configId;
    }

    /** The id of the GPU that served the context where the backend can tell (see {@link AdapterInfo#id()}), else "". */
    public String adapter() {
        return adapter;
    }

    /** The priority the driver says it granted ({@link ContextConfig.Priority#DEFAULT} where it cannot say). */
    public ContextConfig.Priority priority() {
        return priority;
    }

    /** {@code GL_VENDOR}. Non-ASCII characters are replaced by {@code ?}. */
    public String vendor() {
        return vendor;
    }

    public String renderer() {
        return renderer;
    }

    /** {@code GL_VERSION}. */
    public String version() {
        return version;
    }

    @Override
    public String toString() {
        return "ContextInfo{" + api + " " + versionMajor + "." + versionMinor + " " + profile + ", " + renderer + ", flags=0x"
                + Integer.toHexString(flags) + ", rgba=" + red + green + blue + alpha + ", depth=" + depth + ", stencil="
                + stencil + ", samples=" + samples + ", " + surface + "}";
    }
}
