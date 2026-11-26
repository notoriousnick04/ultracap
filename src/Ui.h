#pragma once

#include "AudioPassthrough.h"
#include "Config.h"
#include "Stats.h"
#include "V4L2Capture.h"

#include <functional>
#include <string>
#include <vector>

struct ImDrawData;
struct ImFont;

namespace ultracap {

enum class CaptureStatus {
    Idle,
    Waiting,
    Live,
    NoSignal,
};

class Ui {
public:
    ~Ui();

    void init(float scale);
    void shutdown();
    void beginFrame();
    ImDrawData* endFrame();

    void draw(Config& config,
              const StatsSnapshot& stats,
              const std::vector<DeviceInfo>& devices,
              const std::vector<VideoModeInfo>& modes,
              const std::vector<std::string>& displays,
              const AudioPassthrough& audio,
              CaptureStatus status,
              const std::string& statusDetail,
              const std::string& errorMessage);

    bool settingsOpen() const { return m_settingsOpen; }
    bool statsOpen() const { return m_statsOpen; }
    void toggleSettings() { m_settingsOpen = !m_settingsOpen; }
    void toggleStats() { m_statsOpen = !m_statsOpen; }
    void closeSettings() { m_settingsOpen = false; }

    std::function<void()> onApply;
    std::function<void()> onDevicesChanged;
    std::function<void()> onReinitialize;

private:
    void drawStats(const StatsSnapshot& stats, CaptureStatus status);
    void drawSettings(Config& config,
                      const std::vector<DeviceInfo>& devices,
                      const std::vector<VideoModeInfo>& modes,
                      const std::vector<std::string>& displays,
                      const AudioPassthrough& audio,
                      CaptureStatus status,
                      const std::string& statusDetail,
                      const std::string& errorMessage);
    void drawFirstRun(Config& config);
    void drawWaiting(const std::string& detail);
    void drawNoSignal();

    bool m_settingsOpen = false;
    bool m_statsOpen = false;
    bool m_firstRunVisible = true;
    ImFont* m_mono = nullptr;
};

} // namespace ultracap
