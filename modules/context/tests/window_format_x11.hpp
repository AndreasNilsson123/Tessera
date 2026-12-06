// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The window-format handoff on X11 (ABI 0.16.0): tesseraChooseWindowFormat names the visual a host must give
// its own window; the window is then built by hand through libX11 (an "unrelated library": nothing of Tessera
// is used to make it) and attached under the strict default, which adopts the window's visual and never
// changes it. Shared by test_glx (GLX) and test_eglwindow (EGL). Needs CHECK/EXPECT/g_failures from the
// including file. Linux (LP64) only.
#pragma once

#include <dlfcn.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace x11handoff {

// The Xlib structs this needs, by their LP64 layout (so no X11 development headers are required).
struct RawVisualInfo {
    void* visual;
    unsigned long visualid;
    int screen;
    int depth;
    int cls;
    unsigned long redMask, greenMask, blueMask;
    int colormapSize;
    int bitsPerRgb;
};
struct RawSetWindowAttributes {
    unsigned long backgroundPixmap, backgroundPixel, borderPixmap, borderPixel;
    int bitGravity, winGravity, backingStore;
    unsigned long backingPlanes, backingPixel;
    int saveUnder;
    long eventMask, doNotPropagateMask;
    int overrideRedirect;
    unsigned long colormap, cursor;
};

