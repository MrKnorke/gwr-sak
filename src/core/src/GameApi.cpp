#include "GameApi.h"

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/PreGameContext.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/MemoryMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <format>
#include <gwr/I18n.h>

namespace gwr::core::game {

HWND WindowHandle()
{
    return GW::MemoryMgr::GetGWWindowHandle();
}

bool IsMapReady()
{
    return GW::Map::GetIsMapLoaded() && GW::Map::GetInstanceType() != GW::Constants::InstanceType::Loading &&
           GW::Agents::GetControlledCharacterId() != 0;
}

bool IsPreGame()
{
    return GW::GetPreGameContext() != nullptr;
}

bool IsPvP()
{
    const auto* info = GW::Map::GetMapInfo();
    return info && info->GetIsPvP();
}

bool GameplayAllowed()
{
    return IsMapReady() && !IsPvP();
}

bool InPreSearing()
{
    if (!IsMapReady()) return false;
    const auto* info = GW::Map::GetMapInfo(GW::Map::GetMapID());
    return info && info->region == GW::Region_Presearing;
}

uint32_t MapId()
{
    return static_cast<uint32_t>(GW::Map::GetMapID());
}

bool ShouldDrawOverlay()
{
    return GW::UI::GetIsUIDrawn() && !GW::UI::GetIsShiftScreenShot() && !GW::Map::GetIsInCinematic();
}

bool IsWorldMapShowing()
{
    return GW::UI::GetIsWorldMapShowing();
}

std::string StatusText()
{
    if (!IsMapReady()) return TR("Loading / character select");
    const auto type = GW::Map::GetInstanceType();
    const char* kind = type == GW::Constants::InstanceType::Outpost ? TR("Outpost") : TR("Explorable");
    return TRF("Map {} · {}{}", MapId(), kind, IsPvP() ? TR(" · PvP (gameplay modules paused)") : "");
}

}
