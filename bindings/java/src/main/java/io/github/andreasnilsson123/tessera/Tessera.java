// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
package io.github.andreasnilsson123.tessera;

import io.github.andreasnilsson123.tessera.internal.NativeApi;
import io.github.andreasnilsson123.tessera.internal.Natives;

import java.lang.reflect.Method;
import java.util.Objects;

/**
 * Entry point: native library lifecycle, logging and function lookup. Most programs only need {@link Context}.
 *
 * <p><b>Lifecycle.</b> Creating a {@link Context} initialises the native library on first use and releases it again when the
 * JVM shuts down. {@link #init()} / {@link #terminate()} are optional extra reference counts for code that wants
 * deterministic teardown; they are safe to mix with the implicit one.
 *
 * <p><b>Threads.</b> An OpenGL context can be current on one operating-system thread at a time. Use platform threads for
 * rendering: a virtual thread may be moved between OS threads between two calls, which is why making a context current
 * from one is refused.
 */
public final class Tessera {

    private static final Object LOCK = new Object();
    private static boolean implicitRef;
    private static boolean shutDown;
    private static Logger logger;
    private static ContextLostListener lostListener;

    private Tessera() {
    }

    /** "jni" or "ffm": which binding is in use. Loads the native library if that has not happened yet. */
    public static String binding() {
        return Natives.get().name();
    }

    /** Native library version {@code {major, minor, patch}}. */
    public static int[] nativeVersion() {
        final int[] v = new int[3];
        Natives.get().version(v);
        return v;
    }

    /** Adds a native reference count; every call must be paired with {@link #terminate()}. */
    public static void init() {
        final NativeApi api = api();
        check(api, api.init());
    }

    /** Releases a reference taken by {@link #init()}. When the last reference (including the implicit one) goes, all remaining contexts are destroyed. */
    public static void terminate() {
        final NativeApi api = api();
        check(api, api.terminate());
    }

    /**
     * Receives native log messages (backend choices, relaxed configurations, dropped requests, driver debug messages of debug
     * contexts). {@code null} stops logging. The logger can be called on any thread.
     */
    public static void setLogger(Logger newLogger) {
        final NativeApi api = Natives.get();
        synchronized (LOCK) {
            logger = newLogger;
        }
        api.setLogSink(newLogger == null ? null : (level, message) -> {
            final Logger l;
            synchronized (LOCK) {
                l = logger;
            }
            if (l != null) {
                l.log(Logger.Level.of(level), message);
            }
        });
    }

    /**
     * Registers a listener that is told when any context is found lost, so code that owns many contexts does not need a polling
     * loop around every call site. Polling stays yours to do (Tessera starts no threads): the listener runs, once per context, at
     * the moment some call ({@link Context#resetStatus()}, or a make-current / swap-buffers the driver reports as lost) learns of
     * the loss. {@code null} removes it. See {@link ContextLostListener} for the rules. Only a context that is still reachable
     * from your code is reported (the binding holds contexts weakly).
     */
    public static void setContextLostListener(ContextLostListener listener) {
        final NativeApi api = apiInitialized();
        synchronized (LOCK) {
            lostListener = listener;
        }
        api.setLostSink(listener == null ? null : (handle, status) -> {
            final ContextLostListener l;
            synchronized (LOCK) {
                l = lostListener;
            }
            final Context context = Context.lookup(handle);
            if (l != null && context != null) {
                l.contextLost(context, ResetStatus.of(status));
            }
        });
    }

    /**
     * Creates {@code count} contexts for {@code config} now and keeps them ready: a later {@link Context#create} with an
     * identical request (and no share parent) takes one instead of paying the driver's creation cost (tens of milliseconds
     * each). Only never-used contexts are pooled, so what you get is indistinguishable from a fresh one. At most 64 are pooled in
     * total. Blocks until all exist: call it from a background thread. The pool is emptied when the library terminates.
     */
    public static void prewarm(ContextConfig config, int count) {
        Objects.requireNonNull(config, "config");
        if (config.shareWith() != null) {
            throw new IllegalArgumentException("pre-warmed contexts cannot share with a specific context");
        }
        final NativeApi api = apiInitialized();
        check(api, api.prewarm(config.toNative(), count));
    }

    /** Contexts currently waiting in the pre-warm pool (all configurations). */
    public static int pooledContextCount() {
        return apiInitialized().pooledCount();
    }

    /**
     * Brings the number of waiting pre-warmed contexts for exactly this request up to {@code target}. Tessera starts no threads of
     * its own: run this on a thread of yours, for example after {@link Context#create} took a pooled context. Only the missing
     * ones are created (never destroys anything); the total over all requests stays capped at 64.
     *
     * @return how many contexts were created
     */
    public static int topUpPool(ContextConfig config, int target) {
        Objects.requireNonNull(config, "config");
        if (config.shareWith() != null) {
            throw new IllegalArgumentException("pre-warmed contexts cannot share with a specific context");
        }
        final NativeApi api = apiInitialized();
        final int[] created = new int[1];
        final int code = api.poolTopUp(config.toNative(), target, created);
        if (code != 0 && created[0] == 0) {
            check(api, code);
        }
        return created[0]; // a failure part-way keeps what was created; the caller sees the count
    }

