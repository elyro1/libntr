#include "simulator/sim.h"
#include "simulator/sim_audio.h"
#include "simulator/sim_gui.hpp"
#include "simulator/imgui/imgui.hpp"
#include "gui_internal.hpp"
#include <algorithm>
#if defined(SDK_BUILD_LINUX) || defined(SDK_BUILD_WIN64)
#include "simulator/sim_layered_fs.h"
#include "simulator/sim_shader_packs.hpp"
#include "simulator/sim_ctrdg.h"
#endif

namespace SIM::GUI {
#if defined(SDK_BUILD_LINUX) || defined(SDK_BUILD_WIN64)
void ModsContents() {
    static auto mods = LayeredFS::Discover();
    static bool saveFailed;
    static bool createFailed;
    auto *config = SIM_GetConfigPtr();
    bool enabled = config->layeredFS;
    if (ImGui::Checkbox("Enable mods (LayeredFS)", &enabled)) {
        config->layeredFS = enabled;
        SIM_Config_SaveConfigFile(config);
    }
    const size_t count = LayeredFS::FileCount();
    ImGui::TextWrapped("Restart the game to apply changes. Found %zu replacement file%s at launch.",
                       count, count == 1 ? "" : "s");
    ImGui::SeparatorText("Load order");
    ImGui::TextWrapped("Put each mod in its own folder under mods/ beside the game. "
                       "If two mods replace the same file, the higher one wins.");
    if (ImGui::Button("Refresh folders")) {
        mods = LayeredFS::Discover();
        saveFailed = false;
        createFailed = false;
    }
    if (mods.empty()) {
        if (ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 22) ImGui::SameLine();
        if (ImGui::Button("Create mods folder")) {
            std::error_code error;
            std::filesystem::create_directory("mods", error);
            createFailed = bool(error);
            mods = LayeredFS::Discover();
        }
        if (createFailed) ImGui::TextWrapped("Could not create mods/. Check that the game folder is writable.");
        ImGui::TextWrapped("No mods found. Keep the original file path inside each mod folder, "
                           "for example mods/My Mod/graphic/pl_font.narc.");
        return;
    }
    bool changed = false;
    size_t swapAt = mods.size();
    if (ImGui::BeginTable("Mods", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Use", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight() * 1.5f);
        ImGui::TableSetupColumn("Folder", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Priority", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < mods.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextColumn();
            changed |= ImGui::Checkbox("##enabled", &mods[i].enabled);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", mods[i].name.c_str());
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(i == 0);
            if (ImGui::ArrowButton("Up", ImGuiDir_Up)) swapAt = i - 1;
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(i + 1 == mods.size());
            if (ImGui::ArrowButton("Down", ImGuiDir_Down)) swapAt = i;
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (swapAt + 1 < mods.size()) {
        std::swap(mods[swapAt], mods[swapAt + 1]);
        changed = true;
    }
    if (changed) saveFailed = !LayeredFS::Save(mods);
    if (saveFailed) ImGui::TextWrapped("Could not save mods.csv. Check that the game folder is writable.");
}
#endif

void GeneralContents() {
    auto *config = SIM_GetConfigPtr();
    bool changed = false;
    if (!BeginSettings("GeneralSettings")) return;
    bool fullscreen = config->fullScreen;
    SettingsRow("Window mode");
    int mode = fullscreen ? 0 : 1;
    if (ImGui::Combo("##WindowMode", &mode, "Fullscreen\0Windowed\0")) {
        fullscreen = mode == 0;
        if (SDL_SetWindowFullscreen(SIM_GetSDLWindow(), fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) == 0) {
            config->fullScreen = fullscreen;
            changed = true;
        }
    }
    SettingsRow("Menu scale");
    const char *scales[] = {"Auto", "100%", "125%", "150%", "175%", "200%"};
    int scale = config->menuScalePercent ? (config->menuScalePercent - 100) / 25 + 1 : 0;
    if (ImGui::Combo("##MenuScale", &scale, scales, 6)) {
        config->menuScalePercent = scale ? 100 + (scale - 1) * 25 : 0;
        changed = true;
    }
    SettingsRow("Master volume");
    int volume = config->masterVolume * 100 / 127;
    if (ImGui::SliderInt("##Volume", &volume, 0, 100, "%d%%")) {
        config->masterVolume = (volume * 127 + 50) / 100;
        SIM_Audio_SetMasterVolume(config->masterVolume);
        changed = true;
    }
#if defined(SDK_BUILD_LINUX) || defined(SDK_BUILD_WIN64)
    SettingsRow("GBA Slot-2");
    const float slotWidth = std::min(ImGui::GetIO().DisplaySize.x * .9f,
        std::max(ImGui::CalcItemWidth(), ImGui::GetFontSize() * 28));
    ImGui::SetNextWindowSizeConstraints(ImVec2(slotWidth, 0), ImVec2(slotWidth, ImGui::GetIO().DisplaySize.y * .8f));
    if (ImGui::BeginCombo("##Slot2", config->agbRom[0] ? config->agbRom : "Empty")) {
        ImGui::TextWrapped("Put the .gba ROM and matching 128 KiB .sav in the ctrdg folder next to the game. Restart to apply your selection.");
        ImGui::TextWrapped("Migration changes both saves and creates numbered backups.");
        ImGui::Separator();
        if (ImGui::Selectable("Empty", !config->agbRom[0])) {
            config->agbRom[0] = 0;
            changed = true;
        }
        auto roms = Slot2::Discover();
        if (roms.empty()) {
            ImGui::TextDisabled("No .gba files in ctrdg/");
            static bool createFailed;
            if (ImGui::Button("Create ctrdg folder")) {
                std::error_code error;
                std::filesystem::create_directory("ctrdg", error);
                createFailed = bool(error);
            }
            if (createFailed) ImGui::TextWrapped("Could not create ctrdg/. Check the game folder permissions.");
        }
        for (const auto &rom : roms) {
            if (ImGui::Selectable(rom.c_str(), rom == config->agbRom)) {
                SDL_strlcpy(config->agbRom, rom.c_str(), sizeof(config->agbRom));
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
#endif
    ImGui::EndTable();
    if (changed) SIM_Config_SaveConfigFile(config);
}

void DeveloperLayoutContents() {
    auto *config = SIM_GetConfigPtr();
    bool changed = false;
    ImGui::SeparatorText("Screen layout");
    if (!BeginSettings("ScreenLayoutSettings")) return;
    SettingsRow("Screen layout", "Single screen expands the overworld up to 21:9.");
    int layout = config->screenLayout;
    if (ImGui::Combo("##Layout", &layout, "Vertical\0Horizontal\0Large screen\0Single screen / Widescreen\0")) {
        config->screenLayout = static_cast<SIM_config_screen_layout_type>(layout);
        changed = true;
    }
    if (layout != SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY) {
        SettingsRow("Swap screens");
        bool swap = config->swapScreens;
        if (ImGui::Checkbox("##Swap", &swap)) { config->swapScreens = swap; changed = true; }
    }
    ImGui::EndTable();
    if (changed) SIM_Config_SaveConfigFile(config);
}

void DiagnosticsContents() {
    auto *config = SIM_GetConfigPtr();
    bool changed = false;
    ImGui::SeparatorText("Diagnostics");
    if (!BeginSettings("DiagnosticsSettings")) return;
    SettingsRow("Write log.txt", "Copies the game's output into log.txt; the previous run's goes to log.prev.txt. "
        "Takes effect on the next start.");
    bool log = config->writeLogFile;
    if (ImGui::Checkbox("##WriteLog", &log)) { config->writeLogFile = log; changed = true; }
    SettingsRow("Crash reports", "Writes a stack trace and the game state to log.txt when the game crashes. "
        "Takes effect on the next start.");
    bool crash = config->crashHandler;
    if (ImGui::Checkbox("##CrashHandler", &crash)) { config->crashHandler = crash; changed = true; }
    SettingsRow("Stall reports", "Logs what the game is doing when no frame is shown for this long. "
        "Takes effect on the next start.");
    int stall = config->stallWatchdogSeconds;
    if (ImGui::SliderInt("##StallSeconds", &stall, 0, 30, stall ? "after %d s" : "Off")) {
        config->stallWatchdogSeconds = stall;
        changed = true;
    }
    ImGui::EndTable();
    if (changed) SIM_Config_SaveConfigFile(config);
}

#if defined(SDK_BUILD_LINUX) || defined(SDK_BUILD_WIN64)
static bool ShaderSettings(SIM_config_type *config) {
    bool changed = false;
    static bool createFailed;
    ImGui::SeparatorText("Shader packs");
    if (!BeginSettings("ShaderSettings")) return false;
    SettingsRow("Shader pack", "Put each trusted pack in its own folder under shaderpacks/ beside the game.");
    if (ImGui::BeginCombo("##ShaderPack", *config->shaderPack ? config->shaderPack : "Built-in")) {
        static std::vector<std::string> packs;
        if (ImGui::IsWindowAppearing()) packs = ShaderPacks::Discover();
        if (ImGui::Selectable("Built-in", !*config->shaderPack)) {
            config->shaderPack[0] = 0;
            changed = true;
        }
        ImGui::Separator();
        for (const auto &pack : packs) {
            ImGui::PushID(pack.c_str());
            if (ImGui::Selectable(pack.c_str(), pack == config->shaderPack)) {
                SDL_strlcpy(config->shaderPack, pack.c_str(), sizeof(config->shaderPack));
                changed = true;
            }
            ImGui::PopID();
        }
        if (packs.empty()) ImGui::TextDisabled("No packs found");
        ImGui::EndCombo();
    }
    if (ImGui::Button("Create example pack")) {
        std::string name;
        createFailed = !ShaderPacks::CreateExample(name);
        if (!createFailed) {
            SDL_strlcpy(config->shaderPack, name.c_str(), sizeof(config->shaderPack));
            changed = true;
        }
    }
    if (*config->shaderPack) {
        SettingsRow("Post-processing", "World keeps menus and sprites sharp. Screen includes the game UI.");
        int target = config->shaderFullScreen ? 1 : 0;
        if (ImGui::Combo("##ShaderTarget", &target, "3D world\0Whole screen\0")) {
            config->shaderFullScreen = target;
            changed = true;
        }
        SettingsRow("Live reload", "Save a file to preview edits. Resume if the 3D scene is paused.");
        bool live = config->shaderLiveReload;
        if (ImGui::Checkbox("##ShaderLive", &live)) {
            config->shaderLiveReload = live;
            changed = true;
        }
        if (ImGui::Button("Reload now")) ShaderPacks::RequestReload();
    }
    ImGui::EndTable();
    if (createFailed) ImGui::TextWrapped("Could not create the example in shaderpacks/. Check folder permissions.");
    if (!changed && !ShaderPacks::Error().empty()) {
        ImGui::TextWrapped("Using built-in shaders. %s", ShaderPacks::Error().c_str());
    }
    return changed;
}
#endif

void GraphicsTimingContents() {
    auto *config = SIM_GetConfigPtr();
    bool changed = false;
    if (!BeginSettings("GraphicsTimingSettings")) return;
    SettingsRow("Internal resolution");
    int resolution = config->internalResolutionScale;
    if (ImGui::SliderInt("##Resolution", &resolution, 1, 20, "%dx NDS"))
        SIM_SetInternalResolutionAfterRender(resolution);
    SettingsRow("VSync");
    int vsync = config->vsyncInterval;
    if (ImGui::Combo("##VSync", &vsync, "Off\0Every refresh\0Every second refresh\0")) {
        config->vsyncInterval = vsync;
        SDL_GL_SetSwapInterval(vsync);
        changed = true;
    }
    SettingsRow("Cap frame rate");
    bool cap = config->capFrameRate;
    if (ImGui::Checkbox("##Cap", &cap)) { config->capFrameRate = cap; changed = true; }
    ImGui::EndTable();
#if defined(SDK_BUILD_LINUX) || defined(SDK_BUILD_WIN64)
    changed |= ShaderSettings(config);
#endif
    if (changed) SIM_Config_SaveConfigFile(config);
}

void FastForwardRow() {
    auto *config = SIM_GetConfigPtr();
    SettingsRow("Fast-forward speed");
    float speed = config->fastForwardMultiplier;
    if (ImGui::SliderFloat("##FastForward", &speed, 1, 10, "%.2fx")) {
        config->fastForwardMultiplier = SIM_Config_ValidateFastForwardMultiplier(speed);
        SIM_Config_SaveConfigFile(config);
    }
}

void FastForwardContents() {
    if (!BeginSettings("FastForwardSettings")) return;
    FastForwardRow();
    ImGui::EndTable();
}
}
