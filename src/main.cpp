#include "AudioPassthrough.h"
#include "Config.h"
#include "DeviceMonitor.h"
#include "FramePool.h"
#include "Stats.h"
#include "Ui.h"
#include "V4L2Capture.h"
#include "VulkanRenderer.h"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

using namespace ultracap;

namespace {

uint64_t nowNs() {
    return static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
}

void showError(SDL_Window* window, const std::string& message) {
    std::cerr << "ultracap: " << message << '\n';
    if (window) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ultracap", message.c_str(), window);
    }
}

std::string lowerCase(const std::string& value) {
    std::string result = value;
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return result;
}

bool looksLikeCaptureCard(const DeviceInfo& device) {
    const std::string text = lowerCase(device.name + " " + device.driver);
    const char* reject[] = {"webcam", "web cam", "camera", "integrated", "facetime"};
    for (const char* hint : reject) {
        if (text.find(hint) != std::string::npos) return false;
    }
    const char* hints[] = {"capture", "hdmi", "elgato", "av.io", "avertv",
                           "magewell", "1080p", "4k"};
    for (const char* hint : hints) {
        if (text.find(hint) != std::string::npos) return true;
    }
    return false;
}

struct PendingDeviceEvent {
    bool added = false;
    std::string path;
};

constexpr uint64_t kDebounceNs = 250'000'000ull;
constexpr uint64_t kFirstFrameTimeoutNs = 2'000'000'000ull;
constexpr uint64_t kNoSignalTimeoutNs = 1'000'000'000ull;

} // namespace

