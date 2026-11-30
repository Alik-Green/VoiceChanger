#pragma once

#include <array>
#include <atomic>
#include <cstddef>

namespace vc {

/**
    Fixed-capacity, wait-free single-producer / single-consumer queue.

    No allocation after construction. push() and pop() are REAL-TIME SAFE and
    may be called from the audio thread (one side each). Capacity is N - 1.
*/
template <typename T, std::size_t N>
class SpscQueue
{
    static_assert (N >= 2, "capacity must be at least 1");

public:
    bool push (const T& item) noexcept
    {
        const auto w = writeIndex.load (std::memory_order_relaxed);
        const auto next = (w + 1) % N;
        if (next == readIndex.load (std::memory_order_acquire))
            return false; // full
        items[w] = item;
        writeIndex.store (next, std::memory_order_release);
        return true;
    }

    bool pop (T& out) noexcept
    {
        const auto r = readIndex.load (std::memory_order_relaxed);
        if (r == writeIndex.load (std::memory_order_acquire))
            return false; // empty
        out = items[r];
        readIndex.store ((r + 1) % N, std::memory_order_release);
        return true;
    }

    bool isFull() const noexcept
    {
        return (writeIndex.load (std::memory_order_acquire) + 1) % N == readIndex.load (std::memory_order_acquire);
    }

    bool isEmpty() const noexcept
    {
        return readIndex.load (std::memory_order_acquire) == writeIndex.load (std::memory_order_acquire);
    }

private:
    std::array<T, N> items {};
    alignas (64) std::atomic<std::size_t> writeIndex { 0 };
    alignas (64) std::atomic<std::size_t> readIndex { 0 };
};

} // namespace vc