    /** Contexts waiting in the pool for exactly this request. */
    public static int pooledContextCount(ContextConfig config) {
        Objects.requireNonNull(config, "config");
        final NativeApi api = apiInitialized();
        final int[] count = new int[1];
        check(api, api.pooledCountFor(config.toNative(), count));
        return count[0];
    }

    /** Destroys every waiting pre-warmed context (all requests) and returns how many there were. */
    public static int clearPool() {
        return apiInitialized().poolClear();
    }

    /**
     * Asks "would this request work here, and what would I get?" without keeping anything: a context is really created,
     * inspected and destroyed. A request that cannot be met does not throw; look at {@link ProbeReport#result()}. (An invalid
     * configuration, such as reset notification without robust access, throws {@link TesseraException} with {@link Result#INVALID_ARGUMENT}.) The caller's
     * own current context is undisturbed. Costs one context creation, so cache the answer.
     */
    public static ProbeReport probe(ContextConfig config) {
        Objects.requireNonNull(config, "config");
        if (config.shareWith() != null) {
            throw new IllegalArgumentException("a probe cannot share objects with a context");
        }
        final NativeApi api = apiInitialized();
        final int[] ints = new int[18];
        final String[] strings = new String[6];
        final int code = api.probe(config.toNative(), ints, strings);
        final java.util.List<Attempt> trace = readAttempts(api); // the probe's own, on this thread
        if (strings[3] == null) {
            check(api, code); // rejected before the probe ran
            throw new IllegalStateException("probe returned without a report");
        }
        final Result result = Result.of(code);
        final ContextInfo info = result == Result.SUCCESS ? new ContextInfo(ints, new String[] {strings[0], strings[1], strings[2], strings[5]}) : null;
        return new ProbeReport(result, info, strings[3], strings[4], trace);
    }

    /**
     * The framebuffer formats the first backend that can serve {@code config} offers for it, best first, with what each would give up
     * ({@link ConfigInfo#relaxed()}); no context is created for you (ABI 0.16.0). A strict request lists only the formats that meet it
     * completely; a best-effort one also lists those that meet the part it may give up. {@link ContextConfig.Builder#configIndex(int)}
     * takes a position of this list.
     */
    public static java.util.List<ConfigInfo> enumerateConfigs(ContextConfig config) {
        Objects.requireNonNull(config, "config");
        final NativeApi api = apiInitialized();
        final int[] count = new int[1];
        check(api, api.enumerateConfigs(config.toNative(), 0, null, null, new String[1], count));
        final int capacity = count[0];
        final int[] ints = new int[Math.max(capacity, 1) * 12];
        final long[] ids = new long[Math.max(capacity, 1)];
        final String[] backend = new String[1];
        check(api, api.enumerateConfigs(config.toNative(), capacity, ints, ids, backend, count));
        final java.util.List<ConfigInfo> out = new java.util.ArrayList<>();
        for (int i = 0; i < Math.min(capacity, count[0]); i++) {
            out.add(new ConfigInfo(ints, i * 12, ids[i], backend[0]));
        }
        return java.util.Collections.unmodifiableList(out);
    }

    /**
     * The window format a host must give its own window ({@link WindowFormat#WIN32} or {@link WindowFormat#X11}) so that Tessera can
     * attach to it strictly, without touching the window's format (ABI 0.16.0). {@link Result#UNSUPPORTED} for other kinds or where the
     * backend has none to hand out.
     */
    public static WindowFormat chooseWindowFormat(ContextConfig config, int windowKind) {
        Objects.requireNonNull(config, "config");
        final NativeApi api = apiInitialized();
        final int[] ints = new int[2];
        final long[] ids = new long[2];
        final String[] backend = new String[1];
        check(api, api.chooseWindowFormat(config.toNative(), windowKind, ints, ids, backend));
        return new WindowFormat(windowKind, ints, ids, backend[0]);
    }

    /**
     * What the calling thread's last create, probe, attach, {@link #enumerateConfigs} or {@link #chooseWindowFormat} tried, in order (ABI
     * 0.16.0; at most 64 steps). Read it right after a failure on the same thread.
     */
    public static java.util.List<Attempt> attempts() {
        return readAttempts(apiInitialized());
    }

    private static java.util.List<Attempt> readAttempts(NativeApi api) {
        final int[] count = new int[1];
        if (api.attempts(0, null, null, null, count) != 0 || count[0] <= 0) {
            return java.util.Collections.emptyList();
        }
        final int capacity = count[0];
        final int[] ints = new int[capacity * 5];
        final long[] ids = new long[capacity];
        final String[] texts = new String[capacity * 2];
        if (api.attempts(capacity, ints, ids, texts, count) != 0) {
            return java.util.Collections.emptyList();
        }
        final java.util.List<Attempt> out = new java.util.ArrayList<>();
        for (int i = 0; i < Math.min(capacity, count[0]); i++) {
            out.add(new Attempt(ints, i * 5, ids[i], texts[2 * i], texts[2 * i + 1]));
        }
        return java.util.Collections.unmodifiableList(out);
    }

