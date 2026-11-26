#include "Ui.h"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#ifndef ULTRACAP_SOURCE_DIR
#define ULTRACAP_SOURCE_DIR "."
#endif

namespace ultracap {
namespace {

ImFont* loadFont(float size, std::initializer_list<const char*> paths) {
    ImGuiIO& io = ImGui::GetIO();
    for (const char* path : paths) {
        ImFont* font = io.Fonts->AddFontFromFileTTF(path, size);
        if (font) return font;
    }
    return io.Fonts->AddFontDefault();
}

std::string fontPath(const char* name) {
    std::string result;
    if (const char* base = SDL_GetBasePath()) {
        result = std::string(base) + "assets/fonts/" + name;
    }
    return result;
}

bool combo(const char* label, const std::vector<std::string>& items, int* index) {
    if (items.empty()) {
        ImGui::TextDisabled("%s: none", label);
        return false;
    }
    *index = std::clamp(*index, 0, static_cast<int>(items.size()) - 1);
    return ImGui::Combo(label, index, [](void* data, int item) -> const char* {
        const auto& values = *static_cast<const std::vector<std::string>*>(data);
        if (item < 0 || item >= static_cast<int>(values.size())) return "";
        return values[static_cast<size_t>(item)].c_str();
    }, const_cast<std::vector<std::string>*>(&items), static_cast<int>(items.size()));
}

ImVec4 accentColor() {
    return ImVec4(0.10f, 0.62f, 1.0f, 1.0f);
}

struct StatusVisual {
    const char* text;
    ImVec4 color;
};

StatusVisual statusVisual(CaptureStatus status) {
    switch (status) {
        case CaptureStatus::Idle:
            return {"IDLE — TEST PATTERN", ImVec4(0.25f, 0.75f, 1.0f, 1.0f)};
        case CaptureStatus::Live:
            return {"LIVE", ImVec4(0.25f, 0.85f, 0.45f, 1.0f)};
        case CaptureStatus::NoSignal:
            return {"NO SIGNAL", ImVec4(1.0f, 0.35f, 0.35f, 1.0f)};
        case CaptureStatus::Waiting:
        default:
            return {"WAITING", ImVec4(1.0f, 0.72f, 0.20f, 1.0f)};
    }
}

void statusBadge(CaptureStatus status) {
    const StatusVisual visual = statusVisual(status);
    const float scale = ImGui::GetFontSize() / 18.0f;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const ImVec2 textSize = ImGui::CalcTextSize(visual.text);
    const ImVec2 size(textSize.x + 14.0f * scale, textSize.y + 8.0f * scale);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImVec4 fill(visual.color.x, visual.color.y, visual.color.z, 0.16f);
    const ImVec4 border(visual.color.x, visual.color.y, visual.color.z, 0.60f);
    drawList->AddRectFilled(start, ImVec2(start.x + size.x, start.y + size.y),
                            ImGui::ColorConvertFloat4ToU32(fill), 5.0f * scale);
    drawList->AddRect(start, ImVec2(start.x + size.x, start.y + size.y),
                      ImGui::ColorConvertFloat4ToU32(border), 5.0f * scale, 1.0f);
    ImGui::SetCursorScreenPos(ImVec2(start.x + 7.0f * scale, start.y + 4.0f * scale));
    ImGui::TextColored(visual.color, "%s", visual.text);
    ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + size.y + 4.0f * scale));
}

void sectionLabel(const char* label) {
    const ImVec4 accent = accentColor();
    const float scale = ImGui::GetFontSize() / 18.0f;
    ImGui::TextColored(accent, "%s", label);
    const ImVec2 lineStart = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(
        lineStart,
        ImVec2(lineStart.x + ImGui::GetContentRegionAvail().x, lineStart.y),
        ImGui::ColorConvertFloat4ToU32(ImVec4(accent.x, accent.y, accent.z, 0.28f)),
        1.0f);
    ImGui::Dummy(ImVec2(0.0f, 5.0f * scale));
}

