#include "BuiltinModules.h"

#include "GameText.h"
#include "GameUtil.h"
#include "game/Http.h"

#include <gwr/Json.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/CharContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Quest.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/QuestMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui.h>

#include <atomic>
#include <charconv>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <gwr/I18n.h>
#include <Windows.h>

namespace gwr::core {

inline namespace info_impl {

struct InfoSettings {
    bool show_dialog = true;
    bool show_item = true;
    bool show_quest = true;
    bool show_resign_log = true;
    bool show_server = true;
    bool last_to_resign_warning = false;
    std::map<std::string, std::string> locations;  // server ip -> "City, Country"
};

constexpr uint64_t kRetryMs = 60'000;

struct IpapiCo {
    std::string city;
    std::string country_name;
    bool error = false;
};

struct IpwhoIs {
    bool success = false;
    std::string city;
    std::string country;
};

std::string JoinLocation(const std::string& city, const std::string& country)
{
    if (city.empty()) return country;
    if (country.empty()) return city;
    return city + ", " + country;
}

// Looks the address up; empty when neither service answered.
std::string Locate(const std::string& ip)
{
    const std::wstring wip(ip.begin(), ip.end());
    if (const auto r = http::Get(L"https://ipapi.co/" + wip + L"/json/"); r.ok) {
        IpapiCo geo;
        if (json::FromString(r.body, geo) && !geo.error) {
            if (auto s = JoinLocation(geo.city, geo.country_name); !s.empty()) return s;
        }
    }
    if (const auto r = http::Get(L"https://ipwho.is/" + wip); r.ok) {
        IpwhoIs geo;
        if (json::FromString(r.body, geo) && geo.success) return JoinLocation(geo.city, geo.country);
    }
    return {};
}

// CharContext::host holds the server's sockaddr (IPv4 in practice).
std::string CurrentServerIp()
{
    const GW::CharContext* c = GW::GetCharContext();
    if (!c) return {};
    uint16_t family = 0;
    std::memcpy(&family, c->host, sizeof(family));
    if (family == 2 /* AF_INET */) {
        const uint8_t* a = c->host + 4;
        if (!a[0] && !a[1] && !a[2] && !a[3]) return {};
        return std::format("{}.{}.{}.{}", a[0], a[1], a[2], a[3]);
    }
    if (family == 23 /* AF_INET6 */ && sizeof(c->host) >= 24) {
        const uint8_t* a = c->host + 8;
        std::string s;
        for (int i = 0; i < 16; i += 2) s += std::format("{}{:02x}{:02x}", i ? ":" : "", a[i], a[i + 1]);
        return s;
    }
    return {};
}

enum class ResignStatus { Unknown, NotInParty, Connected, Resigned };

struct MemberStatus {
    ResignStatus status = ResignStatus::Unknown;
    uint32_t timestamp = 0;  // instance time in ms
};

struct DialogButton {
    uint32_t dialog_id = 0;
    std::wstring message_enc;  // empty for links embedded in the body text
    std::string label;         // already decoded (embedded links only)
};

// "Name [Guild]" / "Name (2)" -> "Name": the resign chat line carries the bare name.
std::wstring SanitizePlayerName(std::wstring_view name)
{
    std::wstring out;
    wchar_t skip_until = 0;
    for (const wchar_t c : name) {
        if (skip_until) {
            if (c == skip_until) skip_until = 0;
            continue;
        }
        if (c == L'[' || c == L'(') {
            skip_until = c == L'[' ? L']' : L')';
            while (!out.empty() && out.back() == L' ') out.pop_back();
            continue;
        }
        out.push_back(c);
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}

std::string FormatInstanceTime(uint32_t ms)
{
    return std::format("{}:{:02}:{:02}.{:03}", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
}

class Info final : public sdk::ModuleBase<InfoSettings> {
public:
    Info() : ModuleBase("info") {}

    void __cdecl Initialize() override
    {
        s_instance = this;
        for (const auto msg : {GW::UI::UIMessage::kDialogBody, GW::UI::UIMessage::kDialogButton, GW::UI::UIMessage::kSendDialog}) {
            GW::UI::RegisterUIMessageCallback(&dialog_entry_, msg,
                                              [this](GW::HookStatus* status, GW::UI::UIMessage m, void* wparam, void*) {
                                                  if (!status->blocked) OnDialogMessage(m, wparam);
                                              }, 0x500);
        }
        for (const auto msg : {GW::UI::UIMessage::kWriteToChatLog, GW::UI::UIMessage::kMapLoaded, GW::UI::UIMessage::kPartyAddPlayer,
                               GW::UI::UIMessage::kPartyRemovePlayer}) {
            GW::UI::RegisterUIMessageCallback(&resign_entry_, msg,
                                              [this](GW::HookStatus*, GW::UI::UIMessage m, void* wparam, void*) { OnResignMessage(m, wparam); },
                                              0x8000);
        }
        GW::Chat::CreateCommand(&chat_entry_, L"resignlog", [](GW::HookStatus*, const wchar_t*, int argc, const LPWSTR* argv) {
            if (s_instance) s_instance->CmdResignLog(argc, argv);
        });
        UpdatePlayerStates();
    }

    void __cdecl Terminate() override
    {
        if (worker_.joinable()) worker_.join();
        GW::UI::RemoveUIMessageCallback(&dialog_entry_);
        GW::UI::RemoveUIMessageCallback(&resign_entry_);
        GW::Chat::DeleteCommand(&chat_entry_);
        s_instance = nullptr;
    }

    // Update, Draw and SaveSettings are serialized by the module manager; mutex_ only guards the
    // hand-over from the lookup thread.
    void __cdecl Update(float) override
    {
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        {
            std::scoped_lock lock(mutex_);
            if (!found_ip_.empty()) {
                settings_.locations[std::move(found_ip_)] = std::move(found_location_);
                found_ip_.clear();
                RequestSave();
            }
        }
        if (!settings_.show_server) return;
        if (auto ip = CurrentServerIp(); ip != ip_) {
            ip_ = std::move(ip);
            next_try_ = 0;
        }
        if (ip_.empty() || settings_.locations.contains(ip_) || fetching_) return;
        const uint64_t now = GetTickCount64();
        if (now < next_try_) return;
        next_try_ = now + kRetryMs;
        if (worker_.joinable()) worker_.join();
        fetching_ = true;
        worker_ = std::thread([this, ip = ip_] {
            auto location = Locate(ip);
            if (!location.empty()) {
                std::scoped_lock lock(mutex_);
                found_ip_ = ip;
                found_location_ = std::move(location);
            }
            fetching_ = false;
        });
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(340, 0), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("Game Infos##gwr"), visible)) {
            DrawGeneral();
            if (settings_.show_dialog && ImGui::CollapsingHeader(TR("Dialog"))) DrawDialog();
            if (settings_.show_item && ImGui::CollapsingHeader(TR("Hovered item"))) DrawItem();
            if (settings_.show_quest && ImGui::CollapsingHeader(TR("Quest"))) DrawQuest();
            if (settings_.show_resign_log && ImGui::CollapsingHeader(TR("Resign log"))) DrawResignLog();
            if (settings_.show_server && ImGui::CollapsingHeader(TR("Server"), ImGuiTreeNodeFlags_DefaultOpen)) DrawServer();
            ImGui::TextDisabled(TR("Click a value to copy it."));
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        bool changed = ImGui::Checkbox(TR("Show dialog"), &settings_.show_dialog);
        changed |= ImGui::Checkbox(TR("Show hovered item"), &settings_.show_item);
        changed |= ImGui::Checkbox(TR("Show quest"), &settings_.show_quest);
        changed |= ImGui::Checkbox(TR("Show resign log"), &settings_.show_resign_log);
        changed |= ImGui::Checkbox(TR("Show server"), &settings_.show_server);
        changed |= ui::CheckboxHelp(TR("Warn when you're the last player to resign"), &settings_.last_to_resign_warning,
                                    TR("Shows a message once everyone else in the party has typed /resign."));
        ImGui::TextDisabled(TR("/resignlog sends every player's resign status to party chat; /resignlog pending only those who haven't."));
        ImGui::TextDisabled(TR("The server location comes from ipapi.co (fallback ipwho.is) and is remembered per server."));
        ImGui::Text(TR("Known servers: %d"), static_cast<int>(settings_.locations.size()));
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Forget"))) {
            settings_.locations.clear();
            next_try_ = 0;
            changed = true;
        }
        if (changed) RequestSave();
    }

private:
    // ---- tables --------------------------------------------------------------------

    static bool BeginFields(const char* id) { return ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit); }

    static void Field(const char* key, const std::string& value)
    {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", key);
        ImGui::TableNextColumn();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(value.empty() ? "-" : value.c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::IsItemClicked() && !value.empty()) ImGui::SetClipboardText(value.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }

    static std::string Hex(uint32_t v) { return std::format("0x{:X}", v); }
    static std::string DecHex(uint32_t v) { return std::format("{}  (0x{:X})", v, v); }
    static std::string Decoded(const wchar_t* enc) { return enc && *enc ? game_text::Decode(enc) : std::string(); }

    void DrawGeneral()
    {
        const bool loaded = GW::Map::GetIsMapLoaded();
        const auto type = GW::Map::GetInstanceType();
        const char* type_name = type == GW::Constants::InstanceType::Outpost      ? "Outpost"
                                : type == GW::Constants::InstanceType::Explorable ? "Explorable"
                                                                                  : "Loading";
        if (!BeginFields("##info")) return;
        const auto map_id = static_cast<uint32_t>(GW::Map::GetMapID());
        Field(TR("Map"), loaded ? std::format("{}  {}", map_id, game_text::MapName(map_id)) : "");
        Field(TR("Instance"), type_name);
        Field(TR("District"), loaded ? std::to_string(GW::Map::GetDistrict()) : "");
        Field(TR("Instance time"), TRF("{} ms", GW::Map::GetInstanceTime()));
        if (const auto* me = GW::Agents::GetControlledCharacter()) {
            Field(TR("Player"), std::format("#{}  ({:.0f}, {:.0f})", me->agent_id, me->pos.x, me->pos.y));
        }
        if (const auto* t = GW::Agents::GetTarget()) {
            Field(TR("Target"), std::format("#{}  ({:.0f}, {:.0f})", t->agent_id, t->pos.x, t->pos.y));
            if (const auto* living = t->GetAsAgentLiving()) Field(TR("Target model"), std::to_string(living->player_number));
            if (const auto* item = t->GetAsAgentItem()) Field(TR("Target item"), std::to_string(item->item_id));
            if (const auto* gadget = t->GetAsAgentGadget()) Field(TR("Target gadget"), std::to_string(gadget->gadget_id));
        }
        ImGui::EndTable();
    }

    // ---- dialog --------------------------------------------------------------------

    void OnDialogMessage(GW::UI::UIMessage message, void* wparam)
    {
        switch (message) {
            case GW::UI::UIMessage::kDialogBody: {
                const auto* info = static_cast<GW::UI::DialogBodyInfo*>(wparam);
                dialog_buttons_.clear();
                embedded_parsed_ = false;
                dialog_body_.clear();
                if (info && info->message_enc) {
                    dialog_body_ = info->message_enc;
                    dialog_agent_ = info->agent_id;
                }
                break;
            }
            case GW::UI::UIMessage::kDialogButton: {
                const auto* button = static_cast<GW::UI::DialogButtonInfo*>(wparam);
                if (button) dialog_buttons_.push_back({button->dialog_id, button->message ? button->message : L"", {}});
                break;
            }
            case GW::UI::UIMessage::kSendDialog: last_dialog_id_ = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(wparam)); break;
            default: break;
        }
    }

    // Some NPCs offer choices as <a=ID>text</a> links inside the body instead of buttons.
    void ParseEmbeddedButtons(std::string_view body)
    {
        size_t pos = 0;
        while ((pos = body.find("<a=", pos)) != std::string_view::npos) {
            pos += 3;
            const size_t close = body.find('>', pos);
            if (close == std::string_view::npos) break;
            uint32_t id = 0;
            const auto [end, ec] = std::from_chars(body.data() + pos, body.data() + close, id);
            if (ec != std::errc() || end != body.data() + close) continue;
            const size_t text_end = body.find('<', close + 1);
            dialog_buttons_.push_back({id, {}, std::string(body.substr(close + 1, text_end == std::string_view::npos ? text_end : text_end - close - 1))});
            pos = close;
        }
    }

    static std::string StripTags(std::string_view text)
    {
        std::string out;
        bool in_tag = false;
        for (const char c : text) {
            if (c == '<') in_tag = true;
            else if (c == '>') in_tag = false;
            else if (!in_tag) out.push_back(c);
        }
        return out;
    }

    void DrawDialog()
    {
        const bool open = !dialog_body_.empty() && GW::UI::GetFrameByLabel(L"NPCInteract");
        const std::string& body = dialog_body_.empty() ? std::string() : game_text::Decode(dialog_body_);
        if (!embedded_parsed_ && !body.empty()) {
            ParseEmbeddedButtons(body);
            embedded_parsed_ = true;
        }
        if (BeginFields("##dialog")) {
            Field(TR("Last dialog"), last_dialog_id_ ? Hex(last_dialog_id_) : "");
            Field(TR("NPC"), open && dialog_agent_ ? std::format("#{}  {}", dialog_agent_, game_text::AgentName(dialog_agent_)) : "");
            Field(TR("Body"), open ? StripTags(body) : "");
            ImGui::EndTable();
        }
        if (!open) {
            ImGui::TextDisabled(TR("Talk to an NPC to see its dialog IDs."));
            return;
        }
        ImGui::TextUnformatted(TR("Available dialogs:"));
        if (ImGui::BeginTable("##buttons", 3, ImGuiTableFlags_SizingFixedFit)) {
            for (size_t i = 0; i < dialog_buttons_.size(); ++i) {
                const auto& b = dialog_buttons_[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::SmallButton(TR("Send"))) {
                    const uint32_t id = b.dialog_id;
                    GW::GameThread::Enqueue([id] { GW::Agents::SendDialog(id); });
                }
                ImGui::TableNextColumn();
                const std::string id_text = Hex(b.dialog_id);
                ImGui::TextUnformatted(id_text.c_str());
                if (ImGui::IsItemClicked()) ImGui::SetClipboardText(id_text.c_str());
                ImGui::TableNextColumn();
                const std::string label = b.message_enc.empty() ? b.label : StripTags(game_text::Decode(b.message_enc));
                ImGui::TextUnformatted(label.c_str());
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    // ---- item ----------------------------------------------------------------------

    void DrawItem()
    {
        if (const GW::Item* hovered = GW::Items::GetHoveredItem()) last_item_id_ = hovered->item_id;
        const GW::Item* item = last_item_id_ ? GW::Items::GetItemById(last_item_id_) : nullptr;
        if (!item) {
            ImGui::TextDisabled(TR("Hover an item to see its IDs."));
            return;
        }
        if (!BeginFields("##item")) return;
        Field(TR("Name"), Decoded(item->single_item_name));
        Field(TR("Item ID"), std::to_string(item->item_id));
        Field(TR("Model ID"), std::to_string(item->model_id));
        Field(TR("Type"), std::to_string(static_cast<uint32_t>(item->type)));
        Field(TR("Bag / slot"), item->bag ? std::format("{} / {}", item->bag->index + 1, item->slot + 1) : "");
        Field(TR("Quantity"), std::to_string(item->quantity));
        Field(TR("Value"), std::to_string(item->value));
        Field(TR("Interaction"), Hex(item->interaction));
        Field(TR("Model file ID"), Hex(item->model_file_id));
        ImGui::EndTable();
    }

    // ---- quest ---------------------------------------------------------------------

    void DrawQuest()
    {
        GW::Quest* q = GW::QuestMgr::GetActiveQuest();
        if (!q) {
            ImGui::TextDisabled(TR("No active quest."));
            return;
        }
        if (!BeginFields("##quest")) return;
        Field(TR("Quest ID"), DecHex(static_cast<uint32_t>(q->quest_id)));
        Field(TR("Name"), Decoded(q->name));
        Field(TR("Category"), Decoded(q->location));
        Field(TR("Given by"), Decoded(q->npc));
        const auto from = static_cast<uint32_t>(q->map_from);
        const auto to = static_cast<uint32_t>(q->map_to);
        Field(TR("From map"), from ? std::format("{}  {}", from, game_text::MapName(from)) : "");
        Field(TR("To map"), to ? std::format("{}  {}", to, game_text::MapName(to)) : "");
        Field(TR("Marker"), std::format("({:.0f}, {:.0f})", q->marker.x, q->marker.y));
        Field(TR("State"), std::format("0x{:08X}{}", q->log_state, q->IsCompleted() ? "  completed" : ""));
        Field(TR("Objectives"), StripTags(Decoded(q->objectives)));
        ImGui::EndTable();
    }

    // ---- server --------------------------------------------------------------------

    void DrawServer()
    {
        if (ip_.empty()) {
            ImGui::TextDisabled(TR("No server."));
            return;
        }
        std::string location;
        if (const auto it = settings_.locations.find(ip_); it != settings_.locations.end()) location = it->second;
        else if (fetching_) location = TR("locating...");
        if (!BeginFields("##server")) return;
        Field(TR("IP"), ip_);
        Field(TR("Location"), location);
        ImGui::EndTable();
    }

    // ---- resign log ----------------------------------------------------------------

    static const GW::PartyInfo* Party() { return GW::PartyMgr::GetPartyInfo(); }

    ResignStatus StatusOf(uint32_t login_number) const
    {
        const auto it = statuses_.find(login_number);
        return it == statuses_.end() ? ResignStatus::Unknown : it->second.status;
    }

    static const char* StatusText(ResignStatus s)
    {
        switch (s) {
            case ResignStatus::NotInParty: return "Not in party";
            case ResignStatus::Connected:
                return GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable ? "Connected (not resigned)" : "Connected";
            case ResignStatus::Resigned: return "Resigned";
            default: return "Unknown";
        }
    }

    void UpdatePlayerStates()
    {
        const auto* party = Party();
        if (!party) return;
        for (const auto& p : party->players) {
            auto& st = statuses_[p.login_number];
            if (!p.connected()) {
                if (st.status != ResignStatus::NotInParty) st = {ResignStatus::NotInParty, GW::Map::GetInstanceTime()};
            } else if (st.status == ResignStatus::NotInParty || st.status == ResignStatus::Unknown) {
                st = {ResignStatus::Connected, GW::Map::GetInstanceTime()};
            }
        }
    }

    void OnResignMessage(GW::UI::UIMessage message, void* wparam)
    {
        switch (message) {
            case GW::UI::UIMessage::kWriteToChatLog: {
                const auto* packet = static_cast<GW::UI::UIPacket::kWriteToChatLog*>(wparam);
                if (packet && packet->message) OnChatMessage(packet->message);
                break;
            }
            case GW::UI::UIMessage::kMapLoaded:
                for (auto& [_, st] : statuses_) {
                    if (st.status == ResignStatus::Resigned) st.status = ResignStatus::Unknown;
                }
                UpdatePlayerStates();
                break;
            case GW::UI::UIMessage::kPartyAddPlayer:
            case GW::UI::UIMessage::kPartyRemovePlayer: UpdatePlayerStates(); break;
            default: break;
        }
    }

    // "<name> has resigned." arrives as this encoded string with the name as its argument.
    void OnChatMessage(const wchar_t* message)
    {
        static constexpr std::wstring_view kResigned = L"\x7BFF\xC9C4\xAEAA\x1B9B\x107";
        const std::wstring_view text(message);
        if (!text.starts_with(kResigned)) return;
        const auto name_start = kResigned.size();
        const auto name_end = text.find(L'\x1', name_start);
        if (name_end == std::wstring_view::npos || name_end == name_start) return;
        const std::wstring_view name = text.substr(name_start, name_end - name_start);
        const auto* party = Party();
        if (!party) return;
        for (const auto& p : party->players) {
            const wchar_t* player_name = GW::PlayerMgr::GetPlayerName(p.login_number);
            if (!player_name || SanitizePlayerName(player_name) != name) continue;
            statuses_[p.login_number] = {ResignStatus::Resigned, GW::Map::GetInstanceTime()};
            WarnIfLastToResign();
            return;
        }
    }

    void WarnIfLastToResign()
    {
        if (!settings_.last_to_resign_warning) return;
        const auto* party = Party();
        if (!party || party->players.size() < 2) return;
        if (StatusOf(GW::PlayerMgr::GetPlayerNumber()) == ResignStatus::Resigned) return;
        uint32_t not_resigned = 0;
        for (const auto& p : party->players) {
            if (p.connected() && StatusOf(p.login_number) != ResignStatus::Resigned) ++not_resigned;
        }
        if (not_resigned <= 1) sdk::Toast(sdk::LogLevel::Warn, TR("You're the only player left to resign. Type /resign in chat to resign."));
    }

    // "2. Name - Resigned [0:12:34.567]"
    bool ResignLine(size_t index, uint32_t login_number, bool timestamp, std::wstring& out) const
    {
        const wchar_t* name = GW::PlayerMgr::GetPlayerName(login_number);
        if (!name) return false;
        const auto it = statuses_.find(login_number);
        const MemberStatus st = it == statuses_.end() ? MemberStatus{} : it->second;
        out = std::format(L"{}. {} - {}", index + 1, name, text::Widen(StatusText(st.status)));
        if (timestamp && st.timestamp) out += text::Widen(std::format(" [{}]", FormatInstanceTime(st.timestamp)));
        return true;
    }

    void CmdResignLog(int argc, const LPWSTR* argv)
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) return;
        const auto* party = Party();
        if (!party) return;
        bool pending_only = false;
        if (argc > 1) {
            const std::string arg = text::ToLowerAscii(text::Narrow(argv[1]));
            pending_only = arg == "pending" || arg == "notresigned";
        }
        std::wstring line;
        for (size_t i = 0; i < party->players.size(); ++i) {
            const auto login = party->players[i].login_number;
            if (pending_only && StatusOf(login) == ResignStatus::Resigned) continue;
            if (ResignLine(i, login, false, line)) game_util::QueueChat('#', line);
        }
        WarnIfLastToResign();
    }

    void DrawResignLog()
    {
        const auto* party = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading ? nullptr : Party();
        if (!party || party->players.size() == 0) {
            ImGui::TextDisabled(TR("No party."));
            return;
        }
        std::wstring line;
        for (size_t i = 0; i < party->players.size(); ++i) {
            const auto login = party->players[i].login_number;
            if (!ResignLine(i, login, true, line)) continue;
            ImGui::PushID(static_cast<int>(login));
            if (ImGui::SmallButton(TR("Send"))) game_util::QueueChat('#', line);
            ImGui::SameLine();
            const ResignStatus st = StatusOf(login);
            const ImVec4 color = st == ResignStatus::Resigned     ? ImVec4(0.3f, 0.85f, 0.4f, 1.0f)
                                 : st == ResignStatus::NotInParty ? ImVec4(0.6f, 0.6f, 0.6f, 1.0f)
                                                                  : ImGui::GetStyleColorVec4(ImGuiCol_Text);
            ImGui::TextColored(color, "%s", text::Narrow(line).c_str());
            ImGui::PopID();
        }
        ImGui::BeginDisabled(GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable);
        if (ImGui::SmallButton(TR("Send all"))) CmdResignLog(0, nullptr);
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Send not resigned"))) {
            wchar_t cmd[] = L"resignlog";
            wchar_t arg[] = L"pending";
            const LPWSTR argv[] = {cmd, arg};
            CmdResignLog(2, argv);
        }
        ImGui::EndDisabled();
    }

    inline static Info* s_instance = nullptr;

    GW::HookEntry dialog_entry_;
    GW::HookEntry resign_entry_;
    GW::HookEntry chat_entry_;

    std::wstring dialog_body_;
    uint32_t dialog_agent_ = 0;
    std::vector<DialogButton> dialog_buttons_;
    bool embedded_parsed_ = false;
    uint32_t last_dialog_id_ = 0;

    uint32_t last_item_id_ = 0;

    std::unordered_map<uint32_t, MemberStatus> statuses_;

    std::mutex mutex_;
    std::string found_ip_;  // lookup result, guarded by mutex_
    std::string found_location_;
    std::string ip_;
    uint64_t next_try_ = 0;
    std::atomic<bool> fetching_ = false;
    std::thread worker_;
};

}

sdk::IModule* CreateInfo()
{
    return new Info();
}

}
