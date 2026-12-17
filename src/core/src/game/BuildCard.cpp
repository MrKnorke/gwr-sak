#include "BuildCard.h"

#include "GameText.h"
#include "SkillIcons.h"
#include "../modules/BuildLibraryLogic.h"

#include <gwr/I18n.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Attribute.h>
#include <GWCA/Managers/SkillbarMgr.h>

#include <algorithm>
#include <format>

namespace gwr::core::build_card {

namespace {

constexpr const char* kProfessions[] = {"-", "W", "R", "Mo", "N", "Me", "E", "A", "Rt", "P", "D"};

constexpr float kTileW = 84.0f;
constexpr float kIcon = 48.0f;

struct Tile {
    float w, icon;
};

Tile TileSize(float scale, float width)
{
    const float w = std::min(kTileW * scale, width / 4);
    return {w, std::min(kIcon * scale, w - 4 * scale)};
}

float TextHeight(ImFont* font, float font_size, float wrap, const std::string& text)
{
    return font->CalcTextSizeA(font_size, FLT_MAX, wrap, text.c_str()).y;
}

}

std::optional<Card> FromCode(std::string_view code)
{
    const auto t = build_library::ParseTemplate(code);
    if (!t || t->primary < 1 || t->primary > 10 || t->secondary < 0 || t->secondary > 10) return std::nullopt;
    Card c;
    c.classes = t->secondary == 0 ? kProfessions[t->primary] : std::format("{}/{}", kProfessions[t->primary], kProfessions[t->secondary]);
    for (const auto& [id, rank] : t->attributes) {
        const auto* info = GW::SkillbarMgr::GetAttributeConstantData(static_cast<GW::Constants::Attribute>(id));
        std::string name = info ? game_text::DecodeId(info->name_id) : std::string();
        if (name.empty()) name = std::format("#{}", id);
        c.attributes += (c.attributes.empty() ? "" : ", ") + std::format("{} {}", name, rank);
    }
    c.skills = t->skills;
    c.code = std::string(code);
    return c;
}

float Height(const Card& card, ImFont* font, float font_size, float scale, float width)
{
    const auto tile = TileSize(scale, width);
    float h = font_size + 2 * scale;
    if (!card.attributes.empty()) h += TextHeight(font, font_size, width, card.attributes) + 2 * scale;
    h += 4 * scale;
    const float tile_h = tile.icon + 2 * scale + font_size * 2 + 6 * scale;
    return h + 2 * tile_h;
}

void Draw(ImDrawList* draw, ImVec2 pos, const Card& card, ImFont* font, float font_size, float scale, float width, ImU32 text_color)
{
    float y = pos.y;
    draw->AddText(font, font_size, ImVec2(pos.x, y), text_color, card.classes.c_str());
    y += font_size + 2 * scale;
    if (!card.attributes.empty()) {
        draw->AddText(font, font_size, ImVec2(pos.x, y), text_color, card.attributes.c_str(), nullptr, width);
        y += TextHeight(font, font_size, width, card.attributes) + 2 * scale;
    }
    y += 4 * scale;

    const auto tile = TileSize(scale, width);
    const float tile_h = tile.icon + 2 * scale + font_size * 2 + 6 * scale;
    const float grid_w = 4 * tile.w;
    const float x0 = pos.x + (width - grid_w) * 0.5f;
    for (size_t i = 0; i < card.skills.size(); ++i) {
        const uint32_t id = card.skills[i];
        const ImVec2 t(x0 + static_cast<float>(i % 4) * tile.w, y + static_cast<float>(i / 4) * tile_h);
        const ImVec2 a(t.x + (tile.w - tile.icon) * 0.5f, t.y);
        const ImVec2 b(a.x + tile.icon, a.y + tile.icon);
        if (id == 0) draw->AddRect(a, b, IM_COL32(255, 255, 255, 50));
        else skill_icons::Draw(draw, id, a, b);
        const std::string name = id == 0 ? std::string(TR("(empty)")) : game_text::SkillName(id);
        const float wrap = tile.w - 4 * scale;
        const ImVec2 ts = font->CalcTextSizeA(font_size, FLT_MAX, wrap, name.c_str());
        // Centred under the icon, clipped to two lines.
        draw->PushClipRect(ImVec2(t.x, t.y + tile.icon), ImVec2(t.x + tile.w, t.y + tile_h), true);
        draw->AddText(font, font_size, ImVec2(t.x + (tile.w - std::min(ts.x, wrap)) * 0.5f, t.y + tile.icon + 2 * scale), text_color, name.c_str(), nullptr, wrap);
        draw->PopClipRect();
    }
}

}