void animatedLine(float width, ImVec4 color) {
    const float scale = ImGui::GetFontSize() / 18.0f;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float height = 4.0f * scale;
    const float segment = width * 0.30f;
    const float travel = width - segment;
    const float offset = (0.5f + 0.5f * std::sin(ImGui::GetTime() * 2.2f)) * travel;
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(
        start, ImVec2(start.x + width, start.y + height),
        ImGui::ColorConvertFloat4ToU32(ImVec4(color.x, color.y, color.z, 0.16f)),
        height * 0.5f);
    drawList->AddRectFilled(
        ImVec2(start.x + offset, start.y),
        ImVec2(start.x + offset + segment, start.y + height),
        ImGui::ColorConvertFloat4ToU32(ImVec4(color.x, color.y, color.z, 0.95f)),
        height * 0.5f);
    ImGui::Dummy(ImVec2(width, height + 5.0f * scale));
}

void keyHint(const char* key, const char* label) {
    const float scale = ImGui::GetFontSize() / 18.0f;
    const ImVec4 accent = accentColor();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const ImVec2 keySize = ImGui::CalcTextSize(key);
    const float boxWidth = keySize.x + 10.0f * scale;
    const float boxHeight = ImGui::GetFontSize() + 6.0f * scale;
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(
        start, ImVec2(start.x + boxWidth, start.y + boxHeight),
        ImGui::ColorConvertFloat4ToU32(ImVec4(accent.x, accent.y, accent.z, 0.20f)),
        5.0f * scale);
    drawList->AddRect(
        start, ImVec2(start.x + boxWidth, start.y + boxHeight),
        ImGui::ColorConvertFloat4ToU32(ImVec4(accent.x, accent.y, accent.z, 0.55f)),
        5.0f * scale, 1.0f);
    ImGui::SetCursorScreenPos(ImVec2(start.x + 5.0f * scale, start.y + 3.0f * scale));
    ImGui::TextColored(accent, "%s", key);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", label);
    const float endX = ImGui::GetCursorScreenPos().x;
    ImGui::SetCursorScreenPos(ImVec2(endX + 6.0f * scale, start.y));
}

} // namespace

Ui::~Ui() {
    shutdown();
}

