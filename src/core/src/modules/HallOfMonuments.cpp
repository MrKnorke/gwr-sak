// Port of GWToolbox++ HallOfMonumentsModule (MIT): reads the Hall of Monuments dedications of a
// character from hom.guildwars2.com, shows them per monument with the points they give, and
// exports them (HoM code to the clipboard, or the page of the HoM calculator in the browser).
#include "BuiltinModules.h"
#include "game/Http.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/Managers/PlayerMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace hom_impl {

constexpr const char* kResilience[] = {
    "Elite Canthan Armor", "Elite Exotic Armor", "Elite Kurzick Armor", "Elite Luxon Armor", "Imperial Ascended Armor",
    "Ancient Armor", "Elite Sunspear Armor", "Vabbian Armor", "Primeval Armor", "Asuran Armor", "Norn Armor",
    "Silver Eagle Armor", "Monument Armor", "Obsidian Armor", "Granite Citadel Elite Armor",
    "Granite Citadel Exclusive Armor", "Granite Citadel Ascended Armor", "Marhan's Grotto Elite Armor",
    "Marhan's Grotto Exclusive Armor", "Marhan's Grotto Ascended Armor"};

constexpr const char* kFellowship[] = {
    "Zenmai", "Norgu", "Goren", "Zhed Shadowhoof", "General Morgahn", "Margrid the Sly", "Tahlkora", "Razah",
    "Master of Whispers", "Koss", "Dunkoro", "Melonni", "Acolyte Jin", "Acolyte Sousuke", "Vekk", "Livia", "Hayda",
    "Ogden Stonehealer", "Pyre Fierceshot", "Jora", "Kahmu", "Xandra", "Anton", "Gwen", "Animal Companion",
    "Black Moa", "Imperial Phoenix", "Black Widow Spider", "Olias", "M.O.X."};

constexpr const char* kHonor[] = {
    "Eternal Champion", "Eternal Commander", "Eternal Skillz", "Eternal Gladiator", "Eternal Hero",
    "Eternal Lightbringer", "Eternal Bookah", "Eternal Delver", "Eternal Slayer", "Eternal Ebon Vanguard Agent",
    "Eternal Defender of Ascalon", "Eternal Tyrian Cartographer", "Eternal Guardian of Tyria",
    "Eternal Protector of Tyria", "Eternal Tyrian Skill Hunter", "Eternal Tyrian Vanquisher",
    "Eternal Canthan Cartographer", "Eternal Guardian of Cantha", "Eternal Protector of Cantha",
    "Eternal Canthan Skill Hunter", "Eternal Canthan Vanquisher", "Eternal Savior of the Kurzicks",
    "Eternal Savior of the Luxons", "Eternal Elonian Cartographer", "Eternal Guardian of Elona",
    "Eternal Protector of Elona", "Eternal Elonian Skill Hunter", "Eternal Elonian Vanquisher", "Eternal Ale Hound",
    "Eternal Party Animal", "Eternal Master of the North", "Eternal Legendary Cartographer",
    "Eternal Legendary Guardian", "Eternal Legendary Skill Hunter", "Eternal Legendary Vanquisher",
    "Eternal Fortune", "Eternal Sweet Tooth", "Eternal Spearmarshal", "Eternal Survivor", "(unused)",
    "Eternal Treasure Hunter", "Eternal Misfortune", "Eternal Source of Wisdom", "Eternal Hero of Tyria",
    "Eternal Hero of Cantha", "Eternal Hero of Elona", "Eternal Conqueror of Sorrow's Furnace",
    "Eternal Conqueror of the Deep", "Eternal Conqueror of Urgoz's Warren", "Eternal Conqueror of the Fissure of Woe",
    "Eternal Conqueror of the Underworld", "Eternal Conqueror of the Domain of Anguish",
    "Eternal Zaishen Supporter", "Eternal Codex Disciple"};

constexpr const char* kWeaponTypes[] = {"Axe", "Bow", "Daggers", "Focus", "Maul", "Scepter",
                                        "Scythe", "Shield", "Spear", "Staff", "Sword"};
