// The dailies of easyQuest (formerly the separate Daily Quests module): Zaishen Mission/Bounty/
// Combat/Vanquish, Wanted by the Shining Blade, Vanguard, Nicholas Sandford and the Traveller,
// weekly bonuses. Chat: /zm /zb /zc /zv /wanted /vanguard /nicholas /weekly [tomorrow].
#pragma once

#include <GWCA/Utilities/Hook.h>

#include <string>

namespace gwr::core {

struct DailySettings {
    int days = 7;
    bool show_mission = true, show_bounty = true, show_combat = true, show_vanquish = true;
    bool show_wanted = false, show_vanguard = false, show_sandford = false;
};

// Whether a quest of this (localized) name is one of today's Zaishen Mission/Bounty/Combat/Vanquish.
// Its type: 0 Mission, 1 Bounty, 2 Combat, 3 Vanquish; -1 when it is none of them.
int ZaishenQuestType(const std::string& name);
inline bool IsZaishenQuestToday(const std::string& name) { return ZaishenQuestType(name) >= 0; }

class DailyPanel {
public:
    void Initialize();  // chat commands
    void Terminate();
    // The "Dailies" tab: table left, the selected page's wiki walkthrough in `wiki` (drawn by the caller).
    void DrawTable(const DailySettings& s);
    void DrawWikiPane();
    void DrawPreSearing(const DailySettings& s);
    bool DrawOptions(DailySettings& s);  // true when changed

private:
    void DrawWiki();

    std::string selected_;
    int selected_col_ = -1, selected_day_ = -1;
    GW::HookEntry chat_entry_;
};

}
