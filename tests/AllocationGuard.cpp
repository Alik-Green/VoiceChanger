#include "AllocationGuard.h"

#include <atomic>
#include <cstdlib>
#include <new>

#if defined(_MSC_VER)
 #include <malloc.h>
#endif

namespace {

thread_local bool tlsIsAudioThread = false;
std::atomic<std::size_t> gAllocs { 0 };
std::atomic<std::size_t> gDeallocs { 0 };

inline void noteAlloc() noexcept
{
    if (tlsIsAudioThread)
        gAllocs.fetch_add (1, std::memory_order_relaxed);
}

inline void noteDealloc() noexcept
{
    if (tlsIsAudioThread)
        gDeallocs.fetch_add (1, std::memory_order_relaxed);
}

void* allocOrNull (std::size_t size) noexcept
{
    noteAlloc();
    return std::malloc (size == 0 ? 1 : size);
}

void* allocAlignedOrNull (std::size_t size, std::size_t alignment) noexcept
{
    noteAlloc();
    if (size == 0)
        size = 1;
#if defined(_MSC_VER)
    return _aligned_malloc (size, alignment);
#else
    // aligned_alloc requires size to be a multiple of alignment.
    size = (size + alignment - 1) / alignment * alignment;
    return std::aligned_alloc (alignment, size);
#endif
}

void freeAligned (void* p) noexcept
{
    if (p == nullptr)
        return;
    noteDealloc();
#if defined(_MSC_VER)
    _aligned_free (p);
#else
    std::free (p);
#endif
}

void freePlain (void* p) noexcept
{
    if (p == nullptr)
        return;
    noteDealloc();
    std::free (p);
}

void* allocOrThrow (std::size_t size)
{
    if (void* p = allocOrNull (size))
        return p;
    throw std::bad_alloc();
}

void* allocAlignedOrThrow (std::size_t size, std::size_t alignment)
{
    if (void* p = allocAlignedOrNull (size, alignment))
        return p;
    throw std::bad_alloc();
}

} // namespace

namespace vctest {

AllocationStats getAudioThreadAllocationStats() noexcept
{
    return { gAllocs.load(), gDeallocs.load() };
}

void resetAudioThreadAllocationStats() noexcept
{
    gAllocs.store (0);
    gDeallocs.store (0);
}

ScopedAudioThread::ScopedAudioThread() noexcept : previous (tlsIsAudioThread) { tlsIsAudioThread = true; }
ScopedAudioThread::~ScopedAudioThread() noexcept { tlsIsAudioThread = previous; }

} // namespace vctest

// ---- Replaceable global allocation functions -------------------------------

void* operator new (std::size_t n) { return allocOrThrow (n); }
void* operator new[] (std::size_t n) { return allocOrThrow (n); }
void* operator new (std::size_t n, const std::nothrow_t&) noexcept { return allocOrNull (n); }
void* operator new[] (std::size_t n, const std::nothrow_t&) noexcept { return allocOrNull (n); }

void* operator new (std::size_t n, std::align_val_t a) { return allocAlignedOrThrow (n, (std::size_t) a); }
void* operator new[] (std::size_t n, std::align_val_t a) { return allocAlignedOrThrow (n, (std::size_t) a); }
void* operator new (std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept { return allocAlignedOrNull (n, (std::size_t) a); }
void* operator new[] (std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept { return allocAlignedOrNull (n, (std::size_t) a); }

void operator delete (void* p) noexcept { freePlain (p); }
void operator delete[] (void* p) noexcept { freePlain (p); }
void operator delete (void* p, std::size_t) noexcept { freePlain (p); }
void operator delete[] (void* p, std::size_t) noexcept { freePlain (p); }
void operator delete (void* p, const std::nothrow_t&) noexcept { freePlain (p); }
void operator delete[] (void* p, const std::nothrow_t&) noexcept { freePlain (p); }

void operator delete (void* p, std::align_val_t) noexcept { freeAligned (p); }
void operator delete[] (void* p, std::align_val_t) noexcept { freeAligned (p); }
void operator delete (void* p, std::size_t, std::align_val_t) noexcept { freeAligned (p); }
void operator delete[] (void* p, std::size_t, std::align_val_t) noexcept { freeAligned (p); }
void operator delete (void* p, std::align_val_t, const std::nothrow_t&) noexcept { freeAligned (p); }
void operator delete[] (void* p, std::align_val_t, const std::nothrow_t&) noexcept { freeAligned (p); }