constexpr const char* kWeaponSets[] = {"Destroyer", "Tormented", "Oppressor"};
constexpr const char* kMinipet[] = {"Common", "Uncommon", "Rare", "Unique"};

constexpr size_t kBits = 192 + 4 * 7;  // devotion is the last block
constexpr size_t kResilienceN = std::size(kResilience);
constexpr size_t kFellowshipN = std::size(kFellowship);
constexpr size_t kHonorN = std::size(kHonor);
constexpr size_t kValorN = 33;
constexpr size_t kDevotionN = std::size(kMinipet);

struct HomData {
    std::array<bool, kResilienceN> resilience{};
    std::array<bool, kFellowshipN> fellowship{};
    std::array<bool, kHonorN> honor{};
    std::array<bool, kValorN> valor{};
    std::array<unsigned, kDevotionN> devotion{};
    unsigned resilience_points = 0, fellowship_points = 0, honor_points = 0, valor_points = 0, devotion_points = 0;
    unsigned resilience_n = 0, fellowship_n = 0, honor_n = 0, valor_n = 0, devotion_n = 0;
    std::string code;
};

int B64Value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

bool DecodeHom(const std::string& code, HomData& out)
{
    std::vector<char> bits;
    bits.reserve(code.size() * 6);
    for (const char c : code) {
        const int v = B64Value(c);
        if (v < 0) return false;
        for (int i = 0; i < 6; ++i) bits.push_back(static_cast<char>(v >> i & 1));
    }
    if (bits.size() < kBits) return false;
    const auto read = [&](size_t& pos, int n) {
        int v = 0;
        for (int i = 0; i < n; ++i) v |= bits[pos++] << i;
        return v;
    };
    out = HomData{};
    out.code = code;

    size_t pos = 0;
    for (size_t i = 0; i < kResilienceN; ++i) {
        if (!(out.resilience[i] = read(pos, 1) != 0)) continue;
        ++out.resilience_n;
    }
    // Points follow the game's thresholds (GWToolbox's decoder).
    auto& r = out.resilience_n;
    unsigned p = r ? 1 : 0;
    if (r >= 3) p += 1;
    if (r >= 5) p += 2;
    if (r >= 7) p += 1;
    if (out.resilience[2] || out.resilience[3]) p += 1;
    if (out.resilience[7]) p += 1;
    if (out.resilience[13]) p += 1;
    out.resilience_points = p;

    pos = 32;
    for (size_t i = 0; i < kFellowshipN; ++i) {
        if (!(out.fellowship[i] = read(pos, 1) != 0)) continue;
        ++out.fellowship_n;
    }
    {
        const auto& f = out.fellowship;
        const bool pet = f[24] || f[25] || f[26] || f[27];
        const bool rare = f[25] || f[26] || f[27];
        bool hero = false;
        for (size_t i = 0; i < kFellowshipN; ++i)
            if (f[i] && !(i >= 24 && i <= 27)) hero = true;
        const auto n = out.fellowship_n;
        out.fellowship_points = (hero ? 1 : 0) + (pet ? 1 : 0) + (rare ? 1 : 0) + (n >= 5 ? 2 : 0) +
                                (n >= 10 ? 1 : 0) + (n >= 20 ? 1 : 0) + (n >= 30 ? 1 : 0);
    }

    pos = 64;
    for (size_t i = 0; i < kHonorN; ++i) {
        if (!(out.honor[i] = read(pos, 1) != 0)) continue;
        ++out.honor_n;
    }
    {
        const auto n = out.honor_n;
        bool pvp = false;
        for (const size_t i : {0, 1, 3, 4, 51, 52}) pvp |= out.honor[i];
        out.honor_points = 3 + (n >= 1 ? 2 : 0) + (pvp ? 3 : 0) + (n >= 5 ? 3 : 0) + (n >= 10 ? 1 : 0) +
                           (n >= 15 ? 1 : 0) + (n >= 20 ? 1 : 0) + (n >= 25 ? 1 : 0) + (n >= 30 ? 1 : 0) +
                           (n >= 35 ? 1 : 0) + (n >= 40 ? 1 : 0);
    }

    pos = 128;
    for (size_t i = 0; i < kValorN; ++i) {
        if (!(out.valor[i] = read(pos, 1) != 0)) continue;
        ++out.valor_n;
    }
    {
        const auto n = out.valor_n;
        bool set[3] = {false, false, false};
        for (size_t i = 0; i < kValorN; ++i)
            if (out.valor[i]) set[i / 11] = true;
        out.valor_points = (n >= 1 ? 1 : 0) + set[0] + set[1] + set[2] + (n >= 5 ? 1 : 0) + (n >= 11 ? 2 : 0) +
                           (n >= 15 ? 1 : 0);
    }

    pos = 192;
    for (size_t i = 0; i < kDevotionN; ++i) {
        out.devotion[i] = static_cast<unsigned>(read(pos, 7));
        out.devotion_n += out.devotion[i];
    }
    {
        const auto n = out.devotion_n;
        out.devotion_points = (n >= 1 ? 1 : 0) + (out.devotion[2] ? 1 : 0) + (out.devotion[3] ? 1 : 0) +
                              (n >= 20 ? 2 : 0) + (n >= 30 ? 1 : 0) + (n >= 40 ? 1 : 0) + (n >= 50 ? 1 : 0);
    }
    return true;
}

