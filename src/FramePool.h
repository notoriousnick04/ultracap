#pragma once

#include <vulkan/vulkan.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace ultracap {

struct FrameMeta {
    uint64_t timestampNs = 0;   // V4L2 buffer timestamp (CLOCK_MONOTONIC)
    uint64_t copyStartNs = 0;
    uint64_t copyEndNs = 0;
    uint32_t sequence = 0;
    uint32_t bytesUsed = 0;
    uint32_t formatCode = 0;    // shader format code
    uint32_t width = 0;
    uint32_t height = 0;
};

// Single-producer (capture thread), single-consumer (render thread) handoff.
// Slots live inside one host-visible Vulkan buffer; the capture thread writes
// into a free slot and publishes it. Only the newest frame is ever pending.
class FramePool {
public:
    static constexpr uint32_t kSlots = 3;
    static constexpr uint32_t kInvalid = 0xffffffffu;

    void setBuffer(VkBuffer buffer, std::byte* mapped, uint32_t slotBytes) {
        m_buffer = buffer;
        m_mapped = mapped;
        m_slotBytes = slotBytes;
        reset();
    }

    void reset() {
        m_readySlot.store(kInvalid, std::memory_order_release);
        m_freeMask.store((1u << kSlots) - 1, std::memory_order_release);
    }

    VkBuffer buffer() const { return m_buffer; }
    uint32_t slotBytes() const { return m_slotBytes; }
    uint32_t totalBytes() const { return m_slotBytes * kSlots; }

    std::byte* slotPtr(uint32_t index) {
        return m_mapped ? m_mapped + static_cast<size_t>(index) * m_slotBytes : nullptr;
    }

    FrameMeta& meta(uint32_t index) { return m_meta[index]; }
    const FrameMeta& meta(uint32_t index) const { return m_meta[index]; }

    uint32_t claim() {
        uint32_t mask = m_freeMask.load(std::memory_order_acquire);
        while (mask != 0) {
            const uint32_t bit = mask & (~mask + 1u);
            const uint32_t index = static_cast<uint32_t>(__builtin_ctz(bit));
            if (m_freeMask.compare_exchange_weak(mask, mask & ~bit,
                                                 std::memory_order_acq_rel,
                                                 std::memory_order_acquire)) {
                return index;
            }
        }
        return kInvalid;
    }

    void release(uint32_t index) {
        if (index < kSlots) {
            m_freeMask.fetch_or(1u << index, std::memory_order_release);
        }
    }

    // Capture thread: the previous pending frame, if not consumed, is stale.
    void publish(uint32_t slot, const FrameMeta& metadata) {
        m_meta[slot] = metadata;
        m_lastPublishNs.store(metadata.timestampNs, std::memory_order_release);
        const uint32_t previous = m_readySlot.exchange(slot, std::memory_order_acq_rel);
        if (previous != kInvalid && previous != slot) {
            release(previous);
        }
        m_generation.fetch_add(1, std::memory_order_release);
    }

    uint32_t consume() {
        const uint32_t slot = m_readySlot.exchange(kInvalid, std::memory_order_acq_rel);
        if (slot != kInvalid) {
            m_generation.fetch_add(1, std::memory_order_release);
        }
        return slot;
    }

    uint64_t generation() const { return m_generation.load(std::memory_order_acquire); }
    uint64_t lastPublishNs() const { return m_lastPublishNs.load(std::memory_order_acquire); }

private:
    VkBuffer m_buffer = VK_NULL_HANDLE;
    std::byte* m_mapped = nullptr;
    uint32_t m_slotBytes = 0;
    std::atomic<uint32_t> m_freeMask{(1u << kSlots) - 1};
    std::atomic<uint32_t> m_readySlot{kInvalid};
    std::atomic<uint64_t> m_generation{0};
    std::atomic<uint64_t> m_lastPublishNs{0};
    FrameMeta m_meta[kSlots];
};

} // namespace ultracap