void Ui::init(float scale) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    const std::string uiFont = fontPath("Inter.ttf");
    const std::string monoFont = fontPath("JetBrainsMono-Regular.ttf");

    if (!io.Fonts->AddFontFromFileTTF(uiFont.c_str(), 18.0f * scale)) {
        io.Fonts->AddFontFromFileTTF(
            ULTRACAP_SOURCE_DIR "/assets/fonts/Inter.ttf", 18.0f * scale);
    }
    if (io.Fonts->Fonts.empty() || !io.Fonts->Fonts[0]) {
        io.Fonts->AddFontFromFileTTF("/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
                                     18.0f * scale);
    }
    m_mono = loadFont(16.0f * scale, {
        monoFont.c_str(),
        ULTRACAP_SOURCE_DIR "/assets/fonts/JetBrainsMono-Regular.ttf",
        "/usr/share/fonts/Adwaita/AdwaitaMono-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
    });
    if (!m_mono) {
        m_mono = io.Fonts->Fonts.empty() ? nullptr : io.Fonts->Fonts[0];
    }
    if (io.Fonts->Fonts.empty()) {
        io.Fonts->AddFontDefault();
        m_mono = io.Fonts->Fonts[0];
    }

    ImGuiStyle& style = ImGui::GetStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowRounding = 14.0f;
    style.ChildRounding = 10.0f;
    style.FrameRounding = 8.0f;
    style.PopupRounding = 10.0f;
    style.TabRounding = 8.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding = 6.0f;
    style.WindowPadding = ImVec2(18.0f * scale, 16.0f * scale);
    style.FramePadding = ImVec2(10.0f * scale, 7.0f * scale);
    style.ItemSpacing = ImVec2(9.0f * scale, 9.0f * scale);
    style.ItemInnerSpacing = ImVec2(6.0f * scale, 5.0f * scale);
    style.WindowBorderSize = 1.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.WindowTitleAlign = ImVec2(0.02f, 0.5f);
    style.Alpha = 1.0f;

    const ImVec4 accent = accentColor();
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.060f, 0.075f, 0.94f);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0.075f, 0.082f, 0.102f, 0.88f);
    style.Colors[ImGuiCol_PopupBg] = ImVec4(0.065f, 0.072f, 0.090f, 0.98f);
    style.Colors[ImGuiCol_Border] = ImVec4(1.0f, 1.0f, 1.0f, 0.10f);
    style.Colors[ImGuiCol_Separator] = ImVec4(1.0f, 1.0f, 1.0f, 0.07f);
    style.Colors[ImGuiCol_FrameBg] = ImVec4(0.115f, 0.125f, 0.155f, 1.0f);
    style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.155f, 0.175f, 0.220f, 1.0f);
    style.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.185f, 0.220f, 0.285f, 1.0f);
    style.Colors[ImGuiCol_TitleBg] = ImVec4(0.050f, 0.055f, 0.070f, 1.0f);
    style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.070f, 0.080f, 0.105f, 1.0f);
    style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.045f, 0.050f, 0.065f, 0.8f);
    style.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.200f, 0.220f, 0.270f, 1.0f);
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.260f, 0.300f, 0.370f, 1.0f);
    style.Colors[ImGuiCol_ScrollbarGrabActive] = accent;
    style.Colors[ImGuiCol_Button] = ImVec4(accent.x * 0.32f, accent.y * 0.32f, accent.z * 0.32f, 1.0f);
    style.Colors[ImGuiCol_ButtonHovered] = ImVec4(accent.x * 0.52f, accent.y * 0.52f, accent.z * 0.52f, 1.0f);
    style.Colors[ImGuiCol_ButtonActive] = accent;
    style.Colors[ImGuiCol_CheckMark] = accent;
    style.Colors[ImGuiCol_SliderGrab] = accent;
    style.Colors[ImGuiCol_SliderGrabActive] = accent;
    style.Colors[ImGuiCol_Tab] = ImVec4(0.100f, 0.110f, 0.140f, 0.9f);
    style.Colors[ImGuiCol_TabHovered] = ImVec4(accent.x * 0.6f, accent.y * 0.6f, accent.z * 0.6f, 1.0f);
    style.Colors[ImGuiCol_TabActive] = accent;
    style.Colors[ImGuiCol_TabSelected] = accent;
    style.Colors[ImGuiCol_TabUnfocused] = ImVec4(0.080f, 0.090f, 0.115f, 0.9f);
    style.Colors[ImGuiCol_TabUnfocusedActive] = ImVec4(0.140f, 0.165f, 0.215f, 1.0f);
    style.Colors[ImGuiCol_Header] = ImVec4(accent.x * 0.26f, accent.y * 0.26f, accent.z * 0.26f, 1.0f);
    style.Colors[ImGuiCol_HeaderHovered] = ImVec4(accent.x * 0.42f, accent.y * 0.42f, accent.z * 0.42f, 1.0f);
    style.Colors[ImGuiCol_HeaderActive] = accent;
    style.Colors[ImGuiCol_PlotLines] = accent;
    style.Colors[ImGuiCol_PlotLinesHovered] = accent;
    style.Colors[ImGuiCol_Text] = ImVec4(0.96f, 0.96f, 0.98f, 1.0f);
    style.Colors[ImGuiCol_TextDisabled] = ImVec4(0.56f, 0.58f, 0.65f, 1.0f);
}

void Ui::shutdown() {
    m_mono = nullptr;
}

