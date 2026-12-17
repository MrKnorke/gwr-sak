// The Dungeon Finder as a part of the SocialNetwork window (no module of its own): dungeon and
// Zaishen quest list, travel to the meeting outpost and the "looking for group" post.
#pragma once

#include "DungeonFinderLogic.h"

#include <functional>
#include <memory>
#include <string>

namespace gwr::dungeonfinder {

struct DungeonFinderSettings {
    int district = 0;  // index into the district list
    bool hard_mode = false;
    bool post_local = true;
    bool post_alliance = true;
    bool post_guild = false;
    bool close_on_click = false;
    bool show_party_search = true;   // live list of the game's party search
    bool party_only_matching = false; // list only searches whose message names a dungeon / Zaishen quest on screen
    bool party_hm_only = false;
    int party_type = -1;             // -1 all, else GW::PartySearchType
    std::string party_search_text;   // advertisement of our own party
    std::string whisper = "Hi, I would like to join your party!";
    std::string message = std::string(kDefaultTemplate);
};

inline namespace dungeonfinder_impl {
class DungeonFinderImpl;
}

class DungeonPanel {
public:
    // `settings` lives in the owner (saved with it); `save` asks the owner to save them.
    DungeonPanel(DungeonFinderSettings& settings, std::function<void()> save);
    ~DungeonPanel();

    void Update();                   // game thread, every frame: runs the travel and the post
    void Terminate();
    void DrawBody(float scale);      // render thread, into the current window or child
    void DrawSettings();
    bool TakeCloseRequest();         // true once after a click while "close after a click" is on

private:
    std::unique_ptr<DungeonFinderImpl> impl_;
};

}
