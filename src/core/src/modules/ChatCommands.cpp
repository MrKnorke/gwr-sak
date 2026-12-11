// Port of the most used GWToolbox++ ChatCommands (MIT). Every command is a normal
// Guild Wars slash command; /gwrhelp lists them.
#include "BuiltinModules.h"
#include "Core.h"
#include "ModuleManager.h"
#include "game/BuildLoader.h"
#include "game/GameText.h"
#include "game/GameUtil.h"
#include "game/Http.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/GameEntities/Friendslist.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/FriendListMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/MemoryMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/RenderMgr.h>

#include <imgui.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace chatcommands_impl {

struct ChatCommandsSettings {};

struct CommandDef {
    const wchar_t* name;
    const char* help;
};

constexpr std::array kCommands = {
    CommandDef{L"chest", "Open your Xunlai storage (outposts)."},
    CommandDef{L"xunlai", "Same as /chest."},
    CommandDef{L"deposit", "/deposit [amount] - gold into storage (all if no amount)."},
    CommandDef{L"withdraw", "/withdraw [amount] - gold from storage (all if no amount)."},
    CommandDef{L"dialog", "/dialog <id> - send an NPC dialog id, e.g. /dialog 0x84."},
    CommandDef{L"target", "/target nearest|enemy|ally|<model id>|<name part> - select a target."},
    CommandDef{L"tgt", "Same as /target."},
    CommandDef{L"dropbuff", "/dropbuff [skill id|all] - drop your maintained enchantments."},
    CommandDef{L"hm", "Switch to hard mode."},
    CommandDef{L"nm", "Switch to normal mode."},
    CommandDef{L"tick", "Toggle your party ready tick."},
    CommandDef{L"ff", "Same as /resign."},
    CommandDef{L"enter","Enter the mission or challenge of this outpost."},
    CommandDef{L"leave", "Leave your party."},
    CommandDef{L"load", "/load <template code> - load a skill template."},
    CommandDef{L"scwiki", "/scwiki <text> - search the Guild Wars Wiki."},
    CommandDef{L"resize", "/resize <width> <height> - resize the game window."},
    CommandDef{L"fps", "/fps <limit> - set the frame limit (0 = off)."},
    CommandDef{L"show", "/show <module> - show a GWR SAK widget or window."},
    CommandDef{L"hide", "/hide <module> - hide a GWR SAK widget or window."},
    CommandDef{L"age", "Show the time spent in this instance."},
    CommandDef{L"zoom", "/zoom <distance> - set the maximum camera distance (no value = default 900)."},
    CommandDef{L"fov", "/fov <degrees> - set the camera field of view (no value = show)."},
    CommandDef{L"camera", "/camera unlock|lock - free the camera from its limits."},
    CommandDef{L"fog", "/fog on|off - toggle the world fog."},
    CommandDef{L"flag", "/flag [all|1-7|clear] - flag your heroes at your position."},
    CommandDef{L"useskill", "/useskill <slot 1-8> - use a skill on your current target."},
    CommandDef{L"cancel", "Cancel your current action."},
    CommandDef{L"away", "Set your friend list status to away."},
    CommandDef{L"dnd", "Set your friend list status to do not disturb."},
    CommandDef{L"online", "Set your friend list status to online."},
    CommandDef{L"offline", "Set your friend list status to offline."},
    CommandDef{L"gwr", "Open GWR SAK settings, /gwr bar toggles the Ctrl+F12 bar."},
    CommandDef{L"gwrhelp", "List these commands."},
};

std::wstring Joined(int argc, const LPWSTR* argv, int from)
{
    std::wstring out;
    for (int i = from; i < argc; ++i) {
        if (!out.empty()) out += L' ';
        out += argv[i];
    }
    return out;
}

void Info(const std::string& message)
{
    GW::Chat::WriteChat(GW::Chat::CHANNEL_GWCA1, text::Widen(message).c_str(), L"GWR SAK");
}