void Ui::beginFrame() {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

ImDrawData* Ui::endFrame() {
    ImGui::Render();
    return ImGui::GetDrawData();
}

void Ui::draw(Config& config,
              const StatsSnapshot& stats,
              const std::vector<DeviceInfo>& devices,
              const std::vector<VideoModeInfo>& modes,
              const std::vector<std::string>& displays,
              const AudioPassthrough& audio,
              CaptureStatus status,
              const std::string& statusDetail,
              const std::string& errorMessage) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const bool firstRunVisible = config.firstRun && m_firstRunVisible && !m_settingsOpen &&
                                 status != CaptureStatus::Idle;
    const bool dimBackground = status != CaptureStatus::Idle && status != CaptureStatus::Live &&
                               (m_settingsOpen || firstRunVisible ||
                                status == CaptureStatus::Waiting ||
                                status == CaptureStatus::NoSignal);
    if (dimBackground) {
        const ImVec2 minimum = viewport->WorkPos;
        const ImVec2 maximum(viewport->WorkPos.x + viewport->WorkSize.x,
                             viewport->WorkPos.y + viewport->WorkSize.y);
        ImGui::GetBackgroundDrawList()->AddRectFilled(
            minimum, maximum, m_settingsOpen ? IM_COL32(2, 3, 6, 118) : IM_COL32(2, 3, 6, 72));
    }

    if (status == CaptureStatus::Waiting) {
        drawWaiting(statusDetail);
    } else if (status == CaptureStatus::NoSignal) {
        drawNoSignal();
    }
    if (m_statsOpen) drawStats(stats, status);
    if (firstRunVisible) {
        drawFirstRun(config);
    }
    if (m_settingsOpen) {
        drawSettings(config, devices, modes, displays, audio, status, statusDetail,
                     errorMessage);
    }
}

void Ui::drawStats(const StatsSnapshot& stats, CaptureStatus status) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float scale = ImGui::GetFontSize() / 18.0f;
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 14.0f * scale,
               viewport->WorkPos.y + 14.0f * scale),
        ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.90f);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_AlwaysAutoResize;
    if (!ImGui::Begin("Stats", nullptr, flags)) {
        ImGui::End();
        return;
    }

    if (m_mono) ImGui::PushFont(m_mono);
    ImGui::TextColored(accentColor(), "PERFORMANCE");
    ImGui::SameLine();
    statusBadge(status);
    ImGui::Separator();

    ImGui::TextColored(accentColor(), "%.0f", stats.fps);
    ImGui::SameLine();
    ImGui::TextDisabled("FPS");

    const ImVec4 good(0.25f, 0.85f, 0.45f, 1.0f);
    const ImVec4 warn(1.0f, 0.72f, 0.20f, 1.0f);
    const ImVec4 bad(1.0f, 0.32f, 0.32f, 1.0f);
    const ImVec4 latencyColor = stats.captureMs < 16.0 ? good :
                                stats.captureMs < 33.0 ? warn : bad;
    ImGui::TextColored(latencyColor, "%.1f ms", stats.captureMs);
    ImGui::SameLine();
    ImGui::TextDisabled("capture→ready");

    const float ratio = static_cast<float>(std::clamp(stats.captureMs / 33.0, 0.0, 1.0));
    const ImVec2 barStart = ImGui::GetCursorScreenPos();
    const float barWidth = 190.0f * scale;
    const float barHeight = 5.0f * scale;
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(
        barStart, ImVec2(barStart.x + barWidth, barStart.y + barHeight),
        ImGui::ColorConvertFloat4ToU32(ImVec4(latencyColor.x, latencyColor.y,
                                              latencyColor.z, 0.16f)),
        barHeight * 0.5f);
    drawList->AddRectFilled(
        barStart, ImVec2(barStart.x + barWidth * ratio, barStart.y + barHeight),
        ImGui::ColorConvertFloat4ToU32(latencyColor), barHeight * 0.5f);
    ImGui::Dummy(ImVec2(barWidth, barHeight + 4.0f * scale));

    ImGui::TextDisabled("min %.1f   p99 %.1f", stats.captureMinMs, stats.captureP99Ms);
    ImGui::Text("device drops  %llu", static_cast<unsigned long long>(stats.deviceDrops));
    ImGui::Text("stale drops   %llu", static_cast<unsigned long long>(stats.staleDrops));
    ImGui::Separator();
    sectionLabel("CAPTURE → READY TIMELINE");
    const Rolling* historyPtr = stats.captureHistory;
    const int count = historyPtr ? static_cast<int>(historyPtr->count()) : 0;
    if (count > 0 && historyPtr) {
        const int offset = count == static_cast<int>(historyPtr->values().size())
                               ? static_cast<int>(historyPtr->position()) : 0;
        float maximum = 1.0f;
        std::vector<float> graph(static_cast<size_t>(count));
        for (size_t i = 0; i < historyPtr->count(); ++i) {
            graph[i] = static_cast<float>(historyPtr->values()[i]);
            maximum = std::max(maximum, graph[i]);
        }
        ImGui::PlotLines("##latency", graph.data(), count, offset, nullptr,
                         0.0f, maximum * 1.1f, ImVec2(190.0f * scale, 38.0f * scale));
    } else {
        ImGui::TextDisabled("waiting for samples…");
    }

    if (ImGui::TreeNode("Stages")) {
        const auto stage = [scale](const char* label, double milliseconds) {
            ImGui::TextDisabled("%s", label);
            ImGui::SameLine(118.0f * scale);
            ImGui::Text("%.2f ms", milliseconds);
            const float value = static_cast<float>(std::clamp(milliseconds / 16.0, 0.0, 1.0));
            ImGui::ProgressBar(value, ImVec2(190.0f * scale, 3.0f * scale), "");
        };
        stage("driver/USB", stats.driverMs);
        stage("CPU copy", stats.copyMs);
        stage("render", stats.renderMs);
        stage("→present", stats.presentMs);
        ImGui::TreePop();
    }
    if (m_mono) ImGui::PopFont();
    ImGui::End();
}

