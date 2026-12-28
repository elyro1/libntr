#include "simulator/imgui/imgui.hpp"
#include "simulator/sim_gui.hpp"
#include "gui_internal.hpp"
#include "texture_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace SIM::GUI {
using G3::TextureInfo;

// Indexed by GXTexFmt. NONE never has a cache entry.
static const char *const formats[] = {
    "All formats", "A3I5", "PLTT4", "PLTT16", "PLTT256", "COMP4x4", "A5I3", "Direct"
};
static const char *const orders[] = { "Newest first", "Largest first", "Recently used" };

static void DrawTexture(const TextureInfo &texture, ImVec2 pos, ImVec2 size, int background)
{
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    const ImU32 dark = IM_COL32(29, 34, 43, 255);
    draw->AddRectFilled(pos, end, background == 2 ? IM_COL32_WHITE : dark);
    if (background == 0) {
        const float step = std::ceil(std::max(size.x, size.y) / 10);
        for (int row = 0; row * step < size.y; ++row) {
            for (float x = pos.x + (row % 2) * step; x < end.x; x += step * 2) {
                draw->AddRectFilled({x, pos.y + row * step},
                                    {std::min(end.x, x + step), std::min(end.y, pos.y + (row + 1) * step)},
                                    IM_COL32(51, 59, 71, 255));
            }
        }
    }

    const float scale = std::min(size.x / texture.width, size.y / texture.height);
    const float w = std::max(1.0f, std::floor(texture.width * scale));
    const float h = std::max(1.0f, std::floor(texture.height * scale));
    const float x = std::floor(pos.x + (size.x - w) / 2);
    const float y = std::floor(pos.y + (size.y - h) / 2);
    auto &io = ImGui::GetPlatformIO();
    draw->AddCallback(io.DrawCallback_SetSamplerNearest, nullptr);
    draw->AddImage((ImTextureID)texture.id, {x, y}, {x + w, y + h});
    draw->AddCallback(io.DrawCallback_SetSamplerLinear, nullptr);
}

static void TextureGrid(const std::vector<TextureInfo> &entries, u64 &selected)
{
    const float font = ImGui::GetFontSize();
    const auto gap = ImGui::GetStyle().ItemSpacing;
    const float width = ImGui::GetContentRegionAvail().x;
    const int columns = std::max(1, (int)((width + gap.x) / (6 * font + gap.x)));
    const float side = std::max(1.0f, std::floor((width + gap.x) / columns - gap.x));
    const float height = side + font + 4;
    ImGuiListClipper clipper;
    clipper.Begin(((int)entries.size() + columns - 1) / columns, height + gap.y);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            for (int col = 0; col < columns; ++col) {
                const int index = row * columns + col;
                if (index >= (int)entries.size()) break;
                const auto &entry = entries[index];
                if (col) ImGui::SameLine();
                ImGui::PushID((int)entry.serial);
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                if (ImGui::InvisibleButton("Texture", {side, height}, ImGuiButtonFlags_EnableNav))
                    selected = entry.serial;
                const bool hover = ImGui::IsItemHovered();
                DrawTexture(entry, pos, {side, side}, 0);
                auto *draw = ImGui::GetWindowDrawList();
                if (selected == entry.serial || hover || ImGui::IsItemFocused()) {
                    const auto color = selected == entry.serial ? ImGuiCol_CheckMark : ImGuiCol_Text;
                    draw->AddRect(pos, {pos.x + side, pos.y + side}, ImGui::GetColorU32(color), 0.0f, 2.0f);
                }
                char label[32];
                std::snprintf(label, sizeof(label), "%ux%u", entry.width, entry.height);
                const float offset = (side - ImGui::CalcTextSize(label).x) / 2;
                draw->AddText({pos.x + offset, pos.y + side + 4}, ImGui::GetColorU32(ImGuiCol_Text), label);
                if (hover) ImGui::SetTooltip("%s   %s   GL #%u", label, formats[entry.format], entry.id);
                ImGui::PopID();
            }
        }
    }
}

