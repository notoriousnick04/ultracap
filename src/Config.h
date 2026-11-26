#pragma once

#include <cstdint>
#include <string>

namespace ultracap {

struct Config {
    std::string videoDevice = "auto";
    std::string videoDeviceId; // stable USB/PCI identity of the last used card
    uint32_t fourcc = 0;       // 0 = auto (native formats only)
    int width = 1920;
    int height = 1080;
    int fps = 60;
    int buffers = 2;
    int colorMatrix = 1;       // 0 = BT.601, 1 = BT.709
    int colorRange = 0;        // 0 = limited, 1 = full

    bool fullscreen = true;
    int displayIndex = 0;
    int presentMode = 0;       // 0 auto, 1 immediate, 2 mailbox, 3 fifo
    bool showStats = false;

    bool audioEnabled = true;
    std::string audioInput = "auto";
    std::string audioOutput = "auto";
    float volume = 1.0f;
    bool muted = false;
    int audioDelayMs = 0;
    int audioBufferFrames = 256;

    bool firstRun = true;

    static Config load();
    bool save() const;
};

} // namespace ultracap
