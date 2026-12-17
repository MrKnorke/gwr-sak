#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_set>
#include <vector>

struct ImDrawList;
struct ImVec2;
namespace GW::UI { struct Frame; }

namespace gwr::core {

// Options of the companions window (they live in the compact party window's settings).
struct CompanionConfig {
    bool enabled = false;
    bool show_pets = true;
    bool show_minions = true;
    bool show_spirits = true;  // spirits and summoned creatures
    bool show_allies = true;   // NPC allies
    bool hide_in_party_window = true;
    bool hide_when_empty = true;
    bool show_title_bar = true;
    bool show_percent = true;
    float row_height = 20.0f;
};

// Pets, allies, minions and summons in a window of their own (see CompanionsPanel.cpp).
// Update and Terminate run on the game's main thread, Draw in the overlay's frame.
class CompanionsPanel {
public:
    void Update(const CompanionConfig& cfg);
    void Draw();
    void Terminate();
    void Invalidate();  // an option changed: scan again at once

    enum class Kind { Pet, Minion, Spirit, Ally };

private:
    struct Entry {
        uint32_t agent_id = 0;
        Kind kind = Kind::Ally;
    };

    bool Wanted(Kind k) const;
    static GW::UI::Frame* NativeFrame(GW::UI::Frame* pets, GW::UI::Frame* allies, uint32_t id);
    void Scan();
    void RestoreAll();
    void DrawRow(ImDrawList* d, ImVec2 a, ImVec2 b, const Entry& e, float s) const;

    CompanionConfig cfg_;
    std::mutex mutex_;
    std::vector<Entry> entries_;
    std::unordered_set<uint32_t> hidden_;
    uint64_t next_scan_ = 0;
    bool settings_changed_ = false;
    std::atomic<bool> window_open_{true};
    float width_ = 0;
};

}
