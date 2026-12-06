// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

#include <tessera/tessera.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <vector>

#include "backend.hpp"
#include "handle_table.hpp"

namespace tessera::context {

/*
 * Process-wide state, created on first use and intentionally never destroyed (so unloading the library
 * or process exit cannot run destructors against half-torn-down drivers). init()/terminate() are
 * reference counted; real teardown happens when the last reference is released.
 */
class Runtime {
  public:
    static Runtime& instance();

    TesseraResult init();
    TesseraResult terminate();

    /* Backends are consulted in registration order. Builtin platform backends are registered by init();
     * all backends are dropped when the last reference is released. */
    void registerBackend(std::shared_ptr<Backend> backend);
    /* The CPU backend used by the ALLOW_SOFTWARE recreate policy; set by registerBuiltinBackends, and by
     * tests. */
    void setSoftwareBackendForTesting(std::shared_ptr<Backend> backend);

    TesseraResult createContext(const TesseraContextConfig& config, TesseraContext& out);
    TesseraResult destroyContext(TesseraContext handle);
    TesseraResult describeContext(TesseraContext handle, TesseraContextInfo& out);
    TesseraResult makeCurrent(TesseraContext handle);
    TesseraContext currentContext();
    TesseraResult swapBuffers(TesseraContext handle);
    TesseraResult setSwapInterval(TesseraContext handle, int32_t interval);
    TesseraResult getSwapControl(TesseraContext handle, TesseraSwapControl& out);
    TesseraResult enumerateAdapters(TesseraAdapterInfo* out, int32_t capacity, int32_t* outCount);
    TesseraResult lossCause(TesseraContext handle, int32_t& outCause);
    TesseraResult recreateContextWithPolicy(TesseraContext handle, uint32_t policy, TesseraContext& out,
                                            uint32_t& outFlags);
    TesseraResult canShare(const TesseraContextConfig& config, TesseraContext parent, int32_t& outReason);
    TesseraResult shareGroupInfo(TesseraContext handle, TesseraShareGroupInfo& out);
    void* getProcAddress(const char* name);
    TesseraResult getResetStatus(TesseraContext handle, int32_t& outStatus);
    TesseraResult isContextLost(TesseraContext handle, int32_t& outLost, int32_t& outStatus);
    void setContextLostCallback(TesseraContextLostCallback callback, void* userData);
    TesseraResult recreateContext(TesseraContext handle, TesseraContext& out, uint32_t& outFlags);
    TesseraResult getNativeHandles(TesseraContext handle, TesseraNativeHandles& out);
    TesseraResult createContextForWindow(const TesseraContextConfig& config, uint64_t nativeWindow,
                                         uint32_t flags, TesseraContext& out);
    TesseraResult createContextForNativeWindow(const TesseraContextConfig& config,
                                               const TesseraNativeWindow& window, uint32_t flags,
                                               TesseraContext& out);
    TesseraResult resizeWindow(TesseraContext handle, int32_t width, int32_t height);
    TesseraResult prewarm(const TesseraContextConfig& config, int32_t count);
    TesseraResult probe(const TesseraContextConfig& config, TesseraProbeReport& report);
    TesseraResult enumerateConfigs(const TesseraContextConfig& config, std::vector<TesseraConfigInfo>& out);
    TesseraResult chooseWindowFormat(const TesseraContextConfig& config, uint32_t kind,
                                     TesseraWindowFormat& out);
    std::size_t pooledContexts() const;
    std::size_t pooledContextsFor(const TesseraContextConfig& config) const;
    TesseraResult topUp(const TesseraContextConfig& config, int32_t target, int32_t& created);
    std::size_t clearPool();

    /* Called from a thread_local destructor on an exiting thread; see ThreadExitGuard. */
    void releaseAtThreadExit(TesseraContext handle, const std::shared_ptr<ThreadToken>& thread) noexcept;

    /* Test hook: init() will not register the platform backends (so tests can inject fakes). */
    static void disableBuiltinBackendsForTesting() noexcept;