static void TextureDetails(const TextureInfo &entry)
{
    static int background;
    ImGui::TextWrapped("%ux%u   %s   GL #%u", entry.width, entry.height, formats[entry.format], entry.id);
    const float width = ImGui::GetContentRegionAvail().x;
    const float available = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing()
                            - 4 * ImGui::GetTextLineHeightWithSpacing();
    const float height = std::min(width, std::max(8 * ImGui::GetFontSize(), available));
    DrawTexture(entry, ImGui::GetCursorScreenPos(), {width, height}, background);
    ImGui::Dummy({width, height});
    ImGui::SetNextItemWidth(-1);
    ImGui::Combo("##Background", &background, "Checkerboard\0Dark background\0White background\0");
    ImGui::TextWrapped("GPU %.2f KiB    Source %.2f KiB", entry.width * entry.height * 4 / 1024.0,
                       (entry.sourceBytes + entry.paletteBytes) / 1024.0);
    ImGui::TextDisabled("Data CRC32     %08X", (unsigned)(entry.key >> 32));
    if (entry.paletteBytes) ImGui::TextDisabled("Palette CRC32  %08X", (unsigned)entry.key);
}

bool TextureCacheViewer()
{
    static int format, order;
    static u64 selected;
    static std::vector<TextureInfo> entries;
    G3::InspectTextures(entries);
    const size_t total = entries.size();
    u64 gpuBytes = 0;
    for (const auto &entry : entries) gpuBytes += entry.width * entry.height * 4;

    const auto *view = ImGui::GetMainViewport();
    const float font = ImGui::GetFontSize();
    ImGui::GetBackgroundDrawList()->AddRectFilled(view->WorkPos,
        {view->WorkPos.x + view->WorkSize.x, view->WorkPos.y + view->WorkSize.y}, IM_COL32(0, 0, 0, 115));
    ImGui::SetNextWindowPos(view->GetWorkCenter(), ImGuiCond_Always, {.5f, .5f});
    ImGui::SetNextWindowSize({std::min(view->WorkSize.x * .96f, 78 * font),
                              std::min(view->WorkSize.y * .94f, 50 * font)});
    ImGui::Begin("3D texture cache", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);
    const bool back = ImGui::Button("< Back");
    ImGui::SameLine();
    ImGui::Text("3D texture cache");
    const float width = ImGui::GetContentRegionAvail().x;
    const bool narrow = width < font * 31;
    if (!narrow) ImGui::SameLine();
    ImGui::TextDisabled("%zu textures   %.2f MiB GPU", total, gpuBytes / 1048576.0);
    ImGui::SetNextItemWidth(narrow ? -1 : font * 12);
    bool reset = ImGui::Combo("##Format", &format, formats, IM_ARRAYSIZE(formats));
    if (!narrow) ImGui::SameLine();
    ImGui::SetNextItemWidth(narrow ? -1 : font * 13);
    reset |= ImGui::Combo("##Sort", &order, orders, IM_ARRAYSIZE(orders));

    if (format) {
        std::erase_if(entries, [](const auto &entry) { return entry.format != (unsigned)format; });
        if (width > 39 * font) {
            ImGui::SameLine();
            ImGui::TextDisabled("Showing %zu of %zu", entries.size(), total);
        }
    }
    std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) {
        if (order == 2) return a.lastUse > b.lastUse;
        if (order == 1 && a.width * a.height != b.width * b.height)
            return a.width * a.height > b.width * b.height;
        return a.serial > b.serial;
    });
    if (entries.empty()) {
        ImGui::TextWrapped(total ? "No textures match this format." : "No 3D textures cached yet.");
    } else {
        const auto findSelected = [] {
            return std::find_if(entries.begin(), entries.end(), [](const auto &t) { return t.serial == selected; });
        };
        if (findSelected() == entries.end()) selected = entries.front().serial;
        const float height = std::max(font * 10, ImGui::GetContentRegionAvail().y);
        const float gridWidth = narrow ? width : width * .62f;
        if (ImGui::BeginChild("Grid", {gridWidth, height}, ImGuiChildFlags_Borders)) {
            if (reset) ImGui::SetScrollY(0);
            TextureGrid(entries, selected);
        }
        ImGui::EndChild();
        if (!narrow) ImGui::SameLine();
        if (ImGui::BeginChild("Preview", {0, narrow ? font * 19 : height}, ImGuiChildFlags_Borders))
            TextureDetails(*findSelected());
        ImGui::EndChild();
    }
    ImGui::End();
    return !back;
}
}