int main(int argc, char** argv) {
    Config config = Config::load();
    bool deviceOverride = false;

    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--device" && i + 1 < argc) {
            config.videoDevice = argv[++i];
            config.videoDeviceId.clear();
            deviceOverride = config.videoDevice != "auto";
        } else if (argument == "--no-audio") {
            config.audioEnabled = false;
        } else if (argument == "--help") {
            std::cout << "usage: ultracap [--device /dev/videoN|none] [--no-audio]\n";
            return 0;
        }
    }

    const std::string sampleFrames = std::to_string(config.audioBufferFrames);
    setenv("PIPEWIRE_LATENCY", (sampleFrames + "/48000").c_str(), 0);
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, sampleFrames.c_str());

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS)) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << '\n';
        return 1;
    }
    if (!SDL_Vulkan_LoadLibrary(nullptr)) {
        std::cerr << "SDL_Vulkan_LoadLibrary failed: " << SDL_GetError() << '\n';
        SDL_Quit();
        return 1;
    }

    std::vector<SDL_DisplayID> displayIds;
    int displayCount = 0;
    SDL_DisplayID* displaysPtr = SDL_GetDisplays(&displayCount);
    std::vector<std::string> displayNames;
    if (displaysPtr) {
        for (int i = 0; i < displayCount; ++i) {
            displayIds.push_back(displaysPtr[i]);
            const char* name = SDL_GetDisplayName(displaysPtr[i]);
            displayNames.push_back(name ? name : ("Display " + std::to_string(i)));
        }
        SDL_free(displaysPtr);
    }

    const int targetDisplay = std::clamp(config.displayIndex, 0,
                                         std::max(0, static_cast<int>(displayIds.size()) - 1));

    SDL_Window* window = SDL_CreateWindow(
        "ultracap",
        1920,
        1080,
        SDL_WINDOW_VULKAN | (config.fullscreen ? SDL_WINDOW_FULLSCREEN : 0));
    if (!window) {
        showError(nullptr, std::string("SDL_CreateWindow failed: ") + SDL_GetError());
        SDL_Vulkan_UnloadLibrary();
        SDL_Quit();
        return 1;
    }

    if (!displayIds.empty()) {
        SDL_Rect bounds{};
        if (SDL_GetDisplayBounds(displayIds[static_cast<size_t>(targetDisplay)], &bounds)) {
            SDL_SetWindowPosition(window, bounds.x, bounds.y);
            SDL_SetWindowFullscreen(window, config.fullscreen);
        }
    }

    FramePool pool;
    Stats stats;
    VulkanRenderer renderer;
    V4L2Capture capture;
    AudioPassthrough audio;
    std::string runtimeError;

    std::string rendererError;
    if (!renderer.init(window, pool, config, &rendererError)) {
        showError(window, rendererError);
        SDL_DestroyWindow(window);
        SDL_Vulkan_UnloadLibrary();
        SDL_Quit();
        return 1;
    }

    ImGui::CreateContext();
    Ui ui;
    const float scale = std::max(1.0f, SDL_GetWindowDisplayScale(window));
    ui.init(scale);

    ImGui_ImplSDL3_InitForVulkan(window);
    ImGui_ImplVulkan_InitInfo initInfo{};
    initInfo.ApiVersion = VK_API_VERSION_1_3;
    initInfo.Instance = renderer.instance();
    initInfo.PhysicalDevice = renderer.physicalDevice();
    initInfo.Device = renderer.device();
    initInfo.QueueFamily = renderer.queueFamily();
    initInfo.Queue = renderer.queue();
    initInfo.DescriptorPool = renderer.imguiDescriptorPool();
    initInfo.DescriptorPoolSize = 0;
    initInfo.MinImageCount = renderer.minImageCount();
    initInfo.ImageCount = renderer.minImageCount();
    initInfo.PipelineInfoMain.RenderPass = renderer.renderPass();
    initInfo.UseDynamicRendering = false;
    if (!ImGui_ImplVulkan_Init(&initInfo)) {
        showError(window, "ImGui_ImplVulkan_Init failed");
        ImGui::DestroyContext();
        renderer.shutdown();
        SDL_DestroyWindow(window);
        SDL_Vulkan_UnloadLibrary();
        SDL_Quit();
        return 1;
    }
    if (config.showStats) ui.toggleStats();

    const Uint32 deviceEventType = SDL_RegisterEvents(1);
    DeviceMonitor monitor;
    if (deviceEventType == static_cast<Uint32>(-1)) {
        runtimeError = "Could not register device hot-plug events; use Reinitialize devices";
    } else {
        std::string monitorError;
        if (!monitor.start(deviceEventType, &monitorError)) {
            runtimeError = monitorError + "; use Reinitialize devices";
        }
    }

    enum class ViewerState { Idle, Waiting, Live, NoSignal };
    ViewerState state = ViewerState::Waiting;
    std::string statusDetail = "Plug in the capture card to start playback.";
    std::string activePath;
    uint64_t lastConnectNs = nowNs();
    uint64_t lastDeviceEventNs = 0;
    std::vector<PendingDeviceEvent> pendingEvents;

    std::vector<DeviceInfo> devices;
    std::vector<VideoModeInfo> modes;

    auto findDeviceByPath = [&devices](const std::string& path) -> const DeviceInfo* {
        for (const auto& device : devices) {
            if (device.path == path) return &device;
        }
        return nullptr;
    };
    auto findDeviceById = [&devices](const std::string& id) -> const DeviceInfo* {
        if (id.empty()) return nullptr;
        for (const auto& device : devices) {
            if (device.id == id) return &device;
        }
        return nullptr;
    };
    auto deviceExists = [](const std::string& path) {
        if (path.empty() || path == "auto") return false;
        std::error_code error;
        return std::filesystem::exists(path, error);
    };
    auto allowAutoSelection = [&]() {
        return !deviceOverride &&
               (config.videoDevice.empty() || config.videoDevice == "auto");
    };

    auto autoPick = [&]() -> std::string {
        // Auto mode is capture-card-only. Webcams remain visible in settings,
        // but we never silently open one.
        for (const auto& device : devices) {
            if (looksLikeCaptureCard(device)) return device.path;
        }
        return {};
    };

    auto resolveDevice = [&](bool allowAuto, std::string* reason) -> std::string {
        if (config.videoDevice == "none") {
            if (reason) *reason = "Idle mode — test pattern only";
            return {};
        }
        std::string path;
        if (!config.videoDeviceId.empty()) {
            const DeviceInfo* match = findDeviceById(config.videoDeviceId);
            if (match) {
                path = match->path;
            } else if (deviceOverride && deviceExists(config.videoDevice)) {
                path = config.videoDevice;
            } else {
                // Do not silently switch to a different webcam/card after a
                // replug if the remembered card is absent.
                if (reason) *reason = "Saved capture card is not connected";
                return {};
            }
        } else if (deviceExists(config.videoDevice)) {
            path = config.videoDevice;
        } else if (allowAuto) {
            path = autoPick();
        } else {
            if (reason) *reason = "Waiting for capture card…";
            return {};
        }

        if (const DeviceInfo* info = findDeviceByPath(path)) {
            config.videoDeviceId = info->id;
        }
        return path;
    };

    auto refreshModes = [&]() {
        devices = V4L2Capture::listDevices();
        std::string path = config.videoDevice;
        if (const DeviceInfo* byId = findDeviceById(config.videoDeviceId)) {
            path = byId->path;
        } else if (path.empty() || path == "auto") {
            path = autoPick();
        }
        modes.clear();
        if (deviceExists(path)) {
            modes = V4L2Capture::enumerateModes(path, nullptr);
        }
    };

    auto restartAudio = [&]() {
        audio.stop();
        const std::string frames = std::to_string(config.audioBufferFrames);
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, frames.c_str());
        setenv("PIPEWIRE_LATENCY", (frames + "/48000").c_str(), 0);
        std::string error;
        if (!audio.start(config, &error) && config.audioEnabled) {
            runtimeError = error;
        }
    };

    auto setWaiting = [&](const std::string& detail) {
        capture.stop();
        audio.stop();
        state = ViewerState::Waiting;
        statusDetail = detail;
        activePath.clear();
    };

    auto modeDescription = [&]() {
        return fourccToString(config.fourcc) + "  " + std::to_string(config.width) + "x" +
               std::to_string(config.height) + " @ " + std::to_string(config.fps) + " fps";
    };

    auto tryStartCapture = [&](bool allowAuto) -> bool {
        devices = V4L2Capture::listDevices();
        std::string reason;
        const std::string path = resolveDevice(allowAuto, &reason);
        if (path.empty()) {
            capture.stop();
            audio.stop();
            state = config.videoDevice == "none" ? ViewerState::Idle
                                                 : ViewerState::Waiting;
            statusDetail = reason;
            activePath.clear();
            runtimeError.clear();
            refreshModes();
            return false;
        }

        config.videoDevice = path;
        if (const DeviceInfo* info = findDeviceByPath(path)) {
            config.videoDeviceId = info->id;
        }

        capture.stop();
        audio.stop();
        std::string error;

        // Probe once so the driver resolves the concrete mode, then size the
        // Vulkan staging buffer and offscreen image to that exact mode.
        if (!capture.start(config, pool, stats, &error)) {
            state = ViewerState::Waiting;
            statusDetail = "Capture device found, but could not be opened";
            activePath.clear();
            runtimeError = error;
            refreshModes();
            return false;
        }
        const uint32_t actualFourcc = capture.fourcc();
        const uint32_t actualWidth = capture.width();
        const uint32_t actualHeight = capture.height();
        const uint32_t actualFps = capture.fps();
        capture.stop();

        config.fourcc = actualFourcc;
        config.width = static_cast<int>(actualWidth);
        config.height = static_cast<int>(actualHeight);
        config.fps = static_cast<int>(actualFps);

        if (!renderer.reconfigure(config, pool, &error)) {
            state = ViewerState::Waiting;
            statusDetail = "Could not initialize the renderer for this capture mode";
            activePath.clear();
            runtimeError = error;
            refreshModes();
            return false;
        }
        if (!capture.start(config, pool, stats, &error)) {
            state = ViewerState::Waiting;
            statusDetail = "Capture device stopped while starting";
            activePath.clear();
            runtimeError = error;
            refreshModes();
            return false;
        }

        activePath = path;
        state = ViewerState::Live;
        statusDetail = modeDescription();
        lastConnectNs = nowNs();
        runtimeError = capture.error();
        restartAudio();
        refreshModes();
        return true;
    };

    ui.onApply = [&]() {
        capture.stop();
        audio.stop();
        state = ViewerState::Waiting;
        activePath.clear();
        tryStartCapture(allowAutoSelection());

        SDL_SetWindowFullscreen(window, config.fullscreen);
        if (!displayIds.empty()) {
            const int index = std::clamp(config.displayIndex, 0,
                                         static_cast<int>(displayIds.size()) - 1);
            SDL_Rect bounds{};
            if (SDL_GetDisplayBounds(displayIds[static_cast<size_t>(index)], &bounds)) {
                SDL_SetWindowPosition(window, bounds.x, bounds.y);
            }
        }
        config.showStats = ui.statsOpen();
        config.save();
    };
    ui.onDevicesChanged = [&]() { refreshModes(); };
    ui.onReinitialize = [&]() { tryStartCapture(allowAutoSelection()); };

    refreshModes();
    tryStartCapture(allowAutoSelection());

    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);

            if (event.type == deviceEventType) {
                PendingDeviceEvent pending;
                pending.added = event.user.code == 1;
                if (event.user.data1) {
                    pending.path = *static_cast<std::string*>(event.user.data1);
                    delete static_cast<std::string*>(event.user.data1);
                }
                pendingEvents.push_back(std::move(pending));
                continue;
            }
            if (event.type == SDL_EVENT_QUIT ||
                event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                running = false;
                continue;
            }
            if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) continue;

            switch (event.key.key) {
                case SDLK_F1:
                    ui.toggleSettings();
                    break;
                case SDLK_S:
                    ui.toggleStats();
                    config.showStats = ui.statsOpen();
                    break;
                case SDLK_F:
                    config.fullscreen = !config.fullscreen;
                    SDL_SetWindowFullscreen(window, config.fullscreen);
                    break;
                case SDLK_M:
                    config.muted = !config.muted;
                    audio.setVolume(config.volume, config.muted);
                    break;
                case SDLK_ESCAPE:
                    if (ui.settingsOpen()) ui.closeSettings();
                    else running = false;
                    break;
                case SDLK_Q:
                    running = false;
                    break;
                default:
                    break;
            }
        }

        const uint64_t currentNs = nowNs();
        if (!pendingEvents.empty() && currentNs - lastDeviceEventNs >= kDebounceNs) {
            std::vector<PendingDeviceEvent> batch = std::move(pendingEvents);
            pendingEvents.clear();
            lastDeviceEventNs = currentNs;

            for (const auto& change : batch) {
                if (change.added) {
                    refreshModes();
                    if (config.videoDevice == "none") continue;
                    const DeviceInfo* added = findDeviceByPath(change.path);
                    bool shouldTry = false;
                    if (!config.videoDeviceId.empty()) {
                        shouldTry = added && added->id == config.videoDeviceId;
                    } else {
                        shouldTry = config.videoDevice.empty() ||
                                    config.videoDevice == "auto" ||
                                    config.videoDevice == change.path;
                    }
                    if (shouldTry && state == ViewerState::Waiting) {
                        tryStartCapture(allowAutoSelection());
                    }
                } else {
                    if (!activePath.empty() && activePath == change.path) {
                        setWaiting("Capture card was removed");
                        runtimeError.clear();
                    }
                    refreshModes();
                }
            }
        }

        if ((state == ViewerState::Live || state == ViewerState::NoSignal) &&
            !capture.running()) {
            const std::string error = capture.error();
            setWaiting(error.empty() ? "Capture device stopped" : error);
            runtimeError = error;
        }

        const uint64_t published = pool.lastPublishNs();
        if (state == ViewerState::Live || state == ViewerState::NoSignal) {
            if (published == 0) {
                if (currentNs - lastConnectNs > kFirstFrameTimeoutNs) {
                    state = ViewerState::NoSignal;
                    statusDetail = "Device open, but no frames arriving";
                } else {
                    state = ViewerState::Live;
                    statusDetail = "Waiting for first frame…";
                }
            } else {
                const bool noSignal = currentNs > published &&
                                      currentNs - published > kNoSignalTimeoutNs;
                state = noSignal ? ViewerState::NoSignal : ViewerState::Live;
                statusDetail = noSignal ? "Device open, but no frames arriving"
                                        : modeDescription();
            }
        }

        CaptureStatus uiStatus = CaptureStatus::Waiting;
        if (state == ViewerState::Idle) uiStatus = CaptureStatus::Idle;
        if (state == ViewerState::Live) uiStatus = CaptureStatus::Live;
        if (state == ViewerState::NoSignal) uiStatus = CaptureStatus::NoSignal;
        const bool testPattern = state == ViewerState::Idle ||
                                 state == ViewerState::Waiting || published == 0;

        ui.beginFrame();
        const auto snapshot = stats.snapshot();
        ui.draw(config, snapshot, devices, modes, displayNames, audio, uiStatus,
                statusDetail, runtimeError);
        ImDrawData* drawData = ui.endFrame();

        std::string renderError;
        renderer.render(window, pool, stats, config, drawData, testPattern, &renderError);
        if (!renderError.empty()) runtimeError = renderError;
    }

    monitor.stop();
    SDL_Event drain;
    while (SDL_PollEvent(&drain)) {
        if (drain.type == deviceEventType && drain.user.data1) {
            delete static_cast<std::string*>(drain.user.data1);
        }
    }

    capture.stop();
    audio.stop();
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ui.shutdown();
    ImGui::DestroyContext();
    renderer.shutdown();
    SDL_DestroyWindow(window);
    SDL_Vulkan_UnloadLibrary();
    SDL_Quit();
    config.save();
    return 0;
}
