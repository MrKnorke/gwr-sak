#include "ChatSuggest.h"

#include <gwr/I18n.h>
#include <gwr/ui/Theme.h>

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <format>

namespace gwr::core::chat_suggest {

namespace {

struct Command {
    const char* text;           // without the slash, also the usage key
    const char* label;          // English key, translated when drawn
    const char* args = nullptr;  // shown after the command; with args a space is added on accept
};

// Ordered by how popular the command is with players: the first ones win while the player's own
// usage counts are still equal (or missing).
constexpr std::array kCommands = {
    Command{"resign", "Resign"},
    Command{"stuck", "Stuck"},
    Command{"age", "Play time"},
    Command{"chest", "Xunlai storage"},
    Command{"ff", "Resign"},
    Command{"tick", "Ready"},
    Command{"hm", "Hard mode"},
    Command{"nm", "Normal mode"},
    Command{"enter", "Enter mission"},
    Command{"leave", "Leave party"},
    Command{"dance", "Dance"},
    Command{"zoom", "Camera distance", "[distance]"},
    Command{"flag", "Flag heroes here", "[all|1-7|clear]"},
    Command{"flag clear", "Clear hero flags"},
    Command{"deposit", "Deposit gold", "[amount]"},
    Command{"withdraw", "Withdraw gold", "[amount]"},
    Command{"load", "Load skill template", "<code>"},
    Command{"camera unlock", "Unlock camera"},
    Command{"camera lock", "Lock camera"},
    Command{"fog off", "Fog off"},
    Command{"fog on", "Fog on"},
    Command{"fps", "Frame limit", "<limit>"},
    Command{"fov", "Field of view", "[degrees]"},
    Command{"dropbuff", "Drop enchantments", "[skill id|all]"},
    Command{"target", "Select target", "nearest|enemy|ally|<name>"},
    Command{"dialog", "Send dialog", "<id>"},
    Command{"useskill", "Use skill", "<1-8>"},
    Command{"cancel", "Cancel action"},
    Command{"scwiki", "Guild Wars Wiki", "<text>"},
    Command{"zm", "Zaishen Mission"},
    Command{"zb", "Zaishen Bounty"},
    Command{"zc", "Zaishen Combat"},
    Command{"zv", "Zaishen Vanquish"},
    Command{"wanted", "Wanted"},
    Command{"vanguard", "Vanguard"},
    Command{"ping", "Ping"},
    Command{"away", "Away"},
    Command{"dnd", "Do not disturb"},
    Command{"online", "Online"},
    Command{"offline", "Offline"},
    Command{"show", "Show module", "<module>"},
    Command{"hide", "Hide module", "<module>"},
    Command{"gwr", "GWR SAK settings"},
    Command{"gwr bar", "Toggle top bar"},
    Command{"gwrhelp", "Command list"},
    Command{"xunlai", "Xunlai storage"},
    Command{"resize", "Resize window", "<width> <height>"},
    Command{"sit", "Sit"},
    Command{"wave", "Wave"},
    Command{"bow", "Bow"},
    Command{"cheer", "Cheer"},
    Command{"laugh", "Laugh"},
    Command{"clap", "Clap"},
    Command{"point", "Point"},
    Command{"salute", "Salute"},
    Command{"kneel", "Kneel"},
    Command{"flex", "Flex"},
    Command{"jump", "Jump"},
    Command{"no", "No"},
    Command{"yes", "Yes"},
    Command{"taunt", "Taunt"},
    Command{"sorry", "Sorry"},
    Command{"thank", "Thank"},
    Command{"yawn", "Yawn"},
    Command{"boo", "Boo"},
    Command{"cry", "Cry"},
};

constexpr size_t kMaxShown = 5;

const std::map<std::string, int>* g_usage = nullptr;

std::string Lower(std::string_view s)
{
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

int Uses(const Command& c)
{
    if (!g_usage) return 0;
    const auto it = g_usage->find(c.text);
    return it == g_usage->end() ? 0 : it->second;
}

// Up to five commands starting with `query` (lower case, without slash), most used first, the
// built-in popularity order after that. A command typed out completely is not suggested again.
std::vector<const Command*> Match(const std::string& query)
{
    std::vector<const Command*> list;
    for (const auto& c : kCommands) {
        const std::string_view text = c.text;
        if (!text.starts_with(query) || text == query) continue;
        list.push_back(&c);
    }
    std::ranges::stable_sort(list, [](const Command* a, const Command* b) { return Uses(*a) > Uses(*b); });
    if (list.size() > kMaxShown) list.resize(kMaxShown);
    return list;
}

void Replace(ImGuiInputTextCallbackData* data, const std::string& text)
{
    data->DeleteChars(0, data->BufTextLen);
    data->InsertChars(0, text.c_str());
    data->CursorPos = data->SelectionStart = data->SelectionEnd = data->BufTextLen;
}

void Take(State& st, int index)
{
    if (index < 0 || index >= static_cast<int>(st.items.size())) return;
    st.pending = st.items[index];
    st.apply = true;
    st.refocus = true;
    st.selected = -1;
}

}

void SetUsage(const std::map<std::string, int>* usage) { g_usage = usage; }

std::string UsageKey(std::string_view line)
{
    while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
    if (!line.starts_with('/')) return {};
    std::string text = Lower(line.substr(1));
    while (!text.empty() && text.back() == ' ') text.pop_back();
    for (const auto& c : kCommands) {
        if (text == c.text) return c.text;
    }
    // Command with arguments: the first word.
    const std::string word = text.substr(0, text.find(' '));
    for (const auto& c : kCommands) {
        if (word == c.text) return c.text;
    }
    return {};
}

int Callback(ImGuiInputTextCallbackData* data)
{
    auto* st = static_cast<State*>(data->UserData);
    switch (data->EventFlag) {
    case ImGuiInputTextFlags_CallbackAlways:
        if (st->apply) {
            Replace(data, st->pending);
            st->apply = false;
        }
        st->live.assign(data->Buf, data->BufTextLen);
        break;
    case ImGuiInputTextFlags_CallbackHistory: {
        const int n = static_cast<int>(st->items.size());
        if (!st->shown || n == 0) break;
        if (data->EventKey == ImGuiKey_DownArrow) st->selected = st->selected < 0 ? 0 : (st->selected + 1) % n;
        else if (data->EventKey == ImGuiKey_UpArrow) st->selected = st->selected <= 0 ? n - 1 : st->selected - 1;
        break;
    }
    case ImGuiInputTextFlags_CallbackCompletion:
        if (st->shown && !st->items.empty()) {
            Replace(data, st->items[std::max(st->selected, 0)]);
            st->live.assign(data->Buf, data->BufTextLen);
            st->selected = -1;
        }
        break;
    default: break;
    }
    return 0;
}

void BeforeInput(State& st)
{
    if (st.refocus) {
        ImGui::SetKeyboardFocusHere();
        st.refocus = false;
    }
}

bool AcceptOnEnter(State& st)
{
    if (!st.shown || st.selected < 0) return false;
    Take(st, st.selected);
    return true;
}

void Draw(State& st, bool command_mode)
{
    const bool active = ImGui::IsItemActive();
    const ImVec2 field_min = ImGui::GetItemRectMin();
    const ImVec2 field_max = ImGui::GetItemRectMax();
    if (!active && !(st.shown && st.hovered) && !st.refocus) {
        st.shown = false;
        st.selected = -1;
        return;
    }

    // What was typed: "/fl" -> "fl"; in command mode the slash is optional.
    std::string_view text = st.live;
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    const bool slash = text.starts_with('/');
    if (slash) text.remove_prefix(1);
    else if (!command_mode) {
        st.shown = false;
        st.items.clear();
        return;
    }
    const std::string query = Lower(text);
    if (query != st.last_query) {
        st.selected = -1;
        st.last_query = query;
    }
    const auto list = Match(query);
    st.items.clear();
    for (const Command* c : list) st.items.push_back(std::string(slash ? "/" : "") + c->text + (c->args ? " " : ""));
    st.shown = !list.empty();
    if (!st.shown) {
        st.hovered = false;
        return;
    }
    if (st.selected >= static_cast<int>(list.size())) st.selected = -1;

    // List under the field, above it if there is no room below (chat input at the bottom).
    const float f = ImGui::GetFontSize() / ui::kFontSize;
    const ImGuiStyle& style = ImGui::GetStyle();
    const float row_h = ImGui::GetTextLineHeightWithSpacing();
    const float list_h = row_h * static_cast<float>(list.size() + 1) + style.WindowPadding.y * 2;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const bool below = field_max.y + 4 * f + list_h <= display.y;
    ImGui::SetNextWindowPos(below ? ImVec2(field_min.x, field_max.y + 4 * f) : ImVec2(field_min.x, field_min.y - 4 * f), ImGuiCond_Always,
                            below ? ImVec2(0, 0) : ImVec2(0, 1));
    ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(field_max.x - field_min.x, 260 * f), 0), ImVec2(FLT_MAX, FLT_MAX));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ui::color::SurfaceRaised);
    ImGui::PushStyleColor(ImGuiCol_Border, ui::color::Hairline);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8 * f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    const auto name = std::format("##chatsuggest{}", static_cast<const void*>(&st));
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                       ImGuiWindowFlags_NoScrollbar;
    if (ImGui::Begin(name.c_str(), nullptr, flags)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        // Widest command and label, so the labels line up right.
        float cmd_w = 0, label_w = 0;
        std::vector<std::string> shown;
        for (const Command* c : list) {
            shown.push_back(std::string(slash || !command_mode ? "/" : "") + c->text + (c->args ? std::string(" ") + c->args : ""));
            cmd_w = std::max(cmd_w, ImGui::CalcTextSize(shown.back().c_str()).x);
            label_w = std::max(label_w, ImGui::CalcTextSize(TR(c->label)).x);
        }
        const float gap = 24 * f;
        const float w = std::max(cmd_w + gap + label_w, ImGui::GetContentRegionAvail().x);
        const size_t typed = query.size() + (slash || !command_mode ? 1 : 0);
        for (size_t i = 0; i < list.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const ImVec2 p = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##s", st.selected == static_cast<int>(i), 0, ImVec2(w, 0))) Take(st, static_cast<int>(i));
            auto* draw = ImGui::GetWindowDrawList();
            // The typed part in the accent colour, the rest of the command normal.
            const std::string& s = shown[i];
            const size_t split = std::min(typed, s.size());
            draw->AddText(p, ui::color::Accent, s.data(), s.data() + split);
            const float typed_w = ImGui::CalcTextSize(s.data(), s.data() + split).x;
            draw->AddText(ImVec2(p.x + typed_w, p.y), ui::color::Text, s.data() + split, s.data() + s.size());
            const char* label = TR(list[i]->label);
            draw->AddText(ImVec2(p.x + w - ImGui::CalcTextSize(label).x, p.y), ui::color::TextMuted, label);
            ImGui::PopID();
        }
        ImGui::TextDisabled("%s", TR("Tab: take suggestion"));
        st.hovered = ImGui::IsWindowHovered();
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

}
