#pragma once

#include "Config.h"
#include "FramePool.h"
#include "Stats.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <linux/videodev2.h>

#ifdef ULTRACAP_WITH_MJPEG
#include <turbojpeg.h>
#endif

namespace ultracap {

struct DeviceInfo {
    std::string path;
    std::string name;
    std::string id;       // stable identity used for reconnection
    std::string driver;
    std::string busInfo;
};

struct VideoModeInfo {
    uint32_t fourcc = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint32_t> fps;

    std::string label() const;
};

std::string fourccToString(uint32_t fourcc);
uint32_t shaderFormatCode(uint32_t fourcc);
bool isNativeFormat(uint32_t fourcc);

class V4L2Capture {
public:
    ~V4L2Capture();

    static std::vector<DeviceInfo> listDevices();
    static std::vector<VideoModeInfo> enumerateModes(const std::string& device, std::string* error);

    bool start(const Config& config, FramePool& pool, Stats& stats, std::string* error);
    void stop();

    bool running() const { return m_running.load(std::memory_order_acquire); }
    std::string error() const;

    uint32_t fourcc() const { return m_fourcc; }
    uint32_t width() const { return m_width; }
    uint32_t height() const { return m_height; }
    uint32_t fps() const { return m_fps; }

private:
    struct MmapBuffer {
        void* data = nullptr;
        size_t length = 0;
        uint32_t index = 0;
    };

    void captureLoop();
    bool queueBuffer(uint32_t index);
    void setError(const std::string& message);

    int m_fd = -1;
    std::vector<MmapBuffer> m_buffers;
    std::thread m_thread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopping{false};

    uint32_t m_fourcc = 0;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint32_t m_fps = 0;
    uint32_t m_expectedBytes = 0;
    uint32_t m_formatCode = 0;

    FramePool* m_pool = nullptr;
    Stats* m_stats = nullptr;
    uint64_t m_expectedSequence = 0;

    mutable std::mutex m_errorMutex;
    std::string m_error;

#ifdef ULTRACAP_WITH_MJPEG
    tjhandle m_jpeg = nullptr;
#endif
};

} // namespace ultracap
