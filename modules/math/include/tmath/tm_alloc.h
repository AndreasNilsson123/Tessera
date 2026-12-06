/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* Allocators over memory the caller owns. Included by tmath.h. None of them calls malloc, none is thread-safe
 * on its own (one thread at a time per allocator), and every failure is a NULL or 0, never a crash. */
#ifndef TM_ALLOC_H
#define TM_ALLOC_H

/** The interface the other engine modules accept. `align` is a power of two; alloc returns NULL when it
 * cannot satisfy the request; free may be a no-op (a linear allocator frees everything at once). `size` is
 * what was asked for at alloc time. */
typedef struct tmAllocator {
    void* (*alloc)(void* user, size_t size, size_t align);
    void (*free)(void* user, void* ptr, size_t size);
    void* user;
} tmAllocator;

#define TM_IS_POW2(x) ((x) != 0 && (((x) & ((x) - 1)) == 0))

/* ---- linear (bump) allocator, which with a mark and rewind is also a stack ---- */
typedef struct tmLinear {
    unsigned char* base;
    size_t capacity, offset;
} tmLinear;

TM_INLINE void tmLinearInit(tmLinear* a, void* memory, size_t size) {
    a->base = (unsigned char*)memory;
    a->capacity = memory ? size : 0;
    a->offset = 0;
}
/** NULL when `align` is not a power of two or the block does not fit. */
TM_INLINE void* tmLinearAlloc(tmLinear* a, size_t size, size_t align) {
    size_t pad, left;
    uintptr_t addr;
    if (!TM_IS_POW2(align) || !a->base)
        return NULL;
    addr = (uintptr_t)a->base + a->offset;
    pad = (size_t)(((uintptr_t)0 - addr) & (align - 1));
    if (pad > a->capacity - a->offset)
        return NULL;
    left = a->capacity - a->offset - pad;
    if (size > left)
        return NULL;
    a->offset += pad + size;
    return a->base + (a->offset - size);
}
TM_INLINE size_t tmLinearUsed(const tmLinear* a) {
    return a->offset;
}
TM_INLINE void tmLinearReset(tmLinear* a) {
    a->offset = 0;
}
/** A position to go back to; everything allocated after it is released by tmLinearRewind. */
TM_INLINE size_t tmLinearMark(const tmLinear* a) {
    return a->offset;
}
/** Returns 1, or 0 (nothing changed) when `mark` is beyond the current position (a mark taken after a later
 * rewind). */
TM_INLINE int tmLinearRewind(tmLinear* a, size_t mark) {
    if (mark > a->offset)
        return 0;
    a->offset = mark;
    return 1;
}
TM_INLINE void* tmLinearAllocator_alloc_(void* user, size_t size, size_t align) {
    return tmLinearAlloc((tmLinear*)user, size, align);
}
TM_INLINE void tmLinearAllocator_free_(void* user, void* ptr, size_t size) {
    (void)user;
    (void)ptr;
    (void)size;
}
TM_INLINE tmAllocator tmLinearAllocator(tmLinear* a) {
    tmAllocator r;
    r.alloc = tmLinearAllocator_alloc_;
    r.free = tmLinearAllocator_free_;
    r.user = a;
    return r;
}

/* ---- pool: fixed-size blocks with O(1) alloc and free ---- */
typedef struct tmPool {
    unsigned char* base;
    void* freeHead;
    size_t stride, blockSize, blockAlign, count, used;
} tmPool;

/**
 * Carves `memory` into blocks of `blockSize` bytes aligned to `blockAlign` (a power of two). Returns the
 * number of blocks, 0 when the arguments are unusable or not even one block fits (the pool is then empty and
 * every alloc fails).
 */
TM_INLINE size_t tmPoolInit(tmPool* p, void* memory, size_t size, size_t blockSize, size_t blockAlign) {
    uintptr_t start;
    size_t pad, stride, i;
    p->base = NULL;
    p->freeHead = NULL;
    p->stride = p->blockSize = p->blockAlign = p->count = p->used = 0;
    if (!memory || blockSize == 0 || !TM_IS_POW2(blockAlign))
        return 0;
    if (blockAlign < sizeof(void*))
        blockAlign = sizeof(void*); /* a free block holds the next pointer */
    stride = blockSize < sizeof(void*) ? sizeof(void*) : blockSize;
    if (stride > (size_t)-1 - (blockAlign - 1))
        return 0;
    stride = (stride + blockAlign - 1) & ~(blockAlign - 1);
    start = (uintptr_t)memory;
    pad = (size_t)(((uintptr_t)0 - start) & (blockAlign - 1));
    if (pad > size || (size - pad) / stride == 0)
        return 0;
    p->base = (unsigned char*)memory + pad;
    p->stride = stride;
    p->blockSize = blockSize;
    p->blockAlign = blockAlign;
    p->count = (size - pad) / stride;
    for (i = p->count; i > 0; --i) { /* thread the free list, lowest address first */
        void** block = (void**)(void*)(p->base + (i - 1) * stride);
        *block = p->freeHead;
        p->freeHead = block;
    }
    return p->count;
}
TM_INLINE void* tmPoolAlloc(tmPool* p) {
    void* block = p->freeHead;
    if (!block)
        return NULL;
    p->freeHead = *(void**)block;
    ++p->used;
    return block;
}
/** Returns 1, or 0 (nothing changed) for a pointer that is not the start of one of this pool's blocks.
 * Freeing a block twice is not detected (it would need a scan per call) and corrupts the pool: the caller
 * owns that rule. */
TM_INLINE int tmPoolFree(tmPool* p, void* ptr) {
    unsigned char* b = (unsigned char*)ptr;
    if (!ptr || !p->base || b < p->base || (size_t)(b - p->base) >= p->count * p->stride ||
        (size_t)(b - p->base) % p->stride != 0 || p->used == 0)
        return 0;
    *(void**)ptr = p->freeHead;
    p->freeHead = ptr;
    --p->used;
    return 1;
}
TM_INLINE void* tmPoolAllocator_alloc_(void* user, size_t size, size_t align) {
    tmPool* p = (tmPool*)user;
    return (size > p->blockSize || align > p->blockAlign || !TM_IS_POW2(align)) ? NULL : tmPoolAlloc(p);
}
TM_INLINE void tmPoolAllocator_free_(void* user, void* ptr, size_t size) {
    (void)size;
    (void)tmPoolFree((tmPool*)user, ptr);
}
TM_INLINE tmAllocator tmPoolAllocator(tmPool* p) {
    tmAllocator r;
    r.alloc = tmPoolAllocator_alloc_;
    r.free = tmPoolAllocator_free_;
    r.user = p;
    return r;
}

#endif /* TM_ALLOC_H */