void Ui::drawSettings(Config& config,
                      const std::vector<DeviceInfo>& devices,
                      const std::vector<VideoModeInfo>& modes,
                      const std::vector<std::string>& displays,
                      const AudioPassthrough& audio,
                      CaptureStatus status,
                      const std::string& statusDetail,
                      const std::string& errorMessage) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float scale = ImGui::GetFontSize() / 18.0f;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(720.0f * scale, 0.0f), ImGuiCond_Appearing);
    if (!ImGui::Begin("ultracap settings", &m_settingsOpen,
                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize)) {
        ImGui::End();
        return;
    }

    sectionLabel("ULTRACAP / CONTROL");
    ImGui::TextDisabled("low-latency capture viewer");
    ImGui::Spacing();
    statusBadge(status);
    if (!statusDetail.empty()) {
        ImGui::TextDisabled("%s", statusDetail.c_str());
    }
    if (!errorMessage.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", errorMessage.c_str());
    }
    ImGui::Separator();

    if (ImGui::BeginTabBar("settings_tabs")) {
        if (ImGui::BeginTabItem("Video")) {
            sectionLabel("CAPTURE");
            std::vector<std::string> deviceNames{
                "None — idle test pattern only",
                "Auto — capture cards only",
            };
            for (const auto& device : devices) {
                deviceNames.push_back(device.name + "  (" + device.path + ")");
            }
            int deviceIndex = 1;
            if (config.videoDevice == "none") {
                deviceIndex = 0;
            } else if (!config.videoDevice.empty() && config.videoDevice != "auto") {
                for (size_t i = 0; i < devices.size(); ++i) {
                    if (!config.videoDeviceId.empty() && devices[i].id == config.videoDeviceId) {
                        deviceIndex = static_cast<int>(i) + 2;
                        break;
                    }
                    if (config.videoDeviceId.empty() &&
                        devices[i].path == config.videoDevice) {
                        deviceIndex = static_cast<int>(i) + 2;
                        break;
                    }
                }
            }
            if (combo("Capture device", deviceNames, &deviceIndex)) {
                if (deviceIndex == 0) {
                    config.videoDevice = "none";
                    config.videoDeviceId.clear();
                } else if (deviceIndex == 1) {
                    config.videoDevice = "auto";
                    config.videoDeviceId.clear();
                } else {
                    const size_t position = static_cast<size_t>(deviceIndex - 2);
                    config.videoDevice = devices[position].path;
                    config.videoDeviceId = devices[position].id;
                }
                config.fourcc = 0;
                config.width = 1920;
                config.height = 1080;
                config.fps = 60;
                if (onDevicesChanged) onDevicesChanged();
            }
            if ((status == CaptureStatus::Waiting || status == CaptureStatus::Idle) &&
                !devices.empty()) {
                if (ImGui::Button(deviceIndex >= 2 ? "Use this device" : "Use selection")) {
                    if (onApply) onApply();
                }
                ImGui::SameLine();
                ImGui::TextDisabled("or press Apply & restart");
            }
            ImGui::TextDisabled("Auto never selects webcams; choose one manually if needed.");

            std::vector<std::string> modeNames{"Auto (native formats only)"};
            for (const auto& mode : modes) {
                modeNames.push_back(fourccToString(mode.fourcc) + "  " + mode.label());
            }
            int modeIndex = 0;
            for (size_t i = 0; i < modes.size(); ++i) {
                const auto& mode = modes[i];
                if (!mode.fps.empty() && mode.fourcc == config.fourcc &&
                    static_cast<int>(mode.width) == config.width &&
                    static_cast<int>(mode.height) == config.height &&
                    static_cast<int>(mode.fps.front()) == config.fps) {
                    modeIndex = static_cast<int>(i) + 1;
                }
            }
            const int previousModeIndex = modeIndex;
            if (combo("Mode", modeNames, &modeIndex) && modeIndex != previousModeIndex) {
                if (modeIndex == 0) {
                    config.fourcc = 0;
                } else {
                    const size_t modePos = static_cast<size_t>(modeIndex) - 1;
                    if (modePos < modes.size()) {
                        const auto& selected = modes[modePos];
                        config.fourcc = selected.fourcc;
                        config.width = static_cast<int>(selected.width);
                        config.height = static_cast<int>(selected.height);
                        config.fps = static_cast<int>(selected.fps.front());
                    }
                }
            }
            if (!modes.empty() && config.fourcc != 0 && !isNativeFormat(config.fourcc)) {
                ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.2f, 1.0f),
                                   "Compressed format: extra decode latency. Prefer NV12/YUYV.");
            }

            sectionLabel("COLOR & TIMING");
            const char* matrixNames[] = {"BT.601", "BT.709"};
            const char* rangeNames[] = {"Limited", "Full"};
            int matrix = config.colorMatrix;
            int range = config.colorRange;
            if (ImGui::Combo("Color matrix", &matrix, matrixNames, 2)) config.colorMatrix = matrix;
            if (ImGui::Combo("Color range", &range, rangeNames, 2)) config.colorRange = range;

            ImGui::SliderInt("V4L2 buffers", &config.buffers, 2, 4);
            ImGui::TextDisabled("2 buffers = lowest latency; higher only if frames stall.");
            ImGui::BeginDisabled();
            ImGui::Button("Benchmark this card");
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("Mode benchmarking is planned for phase 2.");
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Display")) {
            sectionLabel("OUTPUT");
            ImGui::Checkbox("Fullscreen borderless", &config.fullscreen);
            std::vector<std::string> displayNames;
            for (size_t i = 0; i < displays.size(); ++i) {
                displayNames.push_back("Display " + std::to_string(i) + " — " + displays[i]);
            }
            int displayIndex = std::clamp(config.displayIndex, 0,
                                          std::max(0, static_cast<int>(displays.size()) - 1));
            if (combo("Display", displayNames, &displayIndex)) config.displayIndex = displayIndex;

            const char* presentNames[] = {"Auto (lowest available)", "Immediate", "Mailbox", "FIFO / VSync"};
            int presentMode = config.presentMode;
            if (ImGui::Combo("Present mode", &presentMode, presentNames, 4)) {
                config.presentMode = presentMode;
            }
            ImGui::Checkbox("Show stats (S)", &config.showStats);
            ImGui::TextDisabled("Wayland adds ~1-2 compositor frames regardless of present mode.");
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Audio")) {
            sectionLabel("CAPTURE AUDIO");
            ImGui::Checkbox("Audio passthrough", &config.audioEnabled);
            std::vector<std::string> inputs{"auto"};
            std::vector<std::string> outputs{"auto"};
            for (const auto& name : AudioPassthrough::devices(true)) inputs.push_back(name);
            for (const auto& name : AudioPassthrough::devices(false)) outputs.push_back(name);
            int inputIndex = 0;
            int outputIndex = 0;
            if (combo("Input device", inputs, &inputIndex)) config.audioInput = inputs[inputIndex];
            if (combo("Output device", outputs, &outputIndex)) config.audioOutput = outputs[outputIndex];
            ImGui::SliderFloat("Volume", &config.volume, 0.0f, 2.0f, "%.2f");
            ImGui::Checkbox("Mute (M)", &config.muted);
            ImGui::SliderInt("Delay offset", &config.audioDelayMs, 0, 300, "%d ms");
            ImGui::SliderInt("Buffer frames", &config.audioBufferFrames, 128, 2048);
            ImGui::TextDisabled("Buffered now: %d ms", audio.bufferedMs());
            ImGui::TextDisabled("Input: capture card USB audio. Control the source with its own device.");
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::Separator();
    const ImVec4 accent = accentColor();
    ImGui::PushStyleColor(ImGuiCol_Button, accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          ImVec4(accent.x * 1.15f, accent.y * 1.10f, accent.z, 1.0f));
    if (ImGui::Button("Apply & restart", ImVec2(160.0f * scale, 0.0f))) {
        if (onApply) onApply();
        config.save();
    }
    ImGui::PopStyleColor(2);
    ImGui::SameLine();
    if (ImGui::Button("Reinitialize devices")) {
        if (onReinitialize) onReinitialize();
    }
    ImGui::Spacing();
    keyHint("F1", "settings");
    keyHint("S", "stats");
    keyHint("F", "fullscreen");
    keyHint("M", "mute");
    keyHint("Q", "quit");
    ImGui::End();
}