struct HomSettings {};

struct Fetch {
    std::atomic<int> state{0};  // 0 idle, 1 loading, 2 done, 3 error
    std::mutex mu;
    HomData data;
    std::string name;
    std::string error;
};

class HallOfMonuments final : public sdk::ModuleBase<HomSettings> {
public:
    HallOfMonuments() : ModuleBase("hall_of_monuments") {}

    void __cdecl Terminate() override { Join(); }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(480, 520), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Hall of Monuments##gwr"), visible)) {
            ImGui::End();
            return;
        }
        if (name_.empty()) {
            if (const wchar_t* me = GW::PlayerMgr::GetPlayerName(); me && *me) name_ = text::Narrow(me);
        }
        ImGui::SetNextItemWidth(220.f * sdk::Scale());
        const bool enter = ImGui::InputTextWithHint("##hom_name", TR("Character name"), &name_, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        const int state = fetch_ ? fetch_->state.load() : 0;
        ImGui::BeginDisabled(state == 1 || name_.empty());
        if (ImGui::Button(TR("Load")) || enter) Start(name_);
        ImGui::EndDisabled();

        if (state == 0) {
            ImGui::TextDisabled("%s", TR("Loads the dedications of a character from hom.guildwars2.com. Dedicate and examine the monuments in Eye of the North first, then log out so the site has them."));
        } else if (state == 1) {
            ImGui::TextUnformatted(TR("Loading ..."));
        } else if (state == 3) {
            std::lock_guard lock(fetch_->mu);
            ImGui::TextColored(ImVec4(1.f, 0.4f, 0.4f, 1.f), "%s", TR("Could not load the Hall of Monuments of this character."));
            if (!fetch_->error.empty()) ImGui::TextDisabled("%s", fetch_->error.c_str());
        } else {
            std::lock_guard lock(fetch_->mu);
            DrawResult(*fetch_);
        }
        ImGui::End();
    }