    /**
     * Would a context made from {@code config} be able to share objects with {@code parent}, and if not why? Answers before any create
     * and touches no driver; a "yes" is the library's best knowledge, the driver has the last word (ABI 0.15.0).
     */
    public static ShareVerdict canShare(ContextConfig config, Context parent) {
        Objects.requireNonNull(config, "config");
        Objects.requireNonNull(parent, "parent");
        final NativeApi api = apiInitialized();
        final int[] out = new int[1];
        check(api, api.canShare(config.toNative(), parent.handle(), out));
        return ShareVerdict.of(out[0]);
    }

    /**
     * The GPUs the backends of this build can use, backend by backend in the order they are tried (ABI 0.14.0). An id goes to
     * {@link ContextConfig.Builder#adapter(String)}. GLX cannot list; an empty list is not an error.
     */
    public static java.util.List<AdapterInfo> enumerateAdapters() {
        final NativeApi api = apiInitialized();
        final int count = api.adapterCount();
        if (count < 0) {
            check(api, count);
        }
        final java.util.List<AdapterInfo> out = new java.util.ArrayList<>(count);
        for (int i = 0; i < count; i++) {
            final int[] ints = new int[5];
            final String[] strings = new String[3];
            final int code = api.adapter(i, ints, strings);
            if (code == Result.INVALID_ARGUMENT.code()) {
                break; // the inventory shrank while it was being read
            }
            check(api, code);
            out.add(new AdapterInfo(ints, strings));
        }
        return java.util.Collections.unmodifiableList(out);
    }

    /**
     * Address of an OpenGL function for loaders such as LWJGL, or 0. Extension and post-1.1 functions only resolve while a
     * context is current on the calling thread (any context: another library's works too). On some platforms a made-up {@code gl...} name can still return a harmless
     * stub, so learn what is supported from the extension strings, not from this being non-zero.
     */
    public static long procAddress(String name) {
        // Initialises the library if nothing has yet: a loader may ask for functions of a context that another library (GLFW,
        // AWT) made current, before Tessera has created one of its own.
        return apiInitialized().procAddress(name);
    }

    // ------------------------------------------------------------------ internal

    /** The binding, after making sure the native library is initialised for implicit use. */
    static NativeApi apiInitialized() {
        final NativeApi api = api();
        synchronized (LOCK) {
            if (!implicitRef) {
                final int r = api.init();
                if (r != 0) {
                    throw exceptionFor(api, r);
                }
                implicitRef = true;
                Runtime.getRuntime().addShutdownHook(new Thread(Tessera::shutdown, "tessera-shutdown"));
            }
        }
        return api;
    }

    static NativeApi api() {
        synchronized (LOCK) {
            if (shutDown) {
                throw new IllegalStateException("Tessera has been shut down (the JVM is exiting)");
            }
        }
        return Natives.get();
    }

    private static void shutdown() {
        final NativeApi api;
        synchronized (LOCK) {
            if (shutDown) {
                return;
            }
            shutDown = true;
            api = Natives.get();
        }
        // First stop native callbacks into this JVM, then let the library tear its contexts down.
        api.setLogSink(null);
        api.setLostSink(null);
        synchronized (LOCK) {
            if (implicitRef) {
                implicitRef = false;
                api.terminate();
            }
        }
    }

    static void check(NativeApi api, int code) {
        if (code != 0) {
            throw exceptionFor(api, code);
        }
    }

    private static RuntimeException exceptionFor(NativeApi api, int code) {
        final Result result = Result.of(code);
        final String message = api.lastError();
        switch (result) {
            case WRONG_THREAD:
            case INVALID_HANDLE:
            case NOT_INITIALIZED:
                return new IllegalStateException(result + ": " + message);
            case CONTEXT_LOST:
                return new ContextLostException(message);
            default:
                return new TesseraException(result, message);
        }
    }

    private static final Method IS_VIRTUAL = findIsVirtual();

    private static Method findIsVirtual() {
        try {
            return Thread.class.getMethod("isVirtual"); // Java 21+
        } catch (NoSuchMethodException e) {
            return null;
        }
    }

    /** Refuses virtual threads for operations whose meaning depends on the OS thread. */
    static void requirePlatformThread(String what) {
        if (IS_VIRTUAL != null) {
            try {
                if ((Boolean) IS_VIRTUAL.invoke(Thread.currentThread())) {
                    throw new IllegalStateException(what + " must run on a platform thread: a virtual thread can move between OS threads, "
                            + "and an OpenGL context belongs to exactly one");
                }
            } catch (ReflectiveOperationException e) {
                // cannot tell: allow
            }
        }
    }
}
