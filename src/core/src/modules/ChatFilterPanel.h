// Port of GWToolbox++'s Chat Filter as a part of the SocialNetwork module (no module of its own): hides
// game messages by kind (drops, pickups, announcements, warnings, ...), messages that contain chosen words
// or match regular expressions, and messages from chosen players. Its options are the "Chat Filter" tab of
// the SocialNetwork settings.
#pragma once

#include <functional>
#include <memory>
#include <string>

namespace gwr::core {

struct ChatFilterSettings {
    bool guild_announcement = false;
    bool self_drop_rare = false;
    bool self_drop_common = false;
    bool ally_drop_rare = false;
    bool ally_drop_common = false;
    bool ally_pickup_rare = false;
    bool ally_pickup_common = false;
    bool player_pickup_rare = false;
    bool player_pickup_common = false;
    bool salvage_messages = false;
    bool skill_points = false;
    bool pvp_messages = true;
    bool hoh_messages = false;
    bool favor = false;
    bool ninerings = true;
    bool noonehearsyou = true;
    bool lunars = true;
    bool away = false;
    bool you_have_been_playing_for = false;
    bool player_has_achieved_title = false;
    bool faction_gain = false;
    bool challenge_mission_messages = false;
    bool block_messages_from_inactive_channels = false;
    bool ashes_dropped = false;
    bool invalid_target = false;
    bool opening_chest_messages = false;
    bool inventory_is_full = false;
    bool item_cannot_be_used = false;
    bool not_enough_energy = false;
    bool targetting_messages_from_me = false;
    bool targetting_messages_from_others = false;
    bool item_already_identified = false;
    bool messagebycontent = false;
    bool messagebyauthor = false;
    bool filter_channel_local = true;
    bool filter_channel_guild = false;
    bool filter_channel_team = false;
    bool filter_channel_trade = true;
    bool filter_channel_alliance = false;
    bool filter_channel_emotes = false;
    std::string content_words;
    std::string content_regex;
    std::string authors;
};

inline namespace chat_filter_impl {
class ChatFilterImpl;
}

class ChatFilterPanel {
public:
    // `settings` lives in the owner (saved with it); `save` asks the owner to save them.
    ChatFilterPanel(ChatFilterSettings& settings, std::function<void()> save);
    ~ChatFilterPanel();

    void Initialize();        // hooks the chat messages
    void Terminate();
    void Update();            // game thread, every frame
    void SettingsLoaded();    // settings changed from outside: rebuild the word lists
    void DrawSettings();

private:
    std::unique_ptr<ChatFilterImpl> impl_;
};

}  // namespace gwr::core
