#include "CollectorCard.h"

#include "game/WikiImages.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>

#include <imgui.h>

#include <string_view>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core::collector_card {

namespace {

using world_map_data::kArmorCollector;
using world_map_data::kGeneralCollector;

constexpr float kBodySize = 16.0f;

ImVec4 Vec4(ImU32 c)
{
    return ui::ToVec4(c);
}

std::vector<std::string_view> Split(std::string_view s, char sep)
{
    std::vector<std::string_view> out;
    while (!s.empty()) {
        const auto p = s.find(sep);
        auto part = s.substr(0, p);
        while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
        while (!part.empty() && part.back() == ' ') part.remove_suffix(1);
        if (!part.empty()) out.push_back(part);
        if (p == std::string_view::npos) break;
        s.remove_prefix(p + 1);
    }
    return out;
}

const char* ProfessionName(std::string_view code)
{
    struct P {
        std::string_view code;
        const char* name;
    };
    static constexpr P kNames[] = {{"W", "Warrior"},      {"R", "Ranger"},   {"Mo", "Monk"},       {"N", "Necromancer"}, {"Me", "Mesmer"},
                                   {"E", "Elementalist"}, {"A", "Assassin"}, {"Rt", "Ritualist"}, {"P", "Paragon"},     {"D", "Dervish"}};
    for (const auto& p : kNames) {
        if (p.code == code) return p.name;
    }
    return nullptr;
}

// "Hands (W R Mo)" -> piece "Hands", classes "Warrior, Ranger, Monk"; no list: every profession.
void ArmorEntry(std::string_view entry, std::string* piece, std::string* classes)
{
    const auto open = entry.find(" (");
    if (open == std::string_view::npos || !entry.ends_with(')')) {
        *piece = std::string(entry);
        *classes = "All professions";
        return;
    }
    *piece = std::string(entry.substr(0, open));
    const auto codes = Split(entry.substr(open + 2, entry.size() - open - 3), ' ');
    if (codes.size() >= 6) {
        *classes = "All professions";
        return;
    }
    classes->clear();
    for (const auto code : codes) {
        if (!classes->empty()) *classes += ", ";
        const char* name = ProfessionName(code);
        *classes += name ? std::string(name) : std::string(code);
    }
}

void Centered(const char* text, ImU32 color)
{
    const float w = ImGui::CalcTextSize(text).x;
    const float avail = ImGui::GetContentRegionAvail().x;
    if (avail > w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - w) / 2);
    ImGui::TextColored(Vec4(color), "%s", text);
}

void Labelled(const char* label, std::string_view value)
{
    ImGui::TextColored(Vec4(ui::color::TextSecondary), "%s", label);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Accent);
    ImGui::TextWrapped("%.*s", static_cast<int>(value.size()), value.data());
    ImGui::PopStyleColor();
}

constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;

void HeaderCell(const char* text)
{
    ImGui::TableNextColumn();
    ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ui::color::SurfaceRaised);
    ImGui::PushFont(sdk::Host().font_bold, kBodySize);
    Centered(text, ui::color::Text);
    ImGui::PopFont();
}

}

void Tooltip(const collectors::Collector& c, const std::string& place, const std::string& note)
{
    const float width = kBodySize * 26;
    ImGui::BeginTooltip();
    ImGui::PushFont(nullptr, kBodySize);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8, 5));
    ImGui::PushStyleColor(ImGuiCol_TableBorderStrong, ui::color::Hairline);
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, ui::color::Hairline);

    // Title bar: name and kind.
    if (ImGui::BeginTable("##title", 1, kTableFlags, ImVec2(width, 0))) {
        ImGui::TableNextColumn();
        ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ui::color::AccentSoft);
        ImGui::PushFont(sdk::Host().font_bold, ui::kFontSizeTitle);
        Centered(std::string(collectors::GameName(c.name)).c_str(), ui::color::Accent);
        ImGui::PopFont();
        Centered(collectors::KindName(c), ui::color::TextSecondary);
        ImGui::EndTable();
    }

    // Where it stands | what it collects.
    if (ImGui::BeginTable("##where", 2, kTableFlags, ImVec2(width, 0))) {
        ImGui::TableNextColumn();
        Labelled("Location:", place);
        ImGui::TableNextColumn();
        Labelled("Collects:", *c.collects ? std::string_view(c.collects) : std::string_view("-"));
        ImGui::EndTable();
    }

    // What it gives: items with their wiki picture.
    const auto rewards = Split(c.rewards, ';');
    if ((c.kinds & kGeneralCollector) && !rewards.empty() && ImGui::BeginTable("##rewards", 1, kTableFlags, ImVec2(width, 0))) {
        HeaderCell(TR("Item"));
        const float h = ImGui::GetTextLineHeight() * 1.8f;
        for (const auto item : rewards) {
            ImGui::TableNextColumn();
            const ImTextureID picture = wiki_images::Texture(std::string(item) + ".png");
            if (picture) ImGui::Image(ImTextureRef(picture), ImVec2(h, h));
            else ImGui::Dummy(ImVec2(h, h));
            ImGui::SameLine();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (h - ImGui::GetTextLineHeight()) / 2);
            ImGui::PushFont(sdk::Host().font_bold, kBodySize);
            ImGui::TextColored(Vec4(ui::color::Accent), "%.*s", static_cast<int>(item.size()), item.data());
            ImGui::PopFont();
        }
        ImGui::EndTable();
    }

    // Armor pieces: profession | piece.
    const auto armor = Split(c.armor, ';');
    if ((c.kinds & kArmorCollector) && !armor.empty() && ImGui::BeginTable("##armor", 2, kTableFlags, ImVec2(width, 0))) {
        ImGui::TableSetupColumn(TR("Profession"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn(TR("Armor"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        HeaderCell(TR("Profession"));
        HeaderCell(TR("Armor piece"));
        std::string piece, classes;
        for (const auto entry : armor) {
            ArmorEntry(entry, &piece, &classes);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", classes.c_str());
            ImGui::TableNextColumn();
            ImGui::PushFont(sdk::Host().font_bold, kBodySize);
            ImGui::TextColored(Vec4(ui::color::Accent), "%s", piece.c_str());
            ImGui::PopFont();
        }
        ImGui::EndTable();
    }

    if (!note.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::TextColored(Vec4(ui::color::TextMuted), "%s", note.c_str());
        ImGui::PopTextWrapPos();
    }

    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::EndTooltip();
}

}
