#pragma once

// Real-time-safety check for tests: the test executable replaces global
// operator new/delete (AllocationGuard.cpp). While a ScopedAudioThread is alive
// on the current thread, every allocation and deallocation is counted.
// Works with GCC, Clang and MSVC (replaceable global allocation functions).

#include <cstddef>

namespace vctest {

struct AllocationStats
{
    std::size_t allocations = 0;
    std::size_t deallocations = 0;
};

/** Counts recorded while *this thread* was flagged as the audio thread. */
AllocationStats getAudioThreadAllocationStats() noexcept;
void resetAudioThreadAllocationStats() noexcept;

/** RAII: marks the current thread as "audio thread" for its lifetime. */
class ScopedAudioThread
{
public:
    ScopedAudioThread() noexcept;
    ~ScopedAudioThread() noexcept;
    ScopedAudioThread (const ScopedAudioThread&) = delete;
    ScopedAudioThread& operator= (const ScopedAudioThread&) = delete;

private:
    bool previous;
};

} // namespace vctest