    int refCount() const;
    std::size_t liveContexts() const {
        return contexts_.size();
    }
    /* Contexts destroyed while current on another thread, whose native teardown is still waiting for that
     * thread. */
    std::size_t pendingDestructions() const;

  private:
    Runtime() : contexts_(kContextTag, kMaxContexts) {}

    // A destroyed context may still be current on another thread. Its handle is dead for everyone, but the
    // object is kept here until the owning thread releases it (only that thread can), then dropped on that
    // thread.
    std::shared_ptr<ContextObject> lookupAny(TesseraContext handle);
    std::shared_ptr<ContextObject> takeZombie(TesseraContext handle);
    /* Lets go of a context this thread last made current, finishing a teardown that waited for that. */
    void release(TesseraContext handle, const std::shared_ptr<ThreadToken>& me);
    std::vector<std::shared_ptr<Backend>> backendsSnapshot() const; // backends_, copied under the lock

    /* The creation path shared by create / create-for-window / recreate: pick a backend that can serve the
     * request, then register. */
    using Attempt = std::function<TesseraResult(Backend&, const std::shared_ptr<ContextObject>& share,
                                                std::shared_ptr<ContextObject>& out)>;
    TesseraResult createWith(const TesseraContextConfig& config, bool usePool, const Attempt& attempt,
                             TesseraContext& out);
    TesseraResult createNative(const TesseraContextConfig& config,
                               const std::shared_ptr<ContextObject>& share, const Attempt& attempt,
                               std::shared_ptr<ContextObject>& created, bool softwareOnly = false);
    TesseraResult registerContext(const TesseraContextConfig& config,
                                  const std::shared_ptr<ContextObject>& share,
                                  const std::shared_ptr<ContextObject>& created, TesseraContext& out);
    std::shared_ptr<ContextObject> takeFromPool(const TesseraContextConfig& config);

    void joinGroup(uint64_t group, TesseraHandle handle);
    void leaveGroup(uint64_t group, TesseraHandle handle);
    std::vector<TesseraHandle> groupMembers(uint64_t group); // a copy, taken under groupsMutex_
    void markLost(TesseraContext handle, ContextObject& object, int32_t status, int32_t cause);
    /* Opportunistic polling (ADR 0018): asks a robust context, current on this thread, whether the driver
     * reset it. True = it was lost (and has been marked). */
    bool pollReset(TesseraContext handle, ContextObject& object);

    static constexpr uint8_t kContextTag = 0x43; // 'C'
    static constexpr uint32_t kMaxContexts = 1u << 20;

    mutable std::mutex lifecycle_;
    int refCount_ = 0;
    std::vector<std::shared_ptr<Backend>> backends_; // guarded by lifecycle_
    std::shared_ptr<Backend> softwareBackend_;       // the CPU backend, by name only; guarded by lifecycle_
    HandleTable<ContextObject> contexts_;

    std::mutex groupsMutex_; // never held while calling into contexts_ other than get()
    std::map<uint64_t, std::set<TesseraHandle>> groups_;
    uint64_t nextGroup_ = 1;

    struct PoolEntry {
        TesseraContextConfig request;
        std::shared_ptr<ContextObject> context;
    };
    std::mutex lostCallbackMutex_; // guards the two fields below; never held while the callback runs
    TesseraContextLostCallback lostCallback_ = nullptr;
    void* lostCallbackUserData_ = nullptr;
    mutable std::mutex poolMutex_;
    std::vector<PoolEntry> pool_; // contexts that have never been used, ready to hand out

    mutable std::mutex zombiesMutex_;
    std::map<TesseraHandle, std::shared_ptr<ContextObject>> zombies_;

    std::atomic<std::size_t> warnAt_{64}; // next live-context count at which to warn
};

/* Implemented in modules/context/src/platform/builtin.cpp: registers whichever backends this build contains.
 */
void registerBuiltinBackends(std::vector<std::shared_ptr<Backend>>& out,
                             std::shared_ptr<Backend>* software = nullptr);

} // namespace tessera::context