private:
    void Join()
    {
        if (worker_.joinable()) worker_.join();
    }

    void Start(const std::string& name)
    {
        Join();
        fetch_ = std::make_shared<Fetch>();
        fetch_->name = name;
        fetch_->state = 1;
        std::string title;  // the site wants "Name Name" capitalised per word
        bool up = true;
        for (const char c : name) {
            title += up ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            up = c == ' ';
        }
        const std::wstring url = text::Widen("https://hom.guildwars2.com/character/" + http::UrlEncode(title, ' '));
        worker_ = std::thread([f = fetch_, url] {
            const auto r = http::Get(url);
            std::lock_guard lock(f->mu);
            if (!r.ok) {
                f->error = r.error.empty() ? std::format("HTTP {}", r.status) : r.error;
                f->state = 3;
                return;
            }
            const std::string key = "legacy_bits\":\"";
            const auto at = r.body.find(key);
            if (at == std::string::npos) {
                f->error = "legacy_bits not found";
                f->state = 3;
                return;
            }
            const auto from = at + key.size();
            const auto to = r.body.find('"', from);
            if (to == std::string::npos || !DecodeHom(r.body.substr(from, to - from), f->data)) {
                f->error = "invalid HoM code";
                f->state = 3;
                return;
            }
            f->state = 2;
        });
    }

    void Section(const char* title, unsigned points, unsigned max_points, unsigned n, unsigned total, const char* const* names,
                        const bool* have, size_t count, bool hide_unused)
    {
        (void)0;
        const std::string label = std::format("{}  -  {}/{} {}, {}/{} {}###hom_{}", title, points, max_points, TR("points"), n, total, TR("dedicated"), title);
        if (!ImGui::CollapsingHeader(label.c_str())) return;
        for (size_t i = 0; i < count; ++i) {
            if (names[i][0] == '(' || (hide_unused && !have[i])) continue;
            ImGui::TextColored(have[i] ? ImVec4(0.45f, 0.9f, 0.45f, 1.f) : ImVec4(0.6f, 0.6f, 0.6f, 1.f), "%s %s", have[i] ? "[x]" : "[ ]", names[i]);
        }
    }

    void DrawResult(const Fetch& f)
    {
        const auto& d = f.data;
        const unsigned total = d.resilience_points + d.fellowship_points + d.honor_points + d.valor_points + d.devotion_points;
        ImGui::Text(TR("%s: %u of 50 points"), f.name.c_str(), total);
        if (ImGui::Button(TR("Copy HoM code"))) ImGui::SetClipboardText(d.code.c_str());
        ImGui::SameLine();
        if (ImGui::Button(TR("Open in browser"))) {
            const std::wstring url = text::Widen("https://hom.guildwars2.com/en/#details=" + d.code + "&page=main");
            ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        ImGui::SameLine();
        ImGui::Checkbox(TR("Hide undedicated"), &hide_missing_);
        ImGui::Separator();

        // Per section tables; weapons and minipets are built from their pieces.
        std::array<std::string, kValorN> weapon_names;
        std::array<const char*, kValorN> weapon_ptrs;
        for (size_t i = 0; i < kValorN; ++i) {
            weapon_names[i] = std::format("{} {}", kWeaponSets[i / 11], kWeaponTypes[i % 11]);
            weapon_ptrs[i] = weapon_names[i].c_str();
        }
        Section(TR("Devotion"), d.devotion_points, 8, d.devotion_n, 50, nullptr, nullptr, 0, false);
        ImGui::Indent();
        for (size_t i = 0; i < kDevotionN; ++i) ImGui::Text("%s: %u", TR(kMinipet[i]), d.devotion[i]);
        ImGui::Unindent();
        Section(TR("Valor"), d.valor_points, 8, d.valor_n, static_cast<unsigned>(kValorN), weapon_ptrs.data(), d.valor.data(), kValorN, hide_missing_);
        Section(TR("Resilience"), d.resilience_points, 8, d.resilience_n, static_cast<unsigned>(kResilienceN), kResilience, d.resilience.data(), kResilienceN, hide_missing_);
        Section(TR("Fellowship"), d.fellowship_points, 8, d.fellowship_n, static_cast<unsigned>(kFellowshipN), kFellowship, d.fellowship.data(), kFellowshipN, hide_missing_);
        Section(TR("Honor"), d.honor_points, 18, d.honor_n, static_cast<unsigned>(kHonorN - 1), kHonor, d.honor.data(), kHonorN, hide_missing_);
    }

    std::string name_;
    bool hide_missing_ = false;
    std::shared_ptr<Fetch> fetch_;
    std::thread worker_;
};

}

sdk::IModule* CreateHallOfMonuments()
{
    return new HallOfMonuments();
}

}

