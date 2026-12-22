#include "simulator/sim.h"
#include "simulator/sim_gui.hpp"
#include "simulator/sim_net.h"

#include "simulator/imgui/imgui.hpp"
#include "simulator/config/sim_config.h"

#include "gui_internal.hpp"

#include <SDL2/SDL.h>

namespace SIM::GUI {


static char sHostBuf[16] = {0};
static SIM_config_type * sConfig;


static const char * NetStateToString(SIM_Net_State_t state)
{
    switch(state) {
        default:
        case SIM_NET_STATE_UNINITIALIZED:
            return "Uninitialized";
        case SIM_NET_STATE_DISCONNECTED:
            return "Idle";
        case SIM_NET_STATE_SEARCHING:
            return "Looking for a player";
        case SIM_NET_STATE_CONNECTING:
            return "Connecting";
        case SIM_NET_STATE_HOST:
            return "Hosting";
        case SIM_NET_STATE_CLIENT:
            return "Client Connected";
    }
}

void AppNetInit() {
    sConfig = SIM_GetConfigPtr();
    SDL_strlcpy(sHostBuf, sConfig->netSettings.serverIp, sizeof(sHostBuf));
}

void AppNetContents() {

    auto &net = sConfig->netSettings;
    const bool active = SIM_Net_IsActive();
    static const char *modes[] = { "Automatic", "This PC only", "Manual", "Disabled" };
    const bool inRoom = SIM_Net_InRoom();
    ImGui::BeginDisabled(active || inRoom);
    if (ImGui::Combo("Connection", &net.mode, modes, IM_ARRAYSIZE(modes))) {
        SIM_Config_SaveConfigFile(sConfig);
    }
    ImGui::EndDisabled();
    if (net.mode == SIM_NET_AUTOMATIC || net.mode == SIM_NET_LOCAL) {
        ProjectPage(Page::Multiplayer);
        ImGui::TextWrapped("%s", net.mode == SIM_NET_LOCAL
            ? "Only games on this computer can connect."
            : "Games on this PC and the local network can connect while you are in the room.");
    } else if (net.mode == SIM_NET_MANUAL) {
        if (active) {
            ImGui::BeginDisabled(inRoom);
            if (ImGui::Button("Disconnect")) SIM_Net_Stop();
            ImGui::EndDisabled();
        } else {
            ImGui::InputText("Host IPv4", sHostBuf, sizeof(sHostBuf));
            if (ImGui::Button("Connect") && SIM_Net_StartClient(sHostBuf)) {
                SDL_strlcpy(net.serverIp, sHostBuf, sizeof(net.serverIp));
                SIM_Config_SaveConfigFile(sConfig);
            }
            ImGui::SameLine();
            if (ImGui::Button("Start host")) SIM_Net_StartHost();
        }
    }

    ImGui::SeparatorText("Session");
    ImGui::TextUnformatted(NetStateToString(SIM_Net_GetCurrentState()));
    if (const char *error = SIM_Net_GetError()) ImGui::TextWrapped("%s", error);
    if (active) {
        const auto *players = SIM_Net_GetPlayerList();
        for (int i = 0; i < SIM_NET_MAX_PLAYERS; ++i) {
            if (players[i].status == SIM_NET_PLAYERSTATUS_CLIENT || players[i].status == SIM_NET_PLAYERSTATUS_HOST) {
                ImGui::BulletText("%s%s", players[i].userName, i == SIM_Net_GetCurrentPlayerID() ? " (you)" : "");
            }
        }
        if (!ImGui::CollapsingHeader("Diagnostics")) return;
        if (ImGui::BeginTable("playersTable", 6, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_ScrollX, ImVec2(0, 0), ImGui::GetFontSize() * 32)) {
            ImGui::TableSetupColumn("ID", 0, 0.1f);
            ImGui::TableSetupColumn("Status", 0, 0.2f);
            ImGui::TableSetupColumn("Username", 0, 0.5f);
            ImGui::TableSetupColumn("AID", 0, 0.1f);
            ImGui::TableSetupColumn("MPState", 0, 0.2f);
            ImGui::TableSetupColumn("GGID", 0, 0.2f);
            ImGui::TableHeadersRow();

            const SIM_Net_Player_t* playerList = SIM_Net_GetPlayerList();
            for(size_t i=0; i< SIM_NET_MAX_PLAYERS; i++) {
                if (playerList[i].status == SIM_NET_PLAYERSTATUS_NONE) continue;
                ImGui::TableNextColumn();
                if(SIM_Net_GetCurrentPlayerID() == playerList[i].id) {
                    ImGui::Text("%d*", playerList[i].id);
                } else {
                    ImGui::Text("%d", playerList[i].id);
                }

                ImGui::TableNextColumn();
                const char * statusStr;
                switch(playerList[i].status) {
                    default:
                    case SIM_NET_PLAYERSTATUS_NONE:
                        statusStr = "None";
                        break;
                    case SIM_NET_PLAYERSTATUS_DISCONNECTED:
                        statusStr = "Disconnected";
                        break;
                    case SIM_NET_PLAYERSTATUS_CLIENT:
                        statusStr = "Client";
                        break;
                    case SIM_NET_PLAYERSTATUS_HOST:
                        statusStr = "Host";
                        break;
                }
                ImGui::Text(statusStr);

                ImGui::TableNextColumn();
                ImGui::Text("%s", playerList[i].userName);
                ImGui::TableNextColumn();
                ImGui::Text("%d", playerList[i].aid);
                ImGui::TableNextColumn();
                const char * mpStateStr = "Off";
                if(playerList[i].mpState == SIM_NET_MPSTATE_PARENT) {
                    mpStateStr = "Parent";
                } else if(playerList[i].mpState == SIM_NET_MPSTATE_CHILD) {
                    mpStateStr = "Child";
                }
                ImGui::Text(mpStateStr);
                ImGui::TableNextColumn();
                ImGui::Text("%d", playerList[i].ggid);
            }
            ImGui::EndTable();
        }
    }

}

}