#include "Config.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace ultracap {
namespace {

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::filesystem::path configPath() {
    const char* home = std::getenv("HOME");
    const auto base = home ? std::filesystem::path(home) : std::filesystem::path(".");
    return base / ".config" / "ultracap" / "config.ini";
}

template <typename T>
T get(const std::map<std::string, std::string>& values, const std::string& key, T fallback) {
    const auto it = values.find(key);
    if (it == values.end()) {
        return fallback;
    }
    T result{};
    std::istringstream stream(it->second);
    if (!(stream >> result)) {
        return fallback;
    }
    return result;
}

std::string getString(const std::map<std::string, std::string>& values,
                      const std::string& key,
                      const std::string& fallback) {
    const auto it = values.find(key);
    return it == values.end() ? fallback : it->second;
}

} // namespace

Config Config::load() {
    Config result;
    std::map<std::string, std::string> values;

    std::ifstream file(configPath());
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const auto comment = line.find_first_of(";#");
        if (comment != std::string::npos) {
            line = line.substr(0, comment);
        }
        const auto equals = line.find('=');
        if (equals == std::string::npos) {
            continue;
        }
        values[trim(line.substr(0, equals))] = trim(line.substr(equals + 1));
    }

    result.videoDevice = getString(values, "video_device", result.videoDevice);
    result.videoDeviceId = getString(values, "video_device_id", result.videoDeviceId);
    result.fourcc = get<uint32_t>(values, "fourcc", result.fourcc);
    result.width = get<int>(values, "width", result.width);
    result.height = get<int>(values, "height", result.height);
    result.fps = get<int>(values, "fps", result.fps);
    result.buffers = std::clamp(get<int>(values, "buffers", result.buffers), 2, 4);
    result.colorMatrix = std::clamp(get<int>(values, "color_matrix", result.colorMatrix), 0, 1);
    result.colorRange = std::clamp(get<int>(values, "color_range", result.colorRange), 0, 1);

    result.fullscreen = get<int>(values, "fullscreen", result.fullscreen ? 1 : 0) != 0;
    result.displayIndex = std::max(0, get<int>(values, "display_index", result.displayIndex));
    result.presentMode = std::clamp(get<int>(values, "present_mode", result.presentMode), 0, 3);
    result.showStats = get<int>(values, "show_stats", result.showStats ? 1 : 0) != 0;

    result.audioEnabled = get<int>(values, "audio_enabled", result.audioEnabled ? 1 : 0) != 0;
    result.audioInput = getString(values, "audio_input", result.audioInput);
    result.audioOutput = getString(values, "audio_output", result.audioOutput);
    result.volume = std::clamp(get<float>(values, "volume", result.volume), 0.0f, 2.0f);
    result.muted = get<int>(values, "muted", result.muted ? 1 : 0) != 0;
    result.audioDelayMs = std::clamp(get<int>(values, "audio_delay_ms", result.audioDelayMs), 0, 500);
    result.audioBufferFrames = std::clamp(get<int>(values, "audio_buffer_frames", result.audioBufferFrames), 128, 2048);

    result.firstRun = get<int>(values, "first_run", result.firstRun ? 1 : 0) != 0;
    return result;
}

bool Config::save() const {
    const auto path = configPath();
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);

    std::ofstream file(path);
    if (!file) {
        return false;
    }

    file << "[video]\n"
         << "video_device=" << videoDevice << '\n'
         << "video_device_id=" << videoDeviceId << '\n'
         << "fourcc=" << fourcc << '\n'
         << "width=" << width << '\n'
         << "height=" << height << '\n'
         << "fps=" << fps << '\n'
         << "buffers=" << buffers << '\n'
         << "color_matrix=" << colorMatrix << '\n'
         << "color_range=" << colorRange << '\n'
         << "\n[display]\n"
         << "fullscreen=" << (fullscreen ? 1 : 0) << '\n'
         << "display_index=" << displayIndex << '\n'
         << "present_mode=" << presentMode << '\n'
         << "show_stats=" << (showStats ? 1 : 0) << '\n'
         << "\n[audio]\n"
         << "audio_enabled=" << (audioEnabled ? 1 : 0) << '\n'
         << "audio_input=" << audioInput << '\n'
         << "audio_output=" << audioOutput << '\n'
         << "volume=" << volume << '\n'
         << "muted=" << (muted ? 1 : 0) << '\n'
         << "audio_delay_ms=" << audioDelayMs << '\n'
         << "audio_buffer_frames=" << audioBufferFrames << '\n'
         << "\n[general]\n"
         << "first_run=" << (firstRun ? 1 : 0) << '\n';
    return file.good();
}

} // namespace ultracap
