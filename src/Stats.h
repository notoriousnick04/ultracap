#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

namespace ultracap {

class Rolling {
public:
    explicit Rolling(size_t capacity = 120) : m_values(capacity, 0.0) {}

    void push(double value) {
        m_values[m_position] = value;
        m_position = (m_position + 1) % m_values.size();
        m_count = std::min(m_count + 1, m_values.size());
    }

    void clear() {
        std::fill(m_values.begin(), m_values.end(), 0.0);
        m_position = 0;
        m_count = 0;
    }

    double average() const {
        if (m_count == 0) {
            return 0.0;
        }
        double sum = 0.0;
        for (size_t i = 0; i < m_count; ++i) {
            sum += m_values[i];
        }
        return sum / static_cast<double>(m_count);
    }

    double minimum() const {
        if (m_count == 0) {
            return 0.0;
        }
        return *std::min_element(m_values.begin(), m_values.begin() + m_count);
    }

    double percentile99() const {
        if (m_count == 0) {
            return 0.0;
        }
        std::vector<double> sorted(m_values.begin(), m_values.begin() + m_count);
        std::sort(sorted.begin(), sorted.end());
        const size_t index = std::min(sorted.size() - 1,
                                      static_cast<size_t>(sorted.size() * 0.99));
        return sorted[index];
    }

    const std::vector<double>& values() const { return m_values; }
    size_t count() const { return m_count; }
    size_t position() const { return m_position; }

private:
    std::vector<double> m_values;
    size_t m_position = 0;
    size_t m_count = 0;
};

struct StatsSnapshot {
    double fps = 0.0;
    double captureMs = 0.0;
    double captureMinMs = 0.0;
    double captureP99Ms = 0.0;
    double driverMs = 0.0;
    double copyMs = 0.0;
    double renderMs = 0.0;
    double presentMs = 0.0;
    uint64_t frames = 0;
    uint64_t deviceDrops = 0;
    uint64_t staleDrops = 0;
    const Rolling* captureHistory = nullptr;
};

class Stats {
public:
    void addFrameInterval(double ms) {
        m_interval.push(ms);
    }

    void addFrame(double captureMs, double driverMs, double copyMs, double renderMs, double presentMs) {
        m_capture.push(captureMs);
        m_driver.push(driverMs);
        m_copy.push(copyMs);
        m_render.push(renderMs);
        m_present.push(presentMs);
        m_frames.fetch_add(1, std::memory_order_relaxed);
    }

    void addDeviceDrops(uint64_t count) {
        m_deviceDrops.fetch_add(count, std::memory_order_relaxed);
    }

    void addStaleDrops(uint64_t count) {
        m_staleDrops.fetch_add(count, std::memory_order_relaxed);
    }

    StatsSnapshot snapshot() const {
        StatsSnapshot result;
        const double interval = m_interval.average();
        result.fps = interval > 0.0 ? 1000.0 / interval : 0.0;
        result.captureMs = m_capture.average();
        result.captureMinMs = m_capture.minimum();
        result.captureP99Ms = m_capture.percentile99();
        result.driverMs = m_driver.average();
        result.copyMs = m_copy.average();
        result.renderMs = m_render.average();
        result.presentMs = m_present.average();
        result.frames = m_frames.load(std::memory_order_relaxed);
        result.deviceDrops = m_deviceDrops.load(std::memory_order_relaxed);
        result.staleDrops = m_staleDrops.load(std::memory_order_relaxed);
        result.captureHistory = &m_capture;
        return result;
    }

    const Rolling& captureHistory() const { return m_capture; }

private:
    Rolling m_interval;
    Rolling m_capture;
    Rolling m_driver;
    Rolling m_copy;
    Rolling m_render;
    Rolling m_present;
    std::atomic<uint64_t> m_frames{0};
    std::atomic<uint64_t> m_deviceDrops{0};
    std::atomic<uint64_t> m_staleDrops{0};
};

} // namespace ultracap
