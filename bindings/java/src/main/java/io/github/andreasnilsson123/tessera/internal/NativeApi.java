// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
package io.github.andreasnilsson123.tessera.internal;

/**
 * The C API as the Java layer sees it, implemented twice: {@link JniNativeApi} (Java 11+) and, from Java 22,
 * {@code FfmNativeApi} (java.lang.foreign). Everything returns the native {@code TesseraResult} code; out-parameters are
 * arrays. Not public API: use {@code io.github.andreasnilsson123.tessera.Tessera} and {@code io.github.andreasnilsson123.tessera.Context}.
 */
public interface NativeApi {

    /** Receives native log messages: level 1 = error ... 4 = debug. */
    interface LogSink {
        void log(int level, String message);
    }

    /** Receives context-lost events: the native handle and a reset status (1 guilty, 2 innocent, 3 unknown). */
    interface LostSink {
        void lost(long handle, int status);
    }

    /** "jni" or "ffm". */
    String name();

    int init();

    int terminate();

    int abiVersion();

    /** major, minor, patch. */
    void version(int[] out3);

    /** cfg layout: see {@code ContextConfig#toNative()}. */
    int createContext(int[] cfg, long shareWith, long[] outHandle);

    int destroyContext(long handle);

    /** ints: api, major, minor, profile, flags, surface, samples, r, g, b, a, depth, stencil, priority, adapterClass; strings: vendor, renderer, version, adapter. */
    int contextInfo(long handle, int[] ints, String[] strings);

    /** The number of adapters the backends can list (negative = an error code). */
    int adapterCount();

    /** One adapter. ints: flags, vendorId, deviceId, luid low 32 bits, luid high 32 bits; strings: backend, id, name. */
    int adapter(int index, int[] ints5, String[] strings3);

    int makeCurrent(long handle);

    long currentContext();

    long procAddress(String name);

    int swapBuffers(long handle);

    int setSwapInterval(long handle, int interval);

    int resetStatus(long handle, int[] out1);

    /** caps, requested, applied, maxInterval (INT32_MIN = unknown). The context must be current on the calling thread. */
    int swapControl(long handle, int[] out4);

    int recreate(long handle, long[] outHandle, int[] outFlags);

    /** Recreate with a policy (0 same adapter, 1 any hardware, 2 allow software); outFlags[0] = SHARE_PRESERVED 1, ADAPTER_CHANGED 2, SOFTWARE 4. */
    int recreateWithPolicy(long handle, int policy, long[] outHandle, int[] outFlags);

    /** out1[0] = the loss cause (0 none, 1 GPU reset, 2 device, 3 window gone). */
    int lossCause(long handle, int[] out1);

    /** out1[0] = the reason (0 = yes). {@code cfg} as for createContext. */
    int canShare(int[] cfg, long parent, int[] out1);

    /** ids[0] = group id; counts: members, alive. */
    int shareGroup(long handle, long[] ids1, int[] counts2);

    /** {@code out2[0]} = 1 if the context is known to be lost, {@code out2[1]} = the reset status. */
    int isContextLost(long handle, int[] out2);

    /** {@code null} stops forwarding. May be called on any thread, once per lost context. */
    void setLostSink(LostSink sink);

    /** kind (1 WGL, 2 GLX, 3 EGL, 4 CGL), then up to six handles (see tessera.h for the meaning per kind). */
    int nativeHandles(long handle, int[] kindOut1, long[] handlesOut6);

    int prewarm(int[] cfg, int count);

    int pooledCount();

    /** Brings the pool for exactly this request up to {@code target}; {@code created1[0]} = how many were created. */
    int poolTopUp(int[] cfg, int target, int[] created1);

    int pooledCountFor(int[] cfg, int[] count1);

    /** Returns how many contexts were destroyed. */
    int poolClear();

    /** Like {@link #createContext} for a caller's window; {@code flags} bit 0 = allow setting the pixel format. */
    int createContextForWindow(int[] cfg, long shareWith, long window, int flags, long[] outHandle);

    /** For any kind of window (1 Win32, 2 X11, 3 Wayland, 4 Cocoa); {@code flags} bit 0 = allow setting the pixel format. */
    int createContextForNativeWindow(int[] cfg, long shareWith, int kind, long window, long display, int width, int height, int flags,
                                     long[] outHandle);

    /** The window changed size; the context must be current on the calling thread. */
    int resizeWindow(long handle, int width, int height);

    /**
     * Returns the probe's result code. infoInts as in {@link #contextInfo}; strings: vendor, renderer, version, backend, message.
     * The report is filled whether or not the request could be met; if the arguments themselves were rejected the strings stay null.
     */
    int probe(int[] cfg, int[] infoInts, String[] strings5);

    /**
     * The framebuffer formats for a request (ABI 0.16.0). {@code count1[0]} is always the total; with {@code capacity} 0 (ints and ids
     * null) it only counts. Per format 12 ints: index, red, green, blue, alpha, depth, stencil, samples, flags, caveats, accelerated,
     * relaxed; {@code ids[i]} is the native id; {@code backend1[0]} the backend.
     */
    int enumerateConfigs(int[] cfg, int capacity, int[] ints, long[] ids, String[] backend1, int[] count1);

    /** ints2: depth, relaxed; ids2: native id, config id; backend1[0]: the backend. {@code kind}: 1 Win32, 2 X11. */
    int chooseWindowFormat(int[] cfg, int kind, int[] ints2, long[] ids2, String[] backend1);

    /**
     * The calling thread's attempt trace. {@code count1[0]} is the number of steps; per step 5 ints (kind, result, relaxed, version
     * major, minor), {@code ids[i]} = the config id and two texts (backend, detail).
     */
    int attempts(int capacity, int[] ints, long[] ids, String[] texts, int[] count1);

    /** Message for the last failure on the calling thread. Only meaningful right after a failing call, on the same thread. */
    String lastError();

    String resultString(int code);

    /** {@code null} stops forwarding. */
    void setLogSink(LogSink sink);
}