// Returns 0 when it ran (or 77 when there is no X server / libX11).
inline int run(const TesseraContextConfig& wanted, const char* backend) {
    void* x11 = dlopen("libX11.so.6", RTLD_NOW);
    if (!x11 || !std::getenv("DISPLAY"))
        return 77;
    using OpenFn = void* (*)(const char*);
    using RootFn = unsigned long (*)(void*);
    using VisualsFn = RawVisualInfo* (*)(void*, long, RawVisualInfo*, int*);
    using ColormapFn = unsigned long (*)(void*, unsigned long, void*, int);
    using CreateFn = unsigned long (*)(void*, unsigned long, int, int, unsigned, unsigned, unsigned, int,
                                       unsigned, void*, unsigned long, RawSetWindowAttributes*);
    using DestroyFn = int (*)(void*, unsigned long);
    using FreeFn = int (*)(void*);
    using SyncFn = int (*)(void*, int);
    using CloseFn = int (*)(void*);
    using FreeCmapFn = int (*)(void*, unsigned long);
    auto open = reinterpret_cast<OpenFn>(dlsym(x11, "XOpenDisplay"));
    auto root = reinterpret_cast<RootFn>(dlsym(x11, "XDefaultRootWindow"));
    auto visuals = reinterpret_cast<VisualsFn>(dlsym(x11, "XGetVisualInfo"));
    auto colormap = reinterpret_cast<ColormapFn>(dlsym(x11, "XCreateColormap"));
    auto create = reinterpret_cast<CreateFn>(dlsym(x11, "XCreateWindow"));
    auto destroy = reinterpret_cast<DestroyFn>(dlsym(x11, "XDestroyWindow"));
    auto freeMem = reinterpret_cast<FreeFn>(dlsym(x11, "XFree"));
    auto sync = reinterpret_cast<SyncFn>(dlsym(x11, "XSync"));
    auto close = reinterpret_cast<CloseFn>(dlsym(x11, "XCloseDisplay"));
    auto freeCmap = reinterpret_cast<FreeCmapFn>(dlsym(x11, "XFreeColormap"));
    if (!open || !root || !visuals || !colormap || !create || !destroy || !freeMem || !sync || !close ||
        !freeCmap)
        return 77;
    void* dpy = open(nullptr);
    if (!dpy)
        return 77;

    TesseraContextConfig cfg = wanted;
    cfg.fallback = TESSERA_FALLBACK_STRICT; // attach strictly: the window's own format must meet the request
    TesseraWindowFormat w = tesseraDefaultWindowFormat();
    const TesseraResult chosen = tesseraChooseWindowFormat(&cfg, TESSERA_WINDOW_X11, &w);
    if (chosen == TESSERA_ERROR_UNSUPPORTED) {
        std::printf("  window format: not handed out here: %s\n", tesseraGetLastErrorMessage());
        close(dpy);
        return 77;
    }
    EXPECT(chosen, TESSERA_SUCCESS);
    if (chosen != TESSERA_SUCCESS) {
        close(dpy);
        return 0;
    }
    std::printf("  window format via %s: visual 0x%llx depth %d, config %llu, relaxed 0x%x\n", w.backend,
                static_cast<unsigned long long>(w.nativeId), w.depth,
                static_cast<unsigned long long>(w.configId), w.relaxed);
    CHECK(std::strcmp(w.backend, backend) == 0);
    CHECK(w.kind == TESSERA_WINDOW_X11 && w.nativeId != 0 && w.relaxed == 0);

    // The host's own window, made with exactly that visual.
    RawVisualInfo tmpl = {};
    tmpl.visualid = static_cast<unsigned long>(w.nativeId);
    int count = 0;
    RawVisualInfo* vi = visuals(dpy, 0x1 /* VisualIDMask */, &tmpl, &count);
    CHECK(vi != nullptr && count == 1);
    if (!vi) {
        close(dpy);
        return 0;
    }
    if (w.depth != 0)
        CHECK(vi->depth == w.depth);
    const unsigned long cmap = colormap(dpy, root(dpy), vi->visual, 0 /* AllocNone */);
    RawSetWindowAttributes attrs = {};
    attrs.colormap = cmap;
    attrs.overrideRedirect = 1;
    const unsigned long win = create(
        dpy, root(dpy), 0, 0, 64, 64, 0, vi->depth, 1 /* InputOutput */, vi->visual,
        0x0008 /* CWBorderPixel */ | 0x0200 /* CWOverrideRedirect */ | 0x2000 /* CWColormap */, &attrs);
    freeMem(vi);
    sync(dpy, 0);

    TesseraNativeWindow nw = tesseraDefaultNativeWindow();
    nw.kind = TESSERA_WINDOW_X11;
    nw.window = win;
    TesseraContext ctx = 0;
    EXPECT(tesseraCreateContextForNativeWindow(&cfg, &nw, 0, &ctx), TESSERA_SUCCESS);
    if (ctx) {
        TesseraContextInfo info = tesseraDefaultContextInfo();
        EXPECT(tesseraGetContextInfo(ctx, &info), TESSERA_SUCCESS);
        CHECK(info.surface == TESSERA_SURFACE_WINDOW);
        CHECK(info.relaxed == 0);
        CHECK(info.configId == w.configId);
        EXPECT(tesseraMakeCurrent(ctx), TESSERA_SUCCESS);
        EXPECT(tesseraSwapBuffers(ctx), TESSERA_SUCCESS);
        EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
        EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    }
    sync(dpy, 0); // the window must still be alive and error-free
    destroy(dpy, win);
    freeCmap(dpy, cmap);

    // Another entry of the ranking, if there is one: a different visual or the same one, never a failure.
    int32_t n = 0;
    EXPECT(tesseraEnumerateConfigs(&cfg, nullptr, 0, &n), TESSERA_SUCCESS);
    if (n > 1) {
        TesseraContextConfig second = cfg;
        second.configIndex = 2;
        TesseraWindowFormat w2 = tesseraDefaultWindowFormat();
        const TesseraResult r2 = tesseraChooseWindowFormat(&second, TESSERA_WINDOW_X11, &w2);
        CHECK(r2 == TESSERA_SUCCESS || r2 == TESSERA_ERROR_NO_MATCHING_CONFIG);
        if (r2 == TESSERA_SUCCESS)
            CHECK(w2.configId != w.configId);
    }
    // Other kinds of window are not served from here.
    TesseraWindowFormat other = tesseraDefaultWindowFormat();
    CHECK(tesseraChooseWindowFormat(&cfg, TESSERA_WINDOW_WIN32, &other) == TESSERA_ERROR_UNSUPPORTED);
    close(dpy);
    return 0;
}

} // namespace x11handoff