void Ui::drawFirstRun(Config& config) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float scale = ImGui::GetFontSize() / 18.0f;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + 28.0f * scale),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.0f));
    if (!ImGui::Begin("Quick setup", &m_firstRunVisible,
                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    sectionLabel("BEFORE YOU START");
    ImGui::BulletText("Connect the source device to the capture card HDMI input");
    ImGui::BulletText("Disable HDCP on the source device if required");
    ImGui::BulletText("Set the source output to a supported resolution / color format");
    ImGui::BulletText("Plug the capture card into a USB 3 port");
    ImGui::BulletText("Control the source with its own controller or remote");
    if (ImGui::Button("Got it")) {
        config.firstRun = false;
        m_firstRunVisible = false;
        config.save();
    }
    ImGui::End();
}

void Ui::drawWaiting(const std::string& detail) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float scale = ImGui::GetFontSize() / 18.0f;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.84f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_AlwaysAutoResize;
    ImGui::Begin("Waiting for capture card", nullptr, flags);
    sectionLabel("WAITING FOR CAPTURE CARD");
    ImGui::TextDisabled("%s", detail.empty() ? "Plug in the capture card to start playback."
                                             : detail.c_str());
    ImGui::Spacing();
    animatedLine(240.0f * scale, accentColor());
    ImGui::Separator();
    ImGui::BulletText("Plug the capture card into a USB 3 port");
    ImGui::BulletText("Connect the HDMI source to the capture card input");
    ImGui::BulletText("Disable HDCP on the source device if required");
    ImGui::BulletText("Set the source output to a supported resolution");
    ImGui::BulletText("Control the source with its own controller or remote");
    ImGui::Spacing();
    ImGui::TextDisabled("F1 opens settings at any time.");
    ImGui::End();
}

void Ui::drawNoSignal() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float scale = ImGui::GetFontSize() / 18.0f;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.82f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize;
    ImGui::Begin("No signal", nullptr, flags);
    const ImVec4 alert(1.0f, 0.35f, 0.35f, 1.0f);
    ImGui::TextColored(alert, "NO SIGNAL");
    ImGui::TextDisabled("Check the HDMI cable, source output settings, and HDCP");
    ImGui::Spacing();
    animatedLine(200.0f * scale, alert);
    ImGui::End();
}

} // namespace ultracap