bool ParseNumber(const wchar_t* s, uint32_t* out)
{
    try {
        *out = static_cast<uint32_t>(std::stoul(s, nullptr, 0));
        return true;
    }
    catch (...) {
        return false;
    }
}

const ModuleInfo* FindModule(const std::wstring& query)
{
    const auto q = text::ToLowerAscii(text::Narrow(query));
    for (const auto& m : Modules().Catalog()) {
        if (text::ToLowerAscii(m.id) == q || text::ToLowerAscii(m.name) == q) return &m;
    }
    for (const auto& m : Modules().Catalog()) {
        if (text::ToLowerAscii(m.name).find(q) != std::string::npos) return &m;
    }
    return nullptr;
}

void Target(const std::wstring& arg)
{
    const auto* me = GW::Agents::GetControlledCharacter();
    const auto* agents = GW::Agents::GetAgentArray();
    if (!me || !agents) return;
    const auto lower = text::ToLowerAscii(text::Narrow(arg));
    uint32_t model = 0;
    const bool by_model = !lower.empty() && std::isdigit(static_cast<unsigned char>(lower[0])) && ParseNumber(arg.c_str(), &model);
    const GW::Agent* best = nullptr;
    float best_d = 0;
    for (const GW::Agent* a : *agents) {
        const auto* l = a ? a->GetAsAgentLiving() : nullptr;
        if (!l || a == me || l->GetIsDead()) continue;
        bool match;
        if (lower.empty() || lower == "nearest" || lower == "enemy") match = l->allegiance == GW::Constants::Allegiance::Enemy;
        else if (lower == "ally") match = l->allegiance == GW::Constants::Allegiance::Ally_NonAttackable;
        else if (by_model) match = l->player_number == model;
        else match = text::ToLowerAscii(game_text::AgentName(a->agent_id)).find(lower) != std::string::npos;
        if (!match) continue;
        const float d = game_util::Distance(me->pos.x, me->pos.y, a->pos.x, a->pos.y);
        if (!best || d < best_d) {
            best = a;
            best_d = d;
        }
    }
    if (!best) {
        Info(TR("No matching target nearby"));
        return;
    }
    const auto id = best->agent_id;
    GW::GameThread::Enqueue([id] { GW::Agents::ChangeTarget(id); });
}

