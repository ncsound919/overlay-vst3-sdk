#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <utility>

namespace mpc3000 {

// Single-producer / single-consumer lock-free ring buffer.
// One slot is kept empty to distinguish full from empty; usable capacity is
// Capacity - 1.
template <typename T, std::size_t Capacity>
class SpscQueue {
  static_assert(Capacity > 1, "capacity must be greater than 1");
  static_assert((Capacity & (Capacity - 1)) == 0, "capacity must be a power of two");

public:
  bool tryPush(const T& item) {
    const std::size_t head = m_head.load(std::memory_order_relaxed);
    const std::size_t next = (head + 1) & (Capacity - 1);
    if (next == m_tail.load(std::memory_order_acquire)) return false;
    m_buffer[head] = item;
    m_head.store(next, std::memory_order_release);
    return true;
  }

  // Move-in variant: avoids copying payloads (strings, vectors) on the audio
  // thread when the producer is handing ownership to the consumer.
  bool tryPushMove(T&& item) {
    const std::size_t head = m_head.load(std::memory_order_relaxed);
    const std::size_t next = (head + 1) & (Capacity - 1);
    if (next == m_tail.load(std::memory_order_acquire)) return false;
    m_buffer[head] = std::move(item);
    m_head.store(next, std::memory_order_release);
    return true;
  }

  bool tryPop(T& item) {
    const std::size_t tail = m_tail.load(std::memory_order_relaxed);
    if (tail == m_head.load(std::memory_order_acquire)) return false;
    item = m_buffer[tail];
    m_buffer[tail] = T{};  // release any owned payload in the slot; avoid stale retention
    m_tail.store((tail + 1) & (Capacity - 1), std::memory_order_release);
    return true;
  }

  bool empty() const {
    return m_head.load(std::memory_order_acquire) == m_tail.load(std::memory_order_acquire);
  }

private:
  std::array<T, Capacity> m_buffer{};
  std::atomic<std::size_t> m_head{0};
  std::atomic<std::size_t> m_tail{0};
};

} // namespace mpc3000
