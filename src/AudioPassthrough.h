#pragma once

#include "Config.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ultracap {

class ByteRing {
public:
    explicit ByteRing(size_t capacity) : m_data(capacity), m_capacity(capacity) {}

    uint64_t available() const {
        return m_head.load(std::memory_order_acquire) -
               m_tail.load(std::memory_order_acquire);
    }

    void write(const void* data, size_t length) {
        const auto* bytes = static_cast<const uint8_t*>(data);
        uint64_t head = m_head.load(std::memory_order_relaxed);
        uint64_t tail = m_tail.load(std::memory_order_acquire);
        if (length > m_capacity - (head - tail)) {
            m_tail.store(head + length - m_capacity, std::memory_order_release);
        }
        for (size_t i = 0; i < length; ++i) {
            m_data[(head + i) % m_capacity] = bytes[i];
        }
        m_head.store(head + length, std::memory_order_release);
    }

    size_t read(void* destination, size_t length) {
        auto* bytes = static_cast<uint8_t*>(destination);
        const uint64_t tail = m_tail.load(std::memory_order_relaxed);
        const uint64_t head = m_head.load(std::memory_order_acquire);
        const size_t count = static_cast<size_t>(std::min<uint64_t>(length, head - tail));
        for (size_t i = 0; i < count; ++i) {
            bytes[i] = m_data[(tail + i) % m_capacity];
        }
        m_tail.store(tail + count, std::memory_order_release);
        return count;
    }

private:
    std::vector<uint8_t> m_data;
    size_t m_capacity;
    std::atomic<uint64_t> m_head{0};
    std::atomic<uint64_t> m_tail{0};
};

class AudioPassthrough {
public:
    ~AudioPassthrough();

    static std::vector<std::string> devices(bool recording);

    bool start(const Config& config, std::string* error);
    void stop();
    void setVolume(float volume, bool muted);
    void setDelayMs(int milliseconds);

    int bufferedMs() const;
    bool active() const { return m_active; }

private:
    static void SDLCALL capturedCallback(void* userdata, SDL_AudioStream* stream,
                                         int additionalAmount, int totalAmount);
    static void SDLCALL playbackCallback(void* userdata, SDL_AudioStream* stream,
                                         int additionalAmount, int totalAmount);
    static SDL_AudioDeviceID findDevice(bool recording, const std::string& name);

    SDL_AudioStream* m_input = nullptr;
    SDL_AudioStream* m_output = nullptr;
    ByteRing m_ring{1u << 17};
    std::atomic<float> m_volume{1.0f};
    std::atomic<bool> m_muted{false};
    int m_bytesPerMs = 96;
    uint64_t m_delayBytes = 0;
    bool m_active = false;
};

} // namespace ultracap