void __cdecl OnCommand(GW::HookStatus*, const wchar_t* cmd_in, int argc, const LPWSTR* argv)
{
    const std::wstring cmd = argc > 0 ? argv[0] : (cmd_in ? cmd_in : L"");
    const std::wstring arg1 = argc > 1 ? argv[1] : L"";
    uint32_t number = 0;

    if (cmd == L"chest" || cmd == L"xunlai") {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) return Info(TR("Xunlai storage only opens in outposts"));
        GW::GameThread::Enqueue([] { GW::Items::OpenXunlaiWindow(); });
    }
    else if (cmd == L"deposit") {
        const uint32_t amount = ParseNumber(arg1.c_str(), &number) ? number : 0;
        GW::GameThread::Enqueue([amount] { GW::Items::DepositGold(amount); });
    }
    else if (cmd == L"withdraw") {
        const uint32_t amount = ParseNumber(arg1.c_str(), &number) ? number : 0;
        GW::GameThread::Enqueue([amount] { GW::Items::WithdrawGold(amount); });
    }
    else if (cmd == L"dialog") {
        if (!ParseNumber(arg1.c_str(), &number)) return Info(TR("Usage: /dialog <id>"));
        GW::GameThread::Enqueue([number] { GW::Agents::SendDialog(number); });
    }
    else if (cmd == L"target" || cmd == L"tgt") {
        Target(Joined(argc, argv, 1));
    }
    else if (cmd == L"dropbuff") {
        const bool all = arg1.empty() || arg1 == L"all";
        if (!all && !ParseNumber(arg1.c_str(), &number)) return Info(TR("Usage: /dropbuff [skill id|all]"));
        const auto* buffs = GW::Effects::GetPlayerBuffs();
        if (!buffs) return;
        for (const auto& b : *buffs) {
            if (!all && static_cast<uint32_t>(b.skill_id) != number) continue;
            const auto id = b.buff_id;
            GW::GameThread::Enqueue([id] { GW::Effects::DropBuff(id); });
        }
    }
    else if (cmd == L"hm" || cmd == L"nm") {
        const bool hard = cmd == L"hm";
        GW::GameThread::Enqueue([hard] { GW::PartyMgr::SetHardMode(hard); });
    }
    else if (cmd == L"tick") {
        GW::GameThread::Enqueue([] { GW::PartyMgr::Tick(!GW::PartyMgr::GetIsPlayerTicked()); });
    }
    else if (cmd == L"ff") {
        game_util::QueueChat('/', L"resign");
    }
    else if (cmd == L"enter") {
        GW::GameThread::Enqueue([] { GW::Map::EnterChallenge(); });
    }
    else if (cmd == L"leave") {
        GW::GameThread::Enqueue([] { GW::PartyMgr::LeaveParty(); });
    }
    else if (cmd == L"load") {
        std::string name, code;
        if (!build_loader::ParseChatBuild(text::Narrow(Joined(argc, argv, 1)), &name, &code)) return Info(TR("Usage: /load <template code>"));
        build_loader::LoadPlayer(code);
    }
    else if (cmd == L"scwiki") {
        const auto term = text::Narrow(Joined(argc, argv, 1));
        const auto url = term.empty() ? std::string("https://wiki.guildwars.com") : "https://wiki.guildwars.com/wiki/?search=" + http::UrlEncode(term, '+');
        ShellExecuteW(nullptr, L"open", text::Widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    else if (cmd == L"resize") {
        uint32_t w = 0, h = 0;
        if (argc < 3 || !ParseNumber(argv[1], &w) || !ParseNumber(argv[2], &h) || w < 640 || h < 480) return Info(TR("Usage: /resize <width> <height> (at least 640 480)"));
        if (const HWND hwnd = GW::MemoryMgr::GetGWWindowHandle()) {
            SetWindowPos(hwnd, nullptr, 0, 0, static_cast<int>(w), static_cast<int>(h), SWP_NOMOVE | SWP_NOZORDER);
        }
    }
    else if (cmd == L"fps") {
        if (!ParseNumber(arg1.c_str(), &number)) return Info(TRF("Frame limit: {}", GW::Render::GetFrameLimit()));
        GW::Render::SetFrameLimit(number);
    }
    else if (cmd == L"show" || cmd == L"hide") {
        const auto* m = FindModule(Joined(argc, argv, 1));
        if (!m) return Info(TR("Unknown module. Names are shown in the GWR SAK settings."));
        auto& modules = Modules();
        auto& state = modules.GetProfile().modules[m->id];
        if (cmd == L"show") state.enabled = true;
        state.visible = cmd == L"show";
        modules.MarkProfileDirty();
        modules.ApplyProfile();
    }
    else if (cmd == L"age") {
        const uint32_t ms = GW::Map::GetInstanceTime();
        const uint32_t s = ms / 1000;
        Info(TRF("Instance time: {:02}:{:02}:{:02}", s / 3600, (s / 60) % 60, s % 60));
    }
    else if (cmd == L"zoom") {
        const float dist = ParseNumber(arg1.c_str(), &number) ? static_cast<float>(number) : 900.f;
        GW::GameThread::Enqueue([dist] { GW::CameraMgr::SetMaxDist(dist); });
    }
    else if (cmd == L"fov") {
        if (!arg1.empty()) {
            try {
                const float deg = std::stof(arg1);
                GW::GameThread::Enqueue([deg] { GW::CameraMgr::SetFieldOfView(deg * 3.14159265f / 180.f); });
            }
            catch (...) {
                return Info(TR("Usage: /fov <degrees>"));
            }
        }
        else Info(TRF("Field of view: {:.1f}", GW::CameraMgr::GetFieldOfView() * 180.f / 3.14159265f));
    }
    else if (cmd == L"camera") {
        if (arg1 != L"unlock" && arg1 != L"lock") return Info(TR("Usage: /camera unlock|lock"));
        const bool unlock = arg1 == L"unlock";
        GW::GameThread::Enqueue([unlock] { GW::CameraMgr::UnlockCam(unlock); });
    }
    else if (cmd == L"fog") {
        if (arg1 != L"on" && arg1 != L"off") return Info(TR("Usage: /fog on|off"));
        const bool on = arg1 == L"on";
        GW::GameThread::Enqueue([on] { GW::CameraMgr::SetFog(on); });
    }
    else if (cmd == L"flag") {
        const auto* me = GW::Agents::GetControlledCharacter();
        if (!me) return;
        const GW::GamePos pos(me->pos.x, me->pos.y, 0);
        if (arg1 == L"clear") {
            GW::GameThread::Enqueue([] { GW::PartyMgr::UnflagAll(); });
        }
        else if (arg1.empty() || arg1 == L"all") {
            GW::GameThread::Enqueue([pos] { GW::PartyMgr::FlagAll(pos); });
        }
        else if (ParseNumber(arg1.c_str(), &number) && number >= 1 && number <= 7) {
            GW::GameThread::Enqueue([pos, number] { GW::PartyMgr::FlagHero(number, pos); });
        }
        else return Info(TR("Usage: /flag [all|1-7|clear]"));
    }
    else if (cmd == L"useskill") {
        if (!ParseNumber(arg1.c_str(), &number) || number < 1 || number > 8) return Info(TR("Usage: /useskill <slot 1-8>"));
        const uint32_t target = GW::Agents::GetTargetId();
        GW::GameThread::Enqueue([number, target] { GW::SkillbarMgr::UseSkill(number - 1, target); });
    }
    else if (cmd == L"cancel") {
        GW::GameThread::Enqueue([] { GW::UI::Keypress(GW::UI::ControlAction_CancelAction); });
    }
    else if (cmd == L"away" || cmd == L"dnd" || cmd == L"online" || cmd == L"offline") {
        const auto status = cmd == L"away"      ? GW::FriendStatus::Away
                            : cmd == L"dnd"     ? GW::FriendStatus::DND
                            : cmd == L"online"  ? GW::FriendStatus::Online
                                                : GW::FriendStatus::Offline;
        GW::GameThread::Enqueue([status] { GW::FriendListMgr::SetFriendListStatus(status); });
    }
    else if (cmd == L"gwr") {
        if (arg1 == L"bar") ToggleBar();
        else OpenSettings();
    }
    else if (cmd == L"gwrhelp") {
        for (const auto& c : kCommands) Info(std::format("/{} - {}", text::Narrow(c.name), TR(c.help)));
    }
}

class ChatCommands final : public sdk::ModuleBase<ChatCommandsSettings> {
public:
    ChatCommands() : ModuleBase("chat_commands") {}

    void __cdecl Initialize() override
    {
        for (const auto& c : kCommands) GW::Chat::CreateCommand(&entry_, c.name, OnCommand);
    }

    void __cdecl Terminate() override { GW::Chat::DeleteCommand(&entry_); }

    void __cdecl DrawSettings() override
    {
        if (ImGui::BeginTable("##cmds", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            for (const auto& c : kCommands) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("/%s", text::Narrow(c.name).c_str());
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", TR(c.help));
            }
            ImGui::EndTable();
        }
        ImGui::TextDisabled(TR("Other modules add their own: /tp (Travel), /dmg (Damage), /ping (Latency), /zm /zb ... (Daily Quests), /trade (Trade)."));
    }

private:
    GW::HookEntry entry_;
};

}

sdk::IModule* CreateChatCommands()
{
    return new ChatCommands();
}

}
